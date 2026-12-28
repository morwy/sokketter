#include "mainwindow.h"
#include "license_dialog.h"
#include "ui_mainwindow.h"

#include <Qt/DeviceEditForm.h>
#include <Qt/EmptyPowerStripListItem.h>
#include <Qt/PowerStripListItem.h>
#include <Qt/SocketEditForm.h>
#include <Qt/SocketListItem.h>
#include <activity_tracker.h>
#include <app_logger.h>
#include <app_settings_storage.h>
#include <mcp_server_controller.h>
#include <mcp_ui_tools.h>
#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/spdlog.h>
#include <theme_stylesheets.h>

#ifdef Q_OS_WIN
#    include <windows_titlebar_theme.h>
#endif

#include <ClickableLabel.h>
#include <QApplication>
#include <QButtonGroup>
#include <QDesktopServices>
#include <QEvent>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPointer>
#include <QScreen>
#include <QScrollBar>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent>

namespace {
    /**
     * @brief Qt reports the scroll bar margin on both sides of the list; empirically double the
     * scroll bar size must be subtracted from the list size to obtain the area the hosted item
     * widgets can occupy.
     */
    constexpr int SCROLLBAR_MARGIN_FACTOR = 2;

    /**
     * @brief computes the area of a list widget that hosted items can occupy, compensating for
     * its currently visible scroll bars.
     */
    auto visible_area(const QListWidget *list_widget) -> QSize
    {
        int visible_width = list_widget->width();
        if (list_widget->verticalScrollBar()->isVisible())
        {
            visible_width -= list_widget->verticalScrollBar()->width() * SCROLLBAR_MARGIN_FACTOR;
        }

        int visible_height = list_widget->height();
        if (list_widget->horizontalScrollBar()->isVisible())
        {
            visible_height -=
                list_widget->horizontalScrollBar()->height() * SCROLLBAR_MARGIN_FACTOR;
        }

        return QSize(visible_width, visible_height);
    }

    /**
     * @brief the narrowest part of the title bar that must stay on a screen for the window to be
     * draggable.
     */
    constexpr int MIN_VISIBLE_TITLE_BAR_WIDTH = 100;

    /**
     * @brief returns the saved client geometry, or the same size centered on the primary screen
     * when the title bar above it would not be fully on any screen (a disconnected monitor, or a
     * position saved by versions that moved the window up on every relaunch).
     */
    auto reachable_geometry(const QRect &geometry, int title_bar_height) -> QRect
    {
        const QRect title_bar(
            geometry.x(), geometry.y() - title_bar_height, geometry.width(), title_bar_height);
        const int min_visible_width = qMin(MIN_VISIBLE_TITLE_BAR_WIDTH, title_bar.width());

        const auto screens = QGuiApplication::screens();
        for (const QScreen *screen : screens)
        {
            const QRect visible = screen->availableGeometry().intersected(title_bar);
            if (visible.height() == title_bar.height() && visible.width() >= min_visible_width)
            {
                return geometry;
            }
        }

        const QScreen *primary = QGuiApplication::primaryScreen();
        if (primary == nullptr)
        {
            return geometry;
        }

        QRect centered = geometry;
        centered.moveCenter(primary->availableGeometry().center());
        centered.moveTop(
            qMax(centered.top(), primary->availableGeometry().top() + title_bar_height));
        return centered;
    }
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_ui(new Ui::MainWindow)
    , m_activity(new activity_tracker(this))
{
    initialize_app_logger();

    sokketter::initialize();

    m_ui->setupUi(this);

    /**
     * @brief long texts are shortened with an ellipsis instead of widening the window: the device
     * name in the socket page subtitle and the MCP server status in the settings.
     */
    m_ui->socket_list_device_label->setElideMode(Qt::ElideRight);
    m_ui->settings_mcp_server_status_label->setElideMode(Qt::ElideRight);

    /**
     * @brief a single worker keeps device network I/O off the UI thread and serialized, matching
     * the device's single-session nature.
     */
    m_device_pool.setMaxThreadCount(1);

    app_settings_storage::instance().load();

    auto settings = app_settings_storage::instance().get();
    this->setGeometry(reachable_geometry(
        QRect(settings.window.x, settings.window.y, settings.window.width, settings.window.height),
        this->style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, this)));

