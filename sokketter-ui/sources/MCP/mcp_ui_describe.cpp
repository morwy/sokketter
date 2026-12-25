#include <mcp_ui_describe.h>

#include <ClickableLabel.h>
#include <Qt/ElidingLabel.h>
#include <Qt/EmptyPowerStripListItem.h>
#include <Qt/Header2Label.h>
#include <Qt/HeaderLabel.h>
#include <Qt/PowerStripListItem.h>
#include <Qt/SocketListItem.h>
#include <Qt/SubheaderLabel.h>
#include <app_settings_storage.h>

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTextEdit>

namespace mcp_ui {
    /**
     * @brief long texts (license browsers) are cut to keep tool results readable.
     */
    constexpr int MAX_TEXT_LENGTH = 500;

    auto is_internal_widget(const QWidget *widget) -> bool
    {
        return widget->objectName().startsWith(QStringLiteral("qt_"));
    }

    /**
     * @brief the list widget a widget is hosted in as a row widget, if any.
     */
    auto hosting_list(const QWidget *widget) -> QListWidget *
    {
        for (auto *parent = widget->parentWidget(); parent != nullptr;
            parent = parent->parentWidget())
        {
            if (auto *list = qobject_cast<QListWidget *>(parent))
            {
                return list;
            }
        }

        return nullptr;
    }

    /**
     * @brief whether a top-level widget is a window a user works with (a dialog, a message box,
     * another window) rather than a transient one: tooltips, open menus and combo box popups are
     * top-level windows as well, but they are neither dialogs nor something to answer.
     */
    auto is_user_window(const QWidget *widget) -> bool
    {
        switch (widget->windowType())
        {
        case Qt::Window:
        case Qt::Dialog:
        case Qt::Sheet:
            return true;
        default:
            return false;
        }
    }

    /**
     * @brief visible top-level windows, the main window first.
     */
    auto visible_windows(QMainWindow *main_window) -> std::vector<QWidget *>
    {
        std::vector<QWidget *> windows;
        if (main_window->isVisible())
        {
            windows.push_back(main_window);
        }

        for (auto *widget : QApplication::topLevelWidgets())
        {
            if (widget != main_window && widget->isVisible() && widget->isWindow() &&
                is_user_window(widget))
            {
                windows.push_back(widget);
            }
        }

        return windows;
    }

    /**
     * @brief stands in for any non-empty password: a mask as long as the password would carry
     * its length into the agent's transcript and logs, which outlive the screen.
     */
    constexpr auto PASSWORD_MASK = "********";

    /**
     * @brief text a user would read on the widget; secrets typed into password fields are masked.
     * An empty password field stays empty, so that whether one was entered is still visible.
     */
    auto widget_text(const QWidget *widget) -> std::optional<std::string>
    {
        if (const auto *line_edit = qobject_cast<const QLineEdit *>(widget))
        {
            if (line_edit->echoMode() != QLineEdit::Normal)
            {
                return line_edit->text().isEmpty() ? std::string() : std::string(PASSWORD_MASK);
            }

            return to_std(line_edit->text());
        }

        /**
         * An eliding label may show its text shortened; report all of it.
         */
        if (const auto *label = qobject_cast<const ElidingLabel *>(widget))
        {
            return to_std(label->fullText());
        }

        if (const auto *label = qobject_cast<const QLabel *>(widget))
        {
            return to_std(label->text());
        }

        if (const auto *button = qobject_cast<const QAbstractButton *>(widget))
        {
            return to_std(plain_button_text(button->text()));
        }

        if (const auto *text_edit = qobject_cast<const QTextEdit *>(widget))
        {
            auto text = text_edit->toPlainText();
            if (text.size() > MAX_TEXT_LENGTH)
            {
                text = text.left(MAX_TEXT_LENGTH) + QStringLiteral("…");
            }

            return to_std(text);
        }

        if (const auto *combo_box = qobject_cast<const QComboBox *>(widget))
        {
            return to_std(combo_box->currentText());
        }

        if (const auto *spin_box = qobject_cast<const QAbstractSpinBox *>(widget))
        {
            return to_std(spin_box->text());
        }

        return std::nullopt;
    }

