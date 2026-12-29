#include <mcp_ui_observe.h>

#include <app_logger.h>
#include <mcp_ui_describe.h>
#include <mcp_ui_targets.h>

#include <QApplication>
#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QMainWindow>
#include <QPixmap>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <string>

namespace mcp_ui {
    /**
     * @brief interval of wait_for_idle's fallback check, for activity changes the application
     * does not announce; announced ones are reacted to right away.
     */
    constexpr auto IDLE_FALLBACK_POLL_INTERVAL = std::chrono::milliseconds(500);

    /**
     * @brief one wait_for_idle call: answers once the application is idle, or fails after the
     * timeout. Deletes itself when done.
     *
     * The activity is checked on every announced change (and every IDLE_FALLBACK_POLL_INTERVAL),
     * always on the next event loop iteration: actions deferred by earlier calls (clicks) run
     * first, and a handler that ends one operation and starts the next is seen as a whole. An
     * idle result is confirmed by one more check an iteration later, which covers follow-up work
     * an operation queues as it completes (e.g. a list refresh). A wait whose client went away
     * stops.
     */
    class idle_wait : public QObject
    {
    public:
        struct options
        {
            int timeout_msec = DEFAULT_WAIT_TIMEOUT_MSEC;
            bool include_settings = false;

            /**
             * @brief a device enumeration searches the network and can take long; after a
             * socket toggle, only the device operations matter.
             */
            bool is_enumeration_ignored = false;
        };

        idle_wait(
            QMainWindow *main_window, ui_access access, mcp_completion complete, options settings)
            : QObject(main_window)
            , m_main_window(main_window)
            , m_access(std::move(access))
            , m_complete(std::move(complete))
            , m_options(settings)
        {
            setObjectName(QStringLiteral("mcp_wait_for_idle"));
            m_elapsed.start();

            if (m_access.activity_changes != nullptr)
            {
                QObject::connect(m_access.activity_changes, &ui_activity_notifier::changed, this,
                    [this]() { schedule_check(); });
            }

            auto *fallback = new QTimer(this);
            fallback->setInterval(IDLE_FALLBACK_POLL_INTERVAL);
            QObject::connect(fallback, &QTimer::timeout, this, [this]() { schedule_check(); });
            fallback->start();

            /**
             * So that a timeout is reported on time also when nothing changes.
             */
            QTimer::singleShot(m_options.timeout_msec, this, [this]() { schedule_check(); });

            schedule_check();
        }

    private:
        QMainWindow *m_main_window;
        ui_access m_access;
        mcp_completion m_complete;
        options m_options;
        QElapsedTimer m_elapsed;
        bool m_is_check_scheduled = false;
        bool m_was_idle = false;
        bool m_is_done = false;

        auto schedule_check() -> void
        {
            if (m_is_check_scheduled || m_is_done)
            {
                return;
            }

            m_is_check_scheduled = true;
            QTimer::singleShot(0, this, [this]() {
                m_is_check_scheduled = false;
                check();
            });
        }

        [[nodiscard]] auto is_busy(const ui_activity &activity) const -> bool
        {
            return m_options.is_enumeration_ignored ? activity.pending_device_operations > 0
                                                    : activity.is_busy();
        }

        auto check() -> void
        {
            if (m_is_done)
            {
                return;
            }

            if (m_complete.is_abandoned())
            {
                SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP wait_for_idle stops, its client went away.");
                finish();
                return;
            }

            const auto current = m_access.activity();
            if (!is_busy(current))
            {
                if (!m_was_idle)
                {
                    m_was_idle = true;
                    schedule_check();
                    return;
                }

                finish();
                m_complete([main_window = m_main_window, access = m_access, current,
                               waited_msec = m_elapsed.elapsed(),
                               include_settings = m_options.include_settings]() {
                    return json_content(json{{"idle", true}, {"waited_ms", waited_msec},
                        {"state", ui_state(main_window, access, current, include_settings)}});
                });
                return;
            }

            m_was_idle = false;

            /**
             * An idle application still gets its confirming check, also with a timeout of 0.
             */
            if (m_elapsed.elapsed() >= m_options.timeout_msec)
            {
                finish();
                m_complete([current, timeout_msec = m_options.timeout_msec]() -> json {
                    throw mcp_tool_error("The application is still busy after " +
                                         std::to_string(timeout_msec) +
                                         " ms: " + describe_activity(current).dump() +
                                         ". Call wait_for_idle again or inspect get_ui_state.");
                });
            }
        }