    set_theme_according_to_mode();

    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "sokketter-ui has started.");

    /**
     * @brief connect the signals to the slots.
     */
    QObject::connect(
        this, &MainWindow::newPowerStripReceived, this, &MainWindow::onNewPowerStripReceived);
    QObject::connect(this, &MainWindow::newStatusReceived, this, &MainWindow::onNewStatusReceived);
    QObject::connect(this, &MainWindow::toggleResetButton, this, &MainWindow::onResetButtonToggled);

    QObject::connect(m_ui->power_strip_list_widget, &QListWidget::itemClicked, this,
        &MainWindow::onPowerStripClicked);

    connect_socket_list_on_click();

    QObject::connect(m_ui->power_strip_list_refresh_label, &ClickableLabel::clicked,
        [this]() { repopulate_device_list(); });

    QObject::connect(m_ui->power_strip_settings_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->settings_page);
        m_ui->stackedWidget->setCurrentIndex(index);
    });

    QObject::connect(m_ui->power_strip_about_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->about_page);
        m_ui->stackedWidget->setCurrentIndex(index);
    });

    auto size_policy = m_ui->power_strip_enumeration_status_label->sizePolicy();
    size_policy.setRetainSizeWhenHidden(true);
    m_ui->power_strip_enumeration_status_label->setSizePolicy(size_policy);

    QObject::connect(m_ui->authentication_back_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->power_strip_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        redraw_device_list();
    });

    auto size_policy2 = m_ui->authentication_status_label->sizePolicy();
    size_policy2.setRetainSizeWhenHidden(true);
    m_ui->authentication_status_label->setSizePolicy(size_policy2);

    QObject::connect(m_ui->socket_list_edit_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->device_configure_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        repopulate_configure_list();
    });

    QObject::connect(m_ui->socket_list_back_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->power_strip_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        redraw_device_list();
    });

    QObject::connect(m_ui->configure_back_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->socket_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);
    });

    QObject::connect(m_ui->configure_delete_label, &ClickableLabel::clicked, [this]() {
        if (m_device == nullptr)
        {
            return;
        }

        const auto reply = QMessageBox::warning(this, "Warning",
            "This action will remove currently selected device from the list of saved devices.\nDo "
            "you want to continue?",
            QMessageBox::Yes | QMessageBox::No);

        if (reply != QMessageBox::Yes)
        {
            SPDLOG_LOGGER_DEBUG(
                APP_LOGGER, "User cancelled deletion of device '{}'.", m_device->to_string());
            return;
        }

        SPDLOG_LOGGER_DEBUG(
            APP_LOGGER, "User confirmed deletion of device '{}'.", m_device->to_string());

        forget_selected_device();

        const int &index = m_ui->stackedWidget->indexOf(m_ui->power_strip_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        repopulate_device_list();
    });

    QObject::connect(m_ui->configure_save_label, &ClickableLabel::clicked, [this]() {
        save_new_configuration();

        const int &index = m_ui->stackedWidget->indexOf(m_ui->socket_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        repopulate_device_list();
        repopulate_socket_list();
    });

    m_mcp_server_controller = new mcp_server_controller(
        []() {
            const auto &settings = app_settings_storage::instance().get();
            return mcp_server_settings{settings.is_mcp_server_enabled, settings.mcp_server_port};
        },
        [](const mcp_server_settings &changed) {
            auto &settings = app_settings_storage::instance().get();
            settings.is_mcp_server_enabled = changed.is_enabled;
            settings.mcp_server_port = changed.port;
            app_settings_storage::instance().save();
        },
        this);
    register_ui_tools(m_mcp_server_controller->server(), this,
        ui_access{m_ui->stackedWidget, m_ui->power_strip_enumeration_status_label,
            [activity = m_activity]() { return activity->activity(); }, m_activity});

    initialize_settings_page();
    initialize_about_page();

    m_mcp_server_controller->apply();

    m_ui->about_new_version_label->hide();
    QObject::connect(m_ui->about_new_version_label, &QLabel::linkActivated, this,
        [](const QString &link) { QDesktopServices::openUrl(QUrl(link)); });

    /**
     * @brief show the result of the previous background update check immediately, then refresh it
     * in the background for the next launch.
     */
    const auto cached_update_status = sokketter::last_update_check_status();
    if (!cached_update_status.new_version.empty())
    {
        const QString latest_release_url = QString::fromStdString(sokketter::release_link());
        const QString escaped_new_version =
            QString::fromStdString(cached_update_status.new_version).toHtmlEscaped();
        m_ui->about_new_version_label->setText(
            QStringLiteral("<a href=\"%1\">(new version %2 is available)</a>")
                .arg(latest_release_url, escaped_new_version));
        m_ui->about_new_version_label->setOpenExternalLinks(true);
        m_ui->about_new_version_label->setTextInteractionFlags(Qt::TextBrowserInteraction);
        m_ui->about_new_version_label->setCursor(Qt::PointingHandCursor);
        m_ui->about_new_version_label->show();
    }

    sokketter::check_for_update_async();

    /**
     * @brief defer the first enumeration until after the window is shown, so the enumeration
     * status label has a laid-out place to appear in.
     */
    constexpr int INITIAL_REFRESH_DELAY_MSEC = 25;

    QTimer::singleShot(INITIAL_REFRESH_DELAY_MSEC, [this]() { repopulate_device_list(); });
}

MainWindow::~MainWindow()
{
    /**
     * @brief stop the MCP server explicitly: as a child object it would otherwise only be
     * destroyed after the logger it logs to has been deinitialized below.
     */
    delete m_mcp_server_controller;
    m_mcp_server_controller = nullptr;

    m_device_pool.clear();
    m_device_pool.waitForDone();

    if (m_device != nullptr)
    {
        m_device.reset();
        m_device = nullptr;
    }

    delete m_ui;

    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "sokketter-ui has finished.");

    sokketter::deinitialize();

    deinitialize_app_logger();
}

auto MainWindow::closeEvent(QCloseEvent *event) -> void
{
    auto &settings = app_settings_storage::instance().get();
    /**
     * Save the client area, the same geometry setGeometry() restores on startup: saving the
     * frame position (x()/y()) moved the window up by its title bar height on every relaunch.
     */
    const QRect geometry = this->geometry();
    settings.window = {geometry.x(), geometry.y(), geometry.width(), geometry.height()};

    app_settings_storage::instance().save();

    QMainWindow::closeEvent(event);
}

auto MainWindow::onNewPowerStripReceived(
    std::vector<std::shared_ptr<sokketter::power_strip>> power_strips) -> void
{
    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Repopulating power strip list.");

    auto *list_widget = m_ui->power_strip_list_widget;

    /**
     * @brief suppress updates for the whole update; item changes each trigger a viewport relayout
     * and repaint, which without coalescing freezes the GUI thread when every item hosts a widget.
     */
    list_widget->setUpdatesEnabled(false);

    const auto visible_size = visible_area(list_widget);
    const int visible_width = visible_size.width();
    const int visible_height = visible_size.height();

    /**
     * @brief update the list in place instead of tearing it down and rebuilding it: the full
     * clear + recreate cycle pays its real cost in deferred polish/layout/paint events for every
     * freshly created hosted widget, which freezes the UI thread long after this slot returned.
     * Rows are kept for devices whose identity matches at the same position (the library delivers
     * the list sorted by name), existing items are updated in place and only genuinely new or
     * removed rows are created or deleted.
     */
    auto *placeholder_item =
        list_widget->count() > 0
            ? qobject_cast<EmptyPowerStripListItem *>(list_widget->itemWidget(list_widget->item(0)))
            : nullptr;

    /**
     * @brief an empty-list placeholder is no longer needed once real devices arrived.
     */
    if (placeholder_item != nullptr && !power_strips.empty())
    {
        delete list_widget->takeItem(0);
        delete placeholder_item;
        placeholder_item = nullptr;
    }

    /**
     * @brief drop the rows that exceed the new device count (devices disappeared); a still
     * present placeholder row is excluded from the trim and managed separately below.
     */
    while (list_widget->count() >
           static_cast<int>(power_strips.size()) + (placeholder_item != nullptr ? 1 : 0))
    {
        auto *stale_item = list_widget->takeItem(list_widget->count() - 1);
        if (auto *stale_widget = list_widget->itemWidget(stale_item))
        {
            delete stale_widget;
        }
        delete stale_item;
    }

    for (int row = 0; row < static_cast<int>(power_strips.size()); ++row)
    {
        const auto &power_strip = power_strips[static_cast<size_t>(row)];
        const auto power_strip_info = power_strip->info();

        auto *row_item = list_widget->item(row);
        auto *hosted_widget = row_item != nullptr ? list_widget->itemWidget(row_item) : nullptr;
        auto *existing_item = qobject_cast<PowerStripListItem *>(hosted_widget);

        if (existing_item != nullptr && existing_item->info().id == power_strip_info.id)
        {
            /**
             * @brief same device at the same row: update the displayed fields and connectivity
             * without touching the widget structure.
             */
            existing_item->configure(power_strip_info);
            existing_item->set_state(power_strip_info.is_connected);
            existing_item->setMaximumWidth(visible_width);

            const auto &size_hint = existing_item->sizeHint();
            row_item->setSizeHint(
                QSize(std::max(existing_item->minimumSizeHint().width(), visible_width),
                    size_hint.height()));
        }
        else
        {
            /**
             * @brief identity mismatch (or a new row): drop the old row content and create a
             * fresh item widget.
             */
            if (row_item != nullptr)
            {
                list_widget->takeItem(row);
                if (hosted_widget != nullptr)
                {
                    delete hosted_widget;
                }
                delete row_item;
            }

            auto *power_strip_item = new PowerStripListItem(power_strip_info);
            power_strip_item->setMaximumWidth(visible_width);
            power_strip_item->set_state(power_strip_info.is_connected);

            auto *item = new QListWidgetItem();
            const auto &size_hint = power_strip_item->sizeHint();
            item->setSizeHint(
                QSize(std::max(power_strip_item->minimumSizeHint().width(), visible_width),
                    size_hint.height()));

            list_widget->insertItem(row, item);
            list_widget->setItemWidget(item, power_strip_item);
        }
    }

    /**
     * @brief an empty list must keep its placeholder; check the widget state rather than the
     * possibly stale placeholder pointer found at the start of the update.
     */
    if (power_strips.empty() && list_widget->count() == 0)
    {
        auto *empty_item = new EmptyPowerStripListItem();
        empty_item->setMaximumHeight(visible_height);
        empty_item->setMaximumWidth(visible_width);

        auto *item = new QListWidgetItem();
        item->setFlags(Qt::NoItemFlags);
        item->setSizeHint(QSize(visible_width, visible_height));

        list_widget->addItem(item);
        list_widget->setItemWidget(item, empty_item);
    }

    redraw_device_list();

    list_widget->setUpdatesEnabled(true);

    sync_socket_page_connection();
}