    /**
     * @brief widgets worth reporting to the agent: anything it can read or interact with.
     */
    auto is_interesting_widget(const QWidget *widget) -> bool
    {
        if (qobject_cast<const QListWidget *>(widget) != nullptr)
        {
            return true;
        }

        if (const auto *label = qobject_cast<const QLabel *>(widget))
        {
            /**
             * Clickable labels act as buttons, plain labels only matter when they show something.
             */
            return qobject_cast<const ClickableLabel *>(widget) != nullptr ||
                   !label->text().isEmpty();
        }

        return qobject_cast<const QAbstractButton *>(widget) != nullptr ||
               qobject_cast<const QLineEdit *>(widget) != nullptr ||
               qobject_cast<const QTextEdit *>(widget) != nullptr ||
               qobject_cast<const QComboBox *>(widget) != nullptr ||
               qobject_cast<const QAbstractSpinBox *>(widget) != nullptr;
    }

    auto geometry_of(const QWidget *widget) -> json
    {
        const QPoint position = widget->mapTo(widget->window(), QPoint(0, 0));
        return json{{"x", position.x()}, {"y", position.y()}, {"width", widget->width()},
            {"height", widget->height()}};
    }

    auto describe_row(QListWidget *list, int row, const describe_options &options) -> json;

    auto describe_widget(QWidget *widget, const describe_options &options) -> json
    {
        json description{{"name", to_std(widget->objectName())},
            {"class", widget->metaObject()->className()}, {"enabled", widget->isEnabled()}};

        if (options.include_geometry)
        {
            /**
             * Position within the window (logical pixels), so layout issues can be checked.
             */
            description["geometry"] = geometry_of(widget);
        }

        if (!widget->isVisible())
        {
            description["visible"] = false;
        }

        if (qobject_cast<const ClickableLabel *>(widget) != nullptr)
        {
            description["clickable"] = true;
        }

        const auto text = widget_text(widget);
        if (text.has_value())
        {
            description["text"] = text.value();
        }

        if (const auto *button = qobject_cast<const QAbstractButton *>(widget);
            button != nullptr && button->isCheckable())
        {
            description["checked"] = button->isChecked();
        }

        if (const auto *line_edit = qobject_cast<const QLineEdit *>(widget))
        {
            description["read_only"] = line_edit->isReadOnly();
            if (line_edit->echoMode() != QLineEdit::Normal)
            {
                description["password"] = true;
            }

            if (!line_edit->placeholderText().isEmpty())
            {
                description["placeholder"] = to_std(line_edit->placeholderText());
            }
        }

        /**
         * A tooltip that only repeats the visible text (e.g. a status label mirroring its text
         * for when it is cut off) carries no information.
         */
        if (const auto tooltip = to_std(widget->toolTip());
            !tooltip.empty() && tooltip != text.value_or(""))
        {
            description["tooltip"] = tooltip;
        }

        if (auto *list = qobject_cast<QListWidget *>(widget))
        {
            auto rows = json::array();
            for (int row = 0; row < list->count(); ++row)
            {
                rows.push_back(describe_row(list, row, options));
            }

            description["rows"] = std::move(rows);
        }

        return description;
    }

    auto is_header_label(const QWidget *widget) -> bool
    {
        return qobject_cast<const HeaderLabel *>(widget) != nullptr ||
               qobject_cast<const Header2Label *>(widget) != nullptr ||
               qobject_cast<const SubheaderLabel *>(widget) != nullptr;
    }

    auto is_input_widget(const QWidget *widget) -> bool
    {
        return qobject_cast<const QLineEdit *>(widget) != nullptr ||
               qobject_cast<const QTextEdit *>(widget) != nullptr ||
               qobject_cast<const QComboBox *>(widget) != nullptr ||
               qobject_cast<const QAbstractSpinBox *>(widget) != nullptr;
    }

