#ifndef MCP_UI_TOOLS_H
#define MCP_UI_TOOLS_H

#pragma once

#include <QObject>

#include <functional>

class QLabel;
class QMainWindow;
class QStackedWidget;
class mcp_server;

/**
 * @brief background activity of the application that a user would have to wait for.
 */
struct ui_activity
{
    /**
     * @brief a device enumeration (list refresh) is running.
     */
    bool is_enumerating = false;

    /**
     * @brief number of device operations (socket toggles, state reads, authentication, timed
     * resets) that have not completed yet.
     */
    int pending_device_operations = 0;

    [[nodiscard]] auto is_busy() const -> bool
    {
        return is_enumerating || pending_device_operations > 0;
    }
};

/**
 * @brief announces changes of the application's background activity (see ui_activity), so that
 * waiting tools react right away instead of polling.
 */
class ui_activity_notifier : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

signals:
    /**
     * @brief the activity may have changed; emitted on the GUI thread.
     */
    void changed();
};

/**
 * @brief parts of the main window the tools read directly. Handed over as pointers rather than
 * looked up by object name, so that renaming them in the .ui file breaks the build instead of
 * silently emptying the tool results.
 */
struct ui_access
{
    /**
     * @brief the widget holding the application pages.
     */
    QStackedWidget *pages = nullptr;

    /**
     * @brief shows the progress of the device enumeration.
     */
    QLabel *enumeration_status = nullptr;

    /**
     * @brief reports the current background activity of the application; called on the GUI
     * thread.
     */
    std::function<ui_activity()> activity;

    /**
     * @brief announces changes of activity(); optional, without it waiting tools only poll.
     */
    ui_activity_notifier *activity_changes = nullptr;
};

/**
 * @brief registers the UI automation tools (state inspection, clicking, typing, dialogs,
 * screenshots and waiting for the application to settle) that let an AI agent drive the
 * application like a user for testing.
 * @param server MCP server to register the tools at.
 * @param main_window application main window; must outlive the server.
 * @param access parts of the main window the tools read; must outlive the server.
 */
auto register_ui_tools(mcp_server &server, QMainWindow *main_window, ui_access access) -> void;

#endif // MCP_UI_TOOLS_H