auto MainWindow::onNewStatusReceived(sokketter::enumeration_status status, quint64 generation)
    -> void
{
    if (status == sokketter::enumeration_status::COMPLETED)
    {
        m_activity->end_enumeration(generation);
    }

    SPDLOG_LOGGER_INFO(
        APP_LOGGER, "New status: {}.", sokketter::enumeration_status_to_string(status));

    switch (status)
    {
    case sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES: {
        m_ui->power_strip_enumeration_status_label->setText("Looking for the new USB devices...");
        break;
    }
    case sokketter::enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES: {
        m_ui->power_strip_enumeration_status_label->setText(
            "Looking for the known Ethernet devices...");
        break;
    }
    case sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES: {
        m_ui->power_strip_enumeration_status_label->setText(
            "Looking for the new Ethernet devices...");
        break;
    }
    case sokketter::enumeration_status::UNKNOWN:
    case sokketter::enumeration_status::COMPLETED: {
        m_ui->power_strip_enumeration_status_label->clear();
        break;
    }
    }
}

auto MainWindow::repopulate_device_list() -> void
{
    auto &settings = app_settings_storage::instance().get();

    sokketter::device_filter filter;
    filter.usb = settings.is_usb_devices_allowed;
    filter.ethernet = settings.is_ethernet_devices_allowed;

    /**
     * @brief each request carries its generation into its status callback, so that only the
     * completion of the latest request ends the enumeration (see activity_tracker).
     */
    const quint64 generation = m_activity->begin_enumeration();

    /**
     * @brief with every device type disabled the library searches nothing, but it still delivers
     * the stored devices (as offline) and reports the completion, so that the saved devices stay
     * listed and the enumeration ends.
     */
    sokketter::start_device_search(filter,
        std::bind(&MainWindow::new_devices_received, this, std::placeholders::_1),
        [this, generation](
            sokketter::enumeration_status status) { new_status_received(status, generation); });
}

auto MainWindow::redraw_device_list() -> void
{
    if (m_ui->power_strip_list_widget->isVisible())
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Re-drawing power strip list.");

        const auto visible_size = visible_area(m_ui->power_strip_list_widget);
        const int visible_width = visible_size.width();
        const int visible_height = visible_size.height();

        const int &item_count = m_ui->power_strip_list_widget->count();
        for (int item_index = 0; item_index < item_count; ++item_index)
        {
            auto *list_widget = m_ui->power_strip_list_widget->item(item_index);
            if (list_widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "Failed getting list widget item from the device list!");
                continue;
            }

            auto *widget = m_ui->power_strip_list_widget->itemWidget(list_widget);
            if (widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "Failed getting display widget item from the device list!");
                continue;
            }

            if (qobject_cast<EmptyPowerStripListItem *>(widget))
            {
                widget->setMaximumWidth(visible_width);
                widget->setMaximumHeight(visible_height);

                const auto &size_hint = widget->sizeHint();
                list_widget->setSizeHint(
                    QSize(std::max(widget->minimumSizeHint().width(), visible_width),
                        std::max(size_hint.height(), visible_height)));
            }
            else if (qobject_cast<PowerStripListItem *>(widget))
            {
                widget->setMaximumWidth(visible_width);

                const auto &size_hint = widget->sizeHint();
                list_widget->setSizeHint(
                    QSize(std::max(widget->minimumSizeHint().width(), visible_width),
                        size_hint.height()));
            }
        }
    }
}

auto MainWindow::repopulate_socket_list() -> void
{
    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Repopulating socket list.");

    while (m_ui->socket_list_widget->count() > 0)
    {
        m_ui->socket_list_widget->takeItem(0);
    }

    const auto device_info = m_device->info();

    m_ui->socket_list_device_label->setText(
        "of " + QString::fromStdString(device_info.settings.name));

    const auto &sockets = device_info.settings.sockets;
    const bool is_connected = device_info.is_connected;
    for (size_t socket_index = 0; socket_index < sockets.size(); socket_index++)
    {
        const auto &socket = sockets[socket_index];

        auto *socket_item = new SocketListItem(device_info, socket, socket_index);
        socket_item->setEnabled(is_connected);
        if (is_connected)
        {
            QObject::connect(socket_item, &SocketListItem::configurableResetRequested, this,
                &MainWindow::onSocketResetClicked);
        }

        const auto &size_hint = socket_item->sizeHint();

        auto *item = new QListWidgetItem();
        item->setSizeHint(QSize(socket_item->minimumSizeHint().width(), size_hint.height()));

        m_ui->socket_list_widget->addItem(item);
        m_ui->socket_list_widget->setItemWidget(item, socket_item);
    }

    m_ui->socket_list_widget->setEnabled(is_connected);

    redraw_socket_list();

    if (is_connected)
    {
        refresh_socket_states_async();
    }
}

auto MainWindow::refresh_socket_states_async() -> void
{
    auto device = m_device;
    if (device == nullptr)
    {
        return;
    }

    auto operation = m_activity->begin_device_operation();

    /**
     * @brief an empty state marks a socket whose state could not be read (e.g. no stored
     * credentials or the device cannot be opened); it is shown as unknown, not as off.
     */
    using socket_states = std::vector<std::optional<bool>>;

    auto *watcher = new QFutureWatcher<socket_states>(this);
    QObject::connect(watcher, &QFutureWatcher<socket_states>::finished, this,
        [this, watcher, device, operation]() {
            const socket_states states = watcher->result();
            watcher->deleteLater();
            operation->end();

            if (m_device != device)
            {
                return;
            }

            const int item_count = m_ui->socket_list_widget->count();
            for (int item_index = 0; item_index < item_count && item_index < int(states.size());
                ++item_index)
            {
                auto *list_widget = m_ui->socket_list_widget->item(item_index);
                if (list_widget == nullptr)
                {
                    continue;
                }

                auto *socket_item = qobject_cast<SocketListItem *>(
                    m_ui->socket_list_widget->itemWidget(list_widget));
                if (socket_item == nullptr)
                {
                    continue;
                }

                socket_item->set_state(states[item_index]);
            }
        });

    watcher->setFuture(QtConcurrent::run(&m_device_pool, [device]() {
        socket_states states;
        const size_t socket_count = device->info().settings.sockets.size();
        states.reserve(socket_count);
        for (size_t socket = 0; socket < socket_count; socket++)
        {
            states.push_back(device->power_state(socket).is_on);
        }
        return states;
    }));
}