    /**
     * @brief summarizes a form hosted in a list row (the device configuration forms) as its
     * title, its input fields and its other controls. A field is reported as its object name
     * (for set_text), the caption label preceding it and its value; flags only appear when they
     * deviate from an editable field. Labels that only lay out the form are folded into the
     * fields, which keeps the result a fraction of a full widget description.
     */
    auto describe_form(QWidget *row_widget, const describe_options &options, json &description)
        -> void
    {
        auto fields = json::array();
        auto controls = json::array();
        auto texts = json::array();
        std::optional<std::string> caption;

        auto flush_caption = [&]() {
            if (caption.has_value())
            {
                texts.push_back(caption.value());
                caption.reset();
            }
        };

        for (auto *child : row_widget->findChildren<QWidget *>())
        {
            if (is_internal_widget(child) || !child->isVisible())
            {
                continue;
            }

            if (is_input_widget(child))
            {
                json field{{"name", to_std(child->objectName())},
                    {"value", widget_text(child).value_or("")}};
                if (caption.has_value())
                {
                    field["label"] = caption.value();
                    caption.reset();
                }

                if (!child->isEnabled())
                {
                    field["enabled"] = false;
                }

                if (const auto *line_edit = qobject_cast<const QLineEdit *>(child))
                {
                    if (line_edit->isReadOnly())
                    {
                        field["read_only"] = true;
                    }

                    if (line_edit->echoMode() != QLineEdit::Normal)
                    {
                        field["password"] = true;
                    }
                }

                if (options.include_geometry)
                {
                    field["geometry"] = geometry_of(child);
                }

                fields.push_back(std::move(field));
                continue;
            }

            if (qobject_cast<QAbstractButton *>(child) != nullptr ||
                qobject_cast<ClickableLabel *>(child) != nullptr)
            {
                flush_caption();
                controls.push_back(describe_widget(child, options));
                continue;
            }

            if (const auto *label = qobject_cast<QLabel *>(child);
                label != nullptr && !label->text().isEmpty())
            {
                if (is_header_label(child) && !description.contains("title"))
                {
                    description["title"] = to_std(label->text());
                    continue;
                }

                /**
                 * Any other label captions the next field; one that is not followed by a field
                 * is plain text of the form (e.g. a hint) and reported as such.
                 */
                flush_caption();
                caption = to_std(label->text());
            }
        }

        flush_caption();

        description["fields"] = std::move(fields);
        if (!controls.empty())
        {
            description["controls"] = std::move(controls);
        }

        if (!texts.empty())
        {
            description["texts"] = std::move(texts);
        }
    }

    auto describe_row(QListWidget *list, int row, const describe_options &options) -> json
    {
        auto *item = list->item(row);
        json description{{"row", row}};
        if (item == nullptr)
        {
            return description;
        }

        description["enabled"] = list->isEnabled() && item->flags().testFlag(Qt::ItemIsEnabled);

        auto *row_widget = list->itemWidget(item);
        if (row_widget == nullptr)
        {
            description["kind"] = "item";
            description["text"] = to_std(item->text());
            return description;
        }

        if (const auto *power_strip = qobject_cast<PowerStripListItem *>(row_widget))
        {
            const auto &configuration = power_strip->configuration();
            description["kind"] = "power_strip";
            description["id"] = configuration.id;
            description["name"] = configuration.name;
            description["description"] = configuration.description;
            description["type"] = sokketter::power_strip_type_to_string(configuration.type);
            description["authentication"] = sokketter::power_strip_authentication_type_to_string(
                configuration.authentication.type);

            const auto state = power_strip->state();
            description["connected"] = state.has_value() ? json(state.value()) : json(nullptr);
            return description;
        }

        if (auto *socket = qobject_cast<SocketListItem *>(row_widget))
        {
            const auto &configuration = socket->socket_configuration();
            description["kind"] = "socket";
            description["socket_index"] = socket->socket_index();
            description["name"] = configuration.name;
            description["description"] = configuration.description;
            description["configurable_reset_msec"] = configuration.configurable_reset_msec;
            description["enabled"] = description["enabled"].get<bool>() && socket->isEnabled();

            /**
             * @brief null until the background state read finished and when the state could not
             * be read; a socket that is being toggled is reported disabled.
             */
            const auto state = socket->state();
            description["powered_on"] = state.has_value() ? json(state.value()) : json(nullptr);

            if (const auto *reset_button = socket->reset_button())
            {
                description["reset_button"] = {
                    {"visible", reset_button->isVisible()}, {"enabled", reset_button->isEnabled()}};
            }

            return description;
        }

        if (qobject_cast<EmptyPowerStripListItem *>(row_widget) != nullptr)
        {
            description["kind"] = "placeholder";
            description["enabled"] = false;

            auto texts = json::array();
            for (const auto *label : row_widget->findChildren<QLabel *>())
            {
                if (!label->text().isEmpty())
                {
                    texts.push_back(to_std(label->text()));
                }
            }

            description["text"] = std::move(texts);
            return description;
        }

        description["kind"] = row_widget->metaObject()->className();
        describe_form(row_widget, options, description);
        return description;
    }

