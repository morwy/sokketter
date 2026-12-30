#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#pragma once

#include <Qt/PowerStripListItem.h>
#include <SocketListItem.h>
#include <libsokketter.h>

#include <QListWidget>
#include <QMainWindow>
#include <QThreadPool>

#include <functional>
#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
    class MainWindow;
}
QT_END_NAMESPACE

class mcp_server_controller;
class activity_tracker;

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
     * @brief device enumerations and device operations (device tasks, socket state reads and
     * timed socket resets including their waiting time) still running, as the MCP tools that
     * wait for the application to settle see them; owned by the window.
     */
    activity_tracker *m_activity = nullptr;

    /**
     * @brief runs the MCP server for AI-driven UI testing while it is enabled in the settings.
     */
    mcp_server_controller *m_mcp_server_controller = nullptr;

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

    /**
     * @brief tells the user that an operation on the device failed, pointing to the password too
     * for devices that have one, and searches for devices again, so that a device that stopped
     * answering is shown as disconnected.
     */
    auto report_device_operation_failure(
        const std::shared_ptr<sokketter::power_strip> &device, const QString &text) -> void;

    /**
     * @brief enables or disables the open socket page when the current device was found connected
     * or disconnected by a device search.
     */
    auto sync_socket_page_connection() -> void;

    auto repopulate_device_list() -> void;
    auto redraw_device_list() -> void;

    auto repopulate_socket_list() -> void;
    auto redraw_socket_list() -> void;

    auto repopulate_configure_list() -> void;
    auto redraw_configure_list() -> void;
    auto save_new_configuration() -> void;
    auto forget_selected_device() -> void;

    /**
     * @brief tells the user that a change took effect but could not be saved to devices.json.
     * @param title the dialog's title.
     * @param text what happened and what it means; it must not promise a later save, which never
     * happens while devices.json could not be read.
     */
    auto warn_not_saved(const QString &title, const QString &text) -> void;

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