auto MainWindow::run_device_task(std::function<bool()> work, std::function<void(bool)> on_done)
    -> void
{
    auto operation = m_activity->begin_device_operation();

    auto *watcher = new QFutureWatcher<bool>(this);
    QObject::connect(watcher, &QFutureWatcher<bool>::finished, this,
        [watcher, operation, on_done = std::move(on_done)]() {
            const bool result = watcher->result();
            watcher->deleteLater();

            /**
             * Released before on_done, which may chain further operations; both run in this
             * one slot, so the count never drops to zero in between for an observer, which
             * checks only after the slot.
             */
            operation->end();
            on_done(result);
        });

    watcher->setFuture(QtConcurrent::run(&m_device_pool, std::move(work)));
}

auto MainWindow::report_device_operation_failure(
    const std::shared_ptr<sokketter::power_strip> &device, const QString &text) -> void
{
    SPDLOG_LOGGER_WARN(APP_LOGGER, "{}: {}", device->to_string(), text.toStdString());

    /**
     * @brief a failure does not say why it happened: the device may be unreachable or, if it has a
     * password, may have rejected it, so the hint names both where both are possible.
     */
    const auto authentication_type = device->info().authentication;
    const bool has_password =
        authentication_type != sokketter::power_strip_authentication_type::NONE &&
        authentication_type != sokketter::power_strip_authentication_type::UNKNOWN;
    const QString hint = has_password
                             ? "Check that the device is connected and that its password is "
                               "correct; it is searched for again now."
                             : "Check that the device is connected; it is searched for again now.";

    /**
     * @brief window-modal and opened without blocking, so that the device search below runs while
     * the message is shown.
     */
    auto *message_box = new QMessageBox(
        QMessageBox::Warning, "Device operation failed", text + "\n" + hint, QMessageBox::Ok, this);
    message_box->setAttribute(Qt::WA_DeleteOnClose);
    message_box->open();

    /**
     * @brief a failed operation does not tell whether the device is gone (a rejected password
     * fails as well), so the device is not marked as disconnected here: a search finds out, and
     * sync_socket_page_connection() then updates the open socket page.
     */
    repopulate_device_list();
}

auto MainWindow::sync_socket_page_connection() -> void
{
    if (m_device == nullptr || m_ui->stackedWidget->currentWidget() != m_ui->socket_list_page)
    {
        return;
    }

    if (m_ui->socket_list_widget->isEnabled() != m_device->is_connected())
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "{} is {} now; updating its socket page.",
            m_device->to_string(), m_device->is_connected() ? "connected" : "disconnected");
        repopulate_socket_list();
    }
}

auto MainWindow::redraw_socket_list() -> void
{
    if (m_ui->socket_list_widget->isVisible())
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Re-drawing socket list.");

        const int visible_width = visible_area(m_ui->socket_list_widget).width();

        const int &item_count = m_ui->socket_list_widget->count();
        for (int item_index = 0; item_index < item_count; ++item_index)
        {
            auto *list_widget = m_ui->socket_list_widget->item(item_index);
            if (list_widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "Failed getting list widget item from the socket list!");
                continue;
            }

            auto *widget = m_ui->socket_list_widget->itemWidget(list_widget);
            if (widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "Failed getting display widget item from the socket list!");
                continue;
            }

            widget->setMaximumWidth(visible_width);

            const auto &size_hint = widget->sizeHint();
            list_widget->setSizeHint(QSize(
                std::max(widget->minimumSizeHint().width(), visible_width), size_hint.height()));
        }
    }
}

auto MainWindow::repopulate_configure_list() -> void
{
    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    while (m_ui->configure_socket_list_widget->count() > 0)
    {
        m_ui->configure_socket_list_widget->takeItem(0);
    }

    /**
     * @brief populate device entry.
     */
    const auto device_settings = m_device->info().settings;

    auto *form = new DeviceEditForm(device_settings, this);
    const auto &size_hint = form->sizeHint();

    auto *item = new QListWidgetItem();
    item->setSizeHint(QSize(size_hint.width(), size_hint.height()));

    m_ui->configure_socket_list_widget->addItem(item);
    m_ui->configure_socket_list_widget->setItemWidget(item, form);

    /**
     * @brief populate socket entries.
     */
    const auto &sockets = device_settings.sockets;
    for (size_t socket_index = 0; socket_index < sockets.size(); socket_index++)
    {
        const auto &socket = sockets[socket_index];

        const auto title = QString("Socket %1").arg(socket_index + 1);

        auto *form = new SocketEditForm(title, socket, this);
        const auto &size_hint = form->sizeHint();

        auto *item = new QListWidgetItem();
        item->setSizeHint(QSize(size_hint.width(), size_hint.height()));

        m_ui->configure_socket_list_widget->addItem(item);
        m_ui->configure_socket_list_widget->setItemWidget(item, form);
    }

    redraw_configure_list();
}

auto MainWindow::redraw_configure_list() -> void
{
    if (m_ui->device_configure_page->isVisible())
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Re-drawing device configuration list.");

        const int visible_width = visible_area(m_ui->configure_socket_list_widget).width();

        const int &item_count = m_ui->configure_socket_list_widget->count();
        for (int item_index = 0; item_index < item_count; ++item_index)
        {
            auto *list_widget = m_ui->configure_socket_list_widget->item(item_index);
            if (list_widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(APP_LOGGER,
                    "Failed getting list widget item from the socket configuration form!");
                continue;
            }

            auto *widget = m_ui->configure_socket_list_widget->itemWidget(list_widget);
            if (widget == nullptr)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "Failed getting display widget item from the list widget!");
                continue;
            }

            widget->setMaximumWidth(visible_width);

            const auto &size_hint = widget->sizeHint();
            list_widget->setSizeHint(QSize(
                std::max(widget->minimumSizeHint().width(), visible_width), size_hint.height()));
        }
    }
}