    auto describe_dialog(QWidget *window) -> json
    {
        json description{{"name", to_std(window->objectName())},
            {"class", window->metaObject()->className()}, {"title", to_std(window->windowTitle())},
            {"modal", window->isModal()}};

        auto buttons = json::array();
        if (auto *message_box = qobject_cast<QMessageBox *>(window))
        {
            description["text"] = to_std(message_box->text());
            if (!message_box->informativeText().isEmpty())
            {
                description["informative_text"] = to_std(message_box->informativeText());
            }

            for (auto *button : message_box->buttons())
            {
                buttons.push_back(to_std(plain_button_text(button->text())));
            }
        }
        else
        {
            for (auto *button : window->findChildren<QAbstractButton *>())
            {
                if (button->isVisible() && !button->text().isEmpty())
                {
                    buttons.push_back(to_std(plain_button_text(button->text())));
                }
            }
        }

        description["buttons"] = std::move(buttons);
        return description;
    }

    auto current_page_name(const QStackedWidget *pages) -> std::string
    {
        if (pages == nullptr || pages->currentWidget() == nullptr)
        {
            return {};
        }

        return to_std(pages->currentWidget()->objectName());
    }

    auto describe_activity(const ui_activity &activity) -> json
    {
        return json{{"enumerating", activity.is_enumerating},
            {"device_operations", activity.pending_device_operations}};
    }

    /**
     * @return the object names of all pages, comma-separated. They do not change at runtime, so
     * the tool description carries them once instead of every state report.
     */
    auto page_names(const QStackedWidget *pages) -> std::string
    {
        std::string names;
        for (int index = 0; pages != nullptr && index < pages->count(); ++index)
        {
            names += (names.empty() ? "" : ", ") + to_std(pages->widget(index)->objectName());
        }

        return names;
    }

    /**
     * @param include_settings adds the application settings; rarely needed after an action, so
     * they are only sent on request.
     */
    auto ui_state(QMainWindow *main_window, const ui_access &access, const ui_activity &activity,
        bool include_settings) -> json
    {
        json state;
        state["window"] = {{"title", to_std(main_window->windowTitle())},
            {"width", main_window->width()}, {"height", main_window->height()},
            {"minimized", main_window->isMinimized()}};

        state["current_page"] = current_page_name(access.pages);

        state["busy"] = activity.is_busy();
        state["activity"] = describe_activity(activity);

        if (access.enumeration_status != nullptr)
        {
            state["enumeration_status"] = to_std(access.enumeration_status->text());
        }

        json lists = json::object();
        for (auto *list : main_window->findChildren<QListWidget *>())
        {
            if (list->isVisible() && !is_internal_widget(list))
            {
                lists[to_std(list->objectName())] = describe_widget(list);
            }
        }
        state["visible_lists"] = std::move(lists);

        auto dialogs = json::array();
        for (auto *window : visible_windows(main_window))
        {
            if (window != main_window)
            {
                dialogs.push_back(describe_dialog(window));
            }
        }
        state["dialogs"] = std::move(dialogs);

        if (include_settings)
        {
            json settings = app_settings_storage::instance().get();
            settings.erase("window");
            state["settings"] = std::move(settings);
        }

        return state;
    }
} // namespace mcp_ui