        auto finish() -> void
        {
            m_is_done = true;
            deleteLater();
        }
    };

    auto wait_for_idle_tool(QMainWindow *main_window, const ui_access &access,
        const json &arguments, const mcp_completion &complete) -> void
    {
        idle_wait::options settings;
        settings.timeout_msec =
            std::clamp(optional_int(arguments, "timeout_ms").value_or(DEFAULT_WAIT_TIMEOUT_MSEC), 0,
                MAX_WAIT_TIMEOUT_MSEC);
        settings.include_settings = arguments.value("include_settings", false);
        settings.is_enumeration_ignored = arguments.value("ignore_enumeration", false);

        new idle_wait(main_window, access, complete, settings);
    }

    auto list_widgets_tool(
        QMainWindow *main_window, const QStackedWidget *pages, const json &arguments) -> json
    {
        const bool include_hidden = arguments.value("include_hidden", false);
        const describe_options options{arguments.value("include_geometry", false)};

        auto windows = json::array();
        for (auto *window : visible_windows(main_window))
        {
            auto widgets = json::array();
            for (auto *widget : window->findChildren<QWidget *>())
            {
                /**
                 * Widgets of dialogs the window owns are listed with their dialog, which is a
                 * window of its own, not a second time with the window.
                 */
                if (widget->window() != window || is_internal_widget(widget) ||
                    !is_interesting_widget(widget) || hosting_list(widget) != nullptr)
                {
                    continue;
                }

                if (!include_hidden && !widget->isVisible())
                {
                    continue;
                }

                widgets.push_back(describe_widget(widget, options));
            }

            json description{{"window", to_std(window->objectName())},
                {"title", to_std(window->windowTitle())}, {"widgets", std::move(widgets)}};
            if (window == main_window)
            {
                description["current_page"] = current_page_name(pages);
            }

            windows.push_back(std::move(description));
        }

        return json_content(windows);
    }

    auto screenshot_tool(QMainWindow *main_window, const json &arguments) -> json
    {
        QWidget *widget = nullptr;
        if (const auto name = optional_string(arguments, "widget"); name.has_value())
        {
            widget = find_named_widget(name.value());
        }
        else if (auto *modal = QApplication::activeModalWidget())
        {
            widget = modal;
        }
        else
        {
            widget = main_window;
        }

        /**
         * Grab the widget's area from its window: grabbing a child directly leaves out the
         * background its ancestors paint (e.g. the dark theme), which misrepresents the screen.
         */
        auto *window = widget->window();
        QImage image =
            window->grab(QRect(widget->mapTo(window, QPoint(0, 0)), widget->size())).toImage();
        const QSize captured_size = image.size();

        /**
         * @brief the grab has the screen's physical pixels: with display scaling of 200% that is
         * four times the pixels of the logical size, which adds nothing for reading the UI but
         * costs the model a lot. Logical size is the default; max_width shrinks further.
         */
        QSize size = arguments.value("native_resolution", false) ? captured_size : widget->size();
        if (const auto max_width = optional_int(arguments, "max_width"); max_width.has_value())
        {
            if (max_width.value() < MIN_SCREENSHOT_WIDTH)
            {
                throw mcp_tool_error(
                    "'max_width' must be at least " + std::to_string(MIN_SCREENSHOT_WIDTH) + ".");
            }

            if (size.width() > max_width.value())
            {
                size = QSize(max_width.value(),
                    std::max(1, size.height() * max_width.value() / size.width()));
            }
        }

        if (size != captured_size)
        {
            image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
        {
            throw mcp_tool_error("Failed encoding the screenshot.");
        }

        /**
         * Message boxes have no object name, so they are named as dialogs are.
         */
        const auto label = widget->objectName().isEmpty()
                               ? QString::fromStdString(dialog_label(widget))
                               : widget->objectName();

        return json::array({
            {{"type", "image"}, {"data", png.toBase64().toStdString()}, {"mimeType", "image/png"}},
            text_content("Screenshot of '" + to_std(label) + "', " + std::to_string(image.width()) +
                         "x" + std::to_string(image.height()) + " px (captured at " +
                         std::to_string(captured_size.width()) + "x" +
                         std::to_string(captured_size.height()) + ")."),
        });
    }
} // namespace mcp_ui