auto MainWindow::save_new_configuration() -> void
{
    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    /**
     * @brief starts from the device's settings, so that a form that cannot be read keeps its part.
     */
    auto settings = m_device->info().settings;
    for (int item_index = 0; item_index < m_ui->configure_socket_list_widget->count(); item_index++)
    {
        auto *list_widget = m_ui->configure_socket_list_widget->item(item_index);
        if (list_widget == nullptr)
        {
            SPDLOG_LOGGER_ERROR(
                APP_LOGGER, "Failed getting list widget item from the socket configuration form!");
            continue;
        }

        auto *widget = m_ui->configure_socket_list_widget->itemWidget(list_widget);
        if (widget == nullptr)
        {
            SPDLOG_LOGGER_ERROR(
                APP_LOGGER, "Failed getting display widget item from the list widget!");
            continue;
        }

        if (const auto *form = qobject_cast<DeviceEditForm *>(widget))
        {
            settings.name = form->name();
            settings.description = form->description();
        }

        if (const auto *form = qobject_cast<SocketEditForm *>(widget))
        {
            const auto socket_index = static_cast<size_t>(item_index - 1);
            if (socket_index < settings.sockets.size())
            {
                settings.sockets[socket_index] = form->configuration();
            }
        }
    }

    const auto result = m_device->apply(settings);
    if (result != sokketter::operation_result::OK)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "{}: saving the new settings failed: {}.",
            m_device->to_string(), sokketter::operation_result_to_string(result));
    }

    if (result == sokketter::operation_result::NOT_SAVED)
    {
        warn_not_saved("Settings not saved",
            "The new settings are used until the app closes, but could not be saved to "
            "devices.json. They are kept only if a later change is saved.");
    }
}

auto MainWindow::forget_selected_device() -> void
{
    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    /**
     * @brief a forget that could not be saved still removes the strip from this session's list,
     * but devices.json still holds its record. A connected strip is found again by the next
     * search, so the warning promises nothing about the list.
     */
    const auto info = m_device->info();
    const bool has_password =
        info.authentication == sokketter::power_strip_authentication_type::PASSWORD_ONLY &&
        info.has_valid_credentials;
    const auto result = sokketter::forget_device(m_device);
    if (result == sokketter::operation_result::NOT_SAVED)
    {
        SPDLOG_LOGGER_ERROR(
            APP_LOGGER, "{}: forgetting the device could not be saved.", m_device->to_string());
        warn_not_saved("Device not forgotten for good",
            has_password
                ? "devices.json could not be written, so it still holds this device's names and "
                  "stored password. They are removed only when a later change is saved."
                : "devices.json could not be written, so it still holds this device's names. "
                  "They are removed only when a later change is saved.");
    }
}

auto MainWindow::warn_not_saved(const QString &title, const QString &text) -> void
{
    /**
     * @brief window-modal and opened without blocking, like the other device warnings, so that a
     * search or page change started by the same action goes on while the message is shown.
     */
    auto *message_box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, this);
    message_box->setAttribute(Qt::WA_DeleteOnClose);
    message_box->open();
}

auto MainWindow::populate_authentication_page(PowerStripListItem *item) -> void
{
    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    m_ui->authentication_status_label->hide();
    m_ui->authentication_password_line_edit->clear();

    switch (m_device->info().authentication)
    {
    default:
    case sokketter::power_strip_authentication_type::UNKNOWN:
    case sokketter::power_strip_authentication_type::NONE: {
        break;
    }
    case sokketter::power_strip_authentication_type::PASSWORD_ONLY: {
        const int &index2 = m_ui->stackedWidget->indexOf(m_ui->authentication_password_page);
        m_ui->stackedWidget_2->setCurrentIndex(index2);
        break;
    }
    }

    auto authenticate = [this, item]() {
        m_ui->authentication_status_label->show();
        m_ui->authentication_status_label->setText("Authenticating...");

        const bool needs_password = m_device->info().authentication ==
                                    sokketter::power_strip_authentication_type::PASSWORD_ONLY;
        const auto password = m_ui->authentication_password_line_edit->text().toStdString();

        auto device = m_device;

        /**
         * @brief the in-place list refresh deletes and recreates row widgets on identity
         * mismatch, so guard the list item and only mutate it on the GUI thread, from the
         * completion callback.
         */
        QPointer<PowerStripListItem> guard(item);

        /**
         * @brief logging in is blocking device I/O, so it runs on the worker pool to keep the UI
         * responsive. The library stores and saves the password only if the device accepted it,
         * so a rejected password is never kept.
         */
        auto outcome = std::make_shared<sokketter::operation_result>(
            sokketter::operation_result::NOT_CONNECTED);

        run_device_task(
            [device, needs_password, password, outcome]() -> bool {
                *outcome = needs_password ? device->log_in(password) : device->verify_login();

                /**
                 * @brief a login that worked but could not be saved still counts as a success for
                 * this session; a dialog below says that it is not saved.
                 */
                return *outcome == sokketter::operation_result::OK ||
                       *outcome == sokketter::operation_result::NOT_SAVED;
            },
            [this, device, guard, outcome](bool success) {
                if (success && guard != nullptr)
                {
                    /**
                     * Inject the new state into the existing power strip list item; the widget
                     * may have been dropped by a concurrent list refresh, hence the guard check.
                     */
                    guard->configure(device->info());
                }

                /**
                 * @attention warned before the selection check: a user who moved to another strip
                 * while the login ran must still learn that the password is not saved, so the
                 * dialog names the strip.
                 */
                if (*outcome == sokketter::operation_result::NOT_SAVED)
                {
                    warn_not_saved("Password not saved",
                        QString("The device '%1' accepted the password, but it could not be saved "
                                "to devices.json. It is used until the app closes and kept only "
                                "if a later change is saved.")
                            .arg(QString::fromStdString(device->info().settings.name)));
                }

                if (m_device != device)
                {
                    return;
                }

                if (success)
                {
                    SPDLOG_LOGGER_INFO(APP_LOGGER, "Authentication successful.");

                    m_ui->authentication_status_label->setText("Authentication succeed!");

                    const int &index = m_ui->stackedWidget->indexOf(m_ui->socket_list_page);
                    m_ui->stackedWidget->setCurrentIndex(index);

                    repopulate_socket_list();
                }
                else
                {
                    const auto reason = sokketter::operation_result_to_string(*outcome);
                    SPDLOG_LOGGER_ERROR(APP_LOGGER, "Authentication failed: {}.", reason);

                    m_ui->authentication_status_label->setText(
                        QString("Authentication failed: %1. Please try again.")
                            .arg(QString::fromStdString(reason)));

                    m_ui->authentication_status_label->show();
                }
            });
    };

    QObject::disconnect(
        m_ui->authentication_login_label, &ClickableLabel::clicked, nullptr, nullptr);
    QObject::connect(m_ui->authentication_login_label, &ClickableLabel::clicked, authenticate);

    QObject::disconnect(
        m_ui->authentication_password_line_edit, &QLineEdit::returnPressed, nullptr, nullptr);
    QObject::connect(
        m_ui->authentication_password_line_edit, &QLineEdit::returnPressed, authenticate);
}

