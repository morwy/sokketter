#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#pragma once

#include <Qt/PowerStripListItem.h>
#include <SocketListItem.h>
#include <libsokketter.h>

#include <QListWidget>
#include <QMainWindow>
#include <QPointer>
#include <QThreadPool>

#include <functional>
#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
    class MainWindow;
}
QT_END_NAMESPACE

class mcp_server_controller;
class ui_activity_notifier;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

signals:
    auto newPowerStripReceived(std::vector<std::shared_ptr<sokketter::power_strip>> power_strips)
        -> void;
    auto newStatusReceived(sokketter::enumeration_status status, quint64 generation) -> void;
    auto toggleResetButton(SocketListItem *object, bool is_on) -> void;

protected:
    auto closeEvent(QCloseEvent *event) -> void override;

private slots:
    auto onNewPowerStripReceived(std::vector<std::shared_ptr<sokketter::power_strip>> power_strips)
        -> void;
    auto onNewStatusReceived(sokketter::enumeration_status status, quint64 generation) -> void;
    auto onPowerStripClicked(QListWidgetItem *item) -> void;
    auto onSocketClicked(QListWidgetItem *item) -> void;
    auto onSocketResetClicked(SocketListItem *item) -> void;
    auto onResetButtonToggled(SocketListItem *item, bool is_on) -> void;

private:
    Ui::MainWindow *m_ui;
    std::shared_ptr<sokketter::power_strip> m_device = nullptr;

    /**
     * @brief serializes blocking device I/O onto a single worker thread so the UI stays responsive.
     */
    QThreadPool m_device_pool;

    /**
     * @brief generation of the latest device enumeration request and of the latest one that
     * reported completion. The library runs only the latest of several queued requests, and a
     * completion of an older run may arrive right before the newer one starts, so enumeration
     * is in progress exactly while these differ.
     */
    quint64 m_enumeration_requested_generation = 0;
    quint64 m_enumeration_completed_generation = 0;

    /**
     * @brief background device operations (device tasks, socket state reads and timed socket
     * resets including their waiting time) that have not completed yet, and whom to tell when
     * their number changes. Changed only through device_operation. Shared so that operations still
     * pending when the window is destroyed can tell it is gone instead of touching the window.
     */
    struct device_operation_count
    {
        int pending = 0;
        QPointer<ui_activity_notifier> notifier;
    };

    std::shared_ptr<device_operation_count> m_device_operations =
        std::make_shared<device_operation_count>();

    /**
     * @brief counts as one pending device operation from its creation until end() is called,
     * or at the latest until it is destroyed. Shared by the callbacks of an operation, so that an
     * operation whose callbacks are dropped without running (e.g. a watcher deleted before it
     * reported back) cannot leave the application busy forever.
     */
    class device_operation
    {
    public:
        explicit device_operation(const std::shared_ptr<device_operation_count> &count);
        ~device_operation();

        device_operation(const device_operation &) = delete;
        auto operator=(const device_operation &) -> device_operation & = delete;

        /**
         * @brief ends the operation; later calls do nothing.
         */
        auto end() -> void;

    private:
        /**
         * @brief expired once the window is destroyed, when nobody waits any more.
         */
        std::weak_ptr<device_operation_count> m_count;
        bool m_is_ended = false;
    };

    auto begin_device_operation() -> std::shared_ptr<device_operation>;

    /**
     * @brief announces changes of the two above to the MCP tools that wait for the application
     * to settle (see notify_activity_changed()).
     */
    ui_activity_notifier *m_activity_notifier = nullptr;

    /**
     * @brief runs the MCP server for AI-driven UI testing while it is enabled in the settings.
     */
    mcp_server_controller *m_mcp_server_controller = nullptr;

    /**
     * @brief to be called whenever the enumeration generations or the pending device operations
     * change.
     */
    auto notify_activity_changed() -> void;

    auto new_devices_received(std::vector<std::shared_ptr<sokketter::power_strip>> power_strips)
        -> void;
    auto new_status_received(sokketter::enumeration_status status, quint64 generation) -> void;

    /**
     * @brief runs a blocking device operation on the worker thread and delivers the resulting
     * socket state back on the UI thread.
     */
    auto run_device_task(std::function<bool()> work, std::function<void(bool)> on_done) -> void;

    /**
     * @brief reads all socket states of the current device in the background and updates the list.
     */
    auto refresh_socket_states_async() -> void;

    auto repopulate_device_list() -> void;
    auto redraw_device_list() -> void;

    auto repopulate_socket_list() -> void;
    auto redraw_socket_list() -> void;

    auto repopulate_configure_list() -> void;
    auto redraw_configure_list() -> void;
    auto save_new_configuration() -> void;
    auto forget_selected_device() -> void;

    auto populate_authentication_page(PowerStripListItem *item) -> void;
    auto initialize_settings_page() -> void;
    auto initialize_about_page() -> void;

    /**
     * @brief connects the MCP server settings to its controller.
     */
    auto initialize_mcp_server_settings() -> void;

    auto connect_socket_list_on_click() -> void;

    auto event(QEvent *event) -> bool override;
    auto resizeEvent(QResizeEvent *event) -> void override;

    auto broadcast_event(QEvent *event) -> void;
    auto set_theme_according_to_mode() -> void;
};

#endif // MAINWINDOW_H