auto MainWindow::initialize_settings_page() -> void
{
    auto &settings = app_settings_storage::instance().get();

    m_ui->settings_data_path_label->setText(
        QString::fromStdString(sokketter::storage_path().string()));
    m_ui->settings_data_path_label->setToolTip(
        QString::fromStdString(sokketter::storage_path().string()));

    QObject::connect(m_ui->settings_open_data_label, &ClickableLabel::clicked, [this]() {
        const QString path = m_ui->settings_data_path_label->fullText();
        QFileInfo pathInfo(path);

        if (!pathInfo.exists())
        {
            SPDLOG_LOGGER_ERROR(
                APP_LOGGER, "Data storage path '{}' does not exist!", path.toStdString());
            return;
        }

        QDesktopServices::openUrl(
            QUrl(QUrl::fromLocalFile(pathInfo.absoluteFilePath()).toString()));
    });

    QButtonGroup *socket_toggle_button_group = new QButtonGroup(this);
    socket_toggle_button_group->addButton(m_ui->settings_socket_single_on_radio_button);
    socket_toggle_button_group->addButton(m_ui->settings_socket_double_on_radio_button);

    switch (settings.socket_toggle)
    {
    case socket_toggle_type::ST_SINGLE_CLICK: {
        m_ui->settings_socket_single_on_radio_button->setChecked(true);
        break;
    }
    case socket_toggle_type::ST_DOUBLE_CLICK: {
        m_ui->settings_socket_double_on_radio_button->setChecked(true);
        break;
    }
    case socket_toggle_type::ST_INVALID: {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Invalid socket toggle type provided!");
        break;
    }
    }

    QObject::connect(m_ui->settings_back_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->power_strip_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        redraw_device_list();
    });

    auto socket_toggle_lambda = [&](bool checked) {
        if (m_ui->settings_socket_double_on_radio_button->isChecked())
        {
            settings.socket_toggle = socket_toggle_type::ST_DOUBLE_CLICK;
        }
        else
        {
            /**
             * Use the single click toggle as a default value in case of invalid selection.
             */
            settings.socket_toggle = socket_toggle_type::ST_SINGLE_CLICK;
        }

        app_settings_storage::instance().save();
        connect_socket_list_on_click();
    };

    QObject::connect(
        m_ui->settings_socket_single_on_radio_button, &QRadioButton::clicked, socket_toggle_lambda);
    QObject::connect(
        m_ui->settings_socket_double_on_radio_button, &QRadioButton::clicked, socket_toggle_lambda);

    QButtonGroup *theme_button_group = new QButtonGroup(this);
    theme_button_group->addButton(m_ui->settings_theme_auto_radio_button);
    theme_button_group->addButton(m_ui->settings_theme_light_radio_button);
    theme_button_group->addButton(m_ui->settings_theme_dark_radio_button);

    switch (settings.theme)
    {
    case theme_type::T_AUTO: {
        m_ui->settings_theme_auto_radio_button->setChecked(true);
        break;
    }
    case theme_type::T_LIGHT: {
        m_ui->settings_theme_light_radio_button->setChecked(true);
        break;
    }
    case theme_type::T_DARK: {
        m_ui->settings_theme_dark_radio_button->setChecked(true);
        break;
    }
    case theme_type::T_INVALID: {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Invalid theme type provided!");
        break;
    }
    }

    auto theme_lambda = [&](bool checked) {
        if (m_ui->settings_theme_auto_radio_button->isChecked())
        {
            settings.theme = theme_type::T_AUTO;
        }
        else if (m_ui->settings_theme_light_radio_button->isChecked())
        {
            settings.theme = theme_type::T_LIGHT;
        }
        else
        {
            /**
             * Use the dark as a default value in case of invalid selection.
             */
            settings.theme = theme_type::T_DARK;
        }

        app_settings_storage::instance().save();

        QEvent theme_change_event(QEvent::ThemeChange);
        broadcast_event(&theme_change_event);
    };

    QObject::connect(m_ui->settings_theme_auto_radio_button, &QRadioButton::clicked, theme_lambda);
    QObject::connect(m_ui->settings_theme_light_radio_button, &QRadioButton::clicked, theme_lambda);
    QObject::connect(m_ui->settings_theme_dark_radio_button, &QRadioButton::clicked, theme_lambda);

    m_ui->settings_usb_devices_checkbox->setChecked(settings.is_usb_devices_allowed);
    QObject::connect(m_ui->settings_usb_devices_checkbox, &QCheckBox::clicked, [&]() {
        settings.is_usb_devices_allowed = m_ui->settings_usb_devices_checkbox->isChecked();
        app_settings_storage::instance().save();

        repopulate_device_list();
    });

    m_ui->settings_ethernet_devices_checkbox->setChecked(settings.is_ethernet_devices_allowed);
    QObject::connect(m_ui->settings_ethernet_devices_checkbox, &QCheckBox::clicked, [&]() {
        settings.is_ethernet_devices_allowed =
            m_ui->settings_ethernet_devices_checkbox->isChecked();
        app_settings_storage::instance().save();

        repopulate_device_list();
    });

    initialize_mcp_server_settings();
}

auto MainWindow::initialize_mcp_server_settings() -> void
{
    const auto &settings = app_settings_storage::instance().get();

    m_ui->settings_mcp_server_checkbox->setChecked(settings.is_mcp_server_enabled);
    QObject::connect(m_ui->settings_mcp_server_checkbox, &QCheckBox::clicked, this,
        [this](bool is_checked) { m_mcp_server_controller->set_enabled(is_checked); });

    /**
     * @brief the port is a plain text field that is applied on Enter only, see
     * mcp_server_controller::submit_port().
     */
    m_ui->settings_mcp_server_port_line_edit->setText(QString::number(settings.mcp_server_port));
    QObject::connect(
        m_ui->settings_mcp_server_port_line_edit, &QLineEdit::returnPressed, this, [this]() {
            m_mcp_server_controller->submit_port(m_ui->settings_mcp_server_port_line_edit->text());
        });
    QObject::connect(
        m_mcp_server_controller, &mcp_server_controller::port_changed, this, [this](uint16_t port) {
            m_ui->settings_mcp_server_port_line_edit->setText(QString::number(port));
        });

    /**
     * @brief the status label is single-line; while it is shortened, its tooltip shows all of it.
     */
    QObject::connect(m_mcp_server_controller, &mcp_server_controller::status_changed, this,
        [this](const QString &status) { m_ui->settings_mcp_server_status_label->setText(status); });
}

auto MainWindow::initialize_about_page() -> void
{
    /**
     * @brief button signals.
     */
    QObject::connect(m_ui->about_back_label, &ClickableLabel::clicked, [this]() {
        const int &index = m_ui->stackedWidget->indexOf(m_ui->power_strip_list_page);
        m_ui->stackedWidget->setCurrentIndex(index);

        redraw_device_list();
    });

    QObject::connect(m_ui->about_license_label, &ClickableLabel::clicked, [this]() {
        license_dialog *licenseDialog = new license_dialog(this);
        licenseDialog->show();
    });

    /**
     * @brief build information.
     */
    m_ui->about_version_label->setText(
        "sokketter version " + QString::fromStdString(sokketter::version().to_string()));
    m_ui->about_own_license_label->setText("Distributed under BSD 3-Clause license");
    m_ui->about_git_hash_label->setText(
        "Git commit hash: " + QString::fromStdString(sokketter::version().git_hash()));
    m_ui->about_build_date_label->setText(QString("Built on ") + __DATE__ + " at " + __TIME__);

    /**
     * @brief used components information.
     */
    const QString qtVersion = QString(QT_VERSION_STR);

    QString licenseInfoText = R"(
\- **Qt**, version %QT_VERSION%: used as dynamically linked libraries for providing re-linking mechanism and under acceptance of Accept Digital Rights Management terms. Qt source code was not modified in any way and any possible modification will be non-proprietary and listed here in a detailed way. Distributed under LGPL v3 license ([link to license](https://www.gnu.org/licenses/lgpl-3.0.en.html#license-text)).

\- **radix-ui** as a color scheme constructor: made by WorkOS team ([link to the profile on GitHub](https://github.com/workos)). Distributed under MIT license ([link to license](https://opensource.org/license/mit)).

\- **spdlog** library, version 1.15.0: made by Gabi Melman ([link to the library on GitHub](https://github.com/gabime/spdlog)). Distributed under MIT license ([link to license](https://opensource.org/license/mit)).

\- **nlohmann/json** library, version 3.12.0: made by Niels Lohmann ([link to the library on GitHub](https://github.com/nlohmann/json)). Distributed under MIT license ([link to license](https://opensource.org/license/mit)).

\- "**Charge, charging, electric icon**" as an application icon: made by Ümit Can Evleksiz ([link to profile on IconFinder](https://www.iconfinder.com/umitcan_07)), shared on IconFinder ([link to material on IconFinder](https://www.iconfinder.com/icons/2578280/charge_charging_electric_electricity_plug_power_socket_icon)). Distributed under CC BY-NC 3.0 license ([link to license](https://creativecommons.org/licenses/by-nc/3.0/deed.en)). Icon was modified, several parts outside of socket shape were removed.

\- "**Electric, electricity, energy icon**" as a socket picture in UI: made by Ümit Can Evleksiz ([link to profile on IconFinder](https://www.iconfinder.com/umitcan_07)), shared on IconFinder ([link to material on IconFinder](https://www.iconfinder.com/icons/2578127/electric_electricity_energy_plug_power_powerpoint_socket_icon)). Distributed under CC BY-NC 3.0 license ([link to license](https://creativecommons.org/licenses/by-nc/3.0/deed.en)). Icon was modified, lines were made thinner and color was changed.

\- "**Electric, electricity, energy icon**" as a power strip picture in UI: made by Ümit Can Evleksiz ([link to profile on IconFinder](https://www.iconfinder.com/umitcan_07)), shared on IconFinder ([link to material on IconFinder](https://www.iconfinder.com/icons/2578128/electric_electricity_energy_plug_power_socket_icon)). Distributed under CC BY-NC 3.0 license ([link to license](https://creativecommons.org/licenses/by-nc/3.0/deed.en)). Icon was modified, rotated, lines were made thinner and color was changed.
    )";

    licenseInfoText.replace("%QT_VERSION%", qtVersion);
    m_ui->used_components_text->setMarkdown(licenseInfoText);
}

auto MainWindow::connect_socket_list_on_click() -> void
{
    QObject::disconnect(m_ui->socket_list_widget, &QListWidget::itemClicked, nullptr, nullptr);
    QObject::disconnect(
        m_ui->socket_list_widget, &QListWidget::itemDoubleClicked, nullptr, nullptr);

    auto &settings = app_settings_storage::instance().get();
    if (settings.socket_toggle == socket_toggle_type::ST_SINGLE_CLICK)
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Using single-click for socket activation.");
        QObject::connect(m_ui->socket_list_widget, &QListWidget::itemClicked, this,
            &MainWindow::onSocketClicked);
    }
    else if (settings.socket_toggle == socket_toggle_type::ST_DOUBLE_CLICK)
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Using double-click for socket activation.");
        QObject::connect(m_ui->socket_list_widget, &QListWidget::itemDoubleClicked, this,
            &MainWindow::onSocketClicked);
    }
    else
    {
        SPDLOG_LOGGER_WARN(APP_LOGGER,
            "Unsupported socket activation type provided {}, defaulting to single-click.",
            int(settings.socket_toggle));
        QObject::connect(m_ui->socket_list_widget, &QListWidget::itemClicked, this,
            &MainWindow::onSocketClicked);
    }
}

auto MainWindow::onPowerStripClicked(QListWidgetItem *item) -> void
{
    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Detected onPowerStripClicked() signal.");

    /**
     * @brief ignore click if it's an EmptyPowerStripListItem.
     */
    QWidget *widget = m_ui->power_strip_list_widget->itemWidget(item);
    if (qobject_cast<EmptyPowerStripListItem *>(widget))
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Ignoring click on empty power strip item.");
        return;
    }

    if (m_device != nullptr)
    {
        m_device.reset();
        m_device = nullptr;
    }

    auto *list_item = qobject_cast<PowerStripListItem *>(widget);
    if (list_item == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Clicked item is not a power strip item!");
        return;
    }

    const auto &list_info = list_item->info();

    m_device = sokketter::device(list_info.id);
    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    if (m_device->is_connected() &&
        list_info.authentication != sokketter::power_strip_authentication_type::NONE &&
        !list_info.has_valid_credentials)
    {
        /**
         * Device requires authentication but no authentication parameters were provided or are
         * incorrect.
         */
        SPDLOG_LOGGER_DEBUG(APP_LOGGER,
            "Device requires authentication but no authentication parameters were "
            "provided or are incorrect. Redirecting to authentication page.");

        populate_authentication_page(list_item);

        const int &index = m_ui->stackedWidget->indexOf(m_ui->device_authentication_page);
        m_ui->stackedWidget->setCurrentIndex(index);
    }
    else
    {
        auto device = m_device;

        /**
         * @brief the in-place list refresh deletes and recreates row widgets on identity
         * mismatch, so the list item may be gone by the time the completion callback runs.
         */
        QPointer<PowerStripListItem> guard(list_item);

        run_device_task(
            [device]() -> bool {
                if (device->is_connected())
                {
                    return device->verify_login() == sokketter::operation_result::OK;
                }

                /**
                 * If device is offline, allow to proceed to the socket list page, as user can still
                 * configure the device and its sockets without being connected. The device will be
                 * connected when user tries to toggle a socket or perform any other action that
                 * requires a connection.
                 */
                return true;
            },
            [this, device, guard](bool state) {
                /**
                 * The user may have selected (or deleted) another device while the task was
                 * running; a completion for a stale selection must not navigate pages or
                 * repopulate lists for the current one.
                 */
                if (m_device != device)
                {
                    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Ignoring stale device-click completion.");
                    return;
                }

                if (state)
                {
                    const int &index = m_ui->stackedWidget->indexOf(m_ui->socket_list_page);
                    m_ui->stackedWidget->setCurrentIndex(index);

                    repopulate_socket_list();
                }
                else
                {
                    /**
                     * Redirect to authentication page in case if previously stored credentials
                     * stopped working. The clicked row may have been dropped by a concurrent
                     * list refresh, hence the guard check.
                     */
                    SPDLOG_LOGGER_DEBUG(APP_LOGGER,
                        "Device authentication failed. Redirecting to authentication page.");

                    if (guard != nullptr)
                    {
                        populate_authentication_page(guard);
                    }

                    const int &index =
                        m_ui->stackedWidget->indexOf(m_ui->device_authentication_page);
                    m_ui->stackedWidget->setCurrentIndex(index);
                }
            });
    }
}

auto MainWindow::onSocketClicked(QListWidgetItem *item) -> void
{
    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Detected onSocketClicked() signal.");

    auto *socket_item = qobject_cast<SocketListItem *>(m_ui->socket_list_widget->itemWidget(item));
    if (socket_item == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Failed getting a socket from the UI list!");
        return;
    }

    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    const size_t index = m_ui->socket_list_widget->row(item);

    auto device = m_device;
    QPointer<SocketListItem> guard(socket_item);
    socket_item->setEnabled(false);

    /**
     * @brief switch to the opposite of the shown state; reading the state from the device first,
     * as toggle() does, costs another request, which against an unreachable device is another
     * timeout. toggle() is used only while the state was not read yet.
     */
    const std::optional<bool> shown_state = socket_item->state();
    auto new_state = std::make_shared<std::optional<bool>>(std::nullopt);
    auto outcome =
        std::make_shared<sokketter::operation_result>(sokketter::operation_result::NOT_CONNECTED);

    run_device_task(
        [device, index, shown_state, new_state, outcome]() -> bool {
            *outcome = shown_state.has_value() ? device->power(index, !*shown_state)
                                               : device->toggle(index);
            if (!sokketter::succeeded(*outcome))
            {
                SPDLOG_LOGGER_ERROR(APP_LOGGER, "Failed toggling a socket: {}.",
                    sokketter::operation_result_to_string(*outcome));
                return false;
            }

            /**
             * @brief the state read back after a switch can fail too; it is then shown as
             * unknown instead of off.
             */
            *new_state = device->power_state(index).is_on;
            return true;
        },
        [this, guard, device, index, new_state, outcome](bool is_switched) {
            /**
             * @brief on failure the shown state is kept: the device was not switched, and asking
             * it for the state again would only wait for another timeout.
             */
            if (!is_switched && m_device == device)
            {
                report_device_operation_failure(
                    device, QString("Socket %1 could not be switched: %2.")
                                .arg(index + 1)
                                .arg(QString::fromStdString(
                                    sokketter::operation_result_to_string(*outcome))));
            }

            if (guard == nullptr)
            {
                return;
            }

            if (is_switched && m_device == device)
            {
                guard->set_state(*new_state);
            }

            guard->setEnabled(true);
        });
}

auto MainWindow::onSocketResetClicked(SocketListItem *item) -> void
{
    emit toggleResetButton(item, false);

    if (m_device == nullptr)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "No currently saved device pointer is present!");
        return;
    }

    const size_t socket_index = item->socket_index();
    const auto reset_msec = item->socket_configuration().configurable_reset_msec;

    /**
     * @brief the reset as a whole counts as one device operation, so that the wait between
     * powering off and on again is not mistaken for idleness.
     */
    auto operation = m_activity->begin_device_operation();

    auto device = m_device;
    QPointer<SocketListItem> guard(item);

    /**
     * @brief powers the socket on or off; on success stores the state read back, on failure keeps
     * the shown state, as the device was not switched.
     */
    auto power_socket = [device, socket_index](
                            bool on, std::shared_ptr<std::optional<bool>> state) {
        return [device, socket_index, on, state]() -> bool {
            if (device->power(socket_index, on) != sokketter::operation_result::OK)
            {
                SPDLOG_LOGGER_ERROR(APP_LOGGER, "Failed powering a socket {}!", on ? "on" : "off");
                return false;
            }

            *state = device->power_state(socket_index).is_on;
            return true;
        };
    };

    auto off_state = std::make_shared<std::optional<bool>>(std::nullopt);
    run_device_task(power_socket(false, off_state),
        [this, guard, device, socket_index, reset_msec, operation, power_socket, off_state](
            bool is_switched) {
            if (!is_switched)
            {
                /**
                 * @brief without powering off there is nothing to restore: the reset ends here.
                 */
                operation->end();

                if (m_device == device)
                {
                    report_device_operation_failure(
                        device, QString("Socket %1 could not be reset.").arg(socket_index + 1));
                }

                if (guard != nullptr)
                {
                    emit toggleResetButton(guard, true);
                }
                return;
            }

            if (guard != nullptr && m_device == device)
            {
                guard->set_state(*off_state);
            }

            QTimer::singleShot(
                reset_msec, this, [this, guard, device, socket_index, operation, power_socket]() {
                    auto on_state = std::make_shared<std::optional<bool>>(std::nullopt);
                    run_device_task(power_socket(true, on_state),
                        [this, guard, device, socket_index, operation, on_state](bool is_restored) {
                            operation->end();

                            if (!is_restored && m_device == device)
                            {
                                report_device_operation_failure(device,
                                    QString("Socket %1 was powered off but could not be powered "
                                            "on again.")
                                        .arg(socket_index + 1));
                            }

                            if (is_restored && guard != nullptr && m_device == device)
                            {
                                guard->set_state(*on_state);
                            }

                            if (guard != nullptr)
                            {
                                emit toggleResetButton(guard, true);
                            }
                        });
                });
        });
}

auto MainWindow::onResetButtonToggled(SocketListItem *item, bool is_on) -> void
{
    item->toggle_reset_button_state(is_on);
}

auto MainWindow::new_devices_received(
    std::vector<std::shared_ptr<sokketter::power_strip>> power_strips) -> void
{
    emit newPowerStripReceived(power_strips);
}

auto MainWindow::new_status_received(sokketter::enumeration_status status, quint64 generation)
    -> void
{
    emit newStatusReceived(status, generation);
}

auto MainWindow::event(QEvent *event) -> bool
{
    if (event->type() == QEvent::ThemeChange)
    {
        SPDLOG_LOGGER_DEBUG(
            APP_LOGGER, "Detected mode change to {}.", isDarkMode() ? "dark" : "light");
        set_theme_according_to_mode();
        return true;
    }

    return QWidget::event(event);
}

auto MainWindow::resizeEvent(QResizeEvent *event) -> void
{
    QMainWindow::resizeEvent(event);

    redraw_device_list();
    redraw_socket_list();
    redraw_configure_list();
}

auto MainWindow::broadcast_event(QEvent *event) -> void
{
    QCoreApplication::sendEvent(this, event);

    const auto top_level_widgets = QApplication::topLevelWidgets();
    for (auto *widget : top_level_widgets)
    {
        if (widget == nullptr)
        {
            continue;
        }

        QCoreApplication::sendEvent(widget, event);

        const auto children = widget->findChildren<QWidget *>();
        for (auto *child : children)
        {
            QCoreApplication::sendEvent(child, event);
        }
    }
}

auto MainWindow::set_theme_according_to_mode() -> void
{
    SPDLOG_LOGGER_DEBUG(
        APP_LOGGER, "Setting application theme to {}.", isDarkMode() ? "dark" : "light");

    qApp->setStyleSheet(isDarkMode() ? dark_theme : light_theme);
    qApp->setPalette(link_palette());
#ifdef Q_OS_WIN
    toggle_dark_titlebar(this, isDarkMode());
#endif
}
