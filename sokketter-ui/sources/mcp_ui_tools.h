#ifndef MCP_UI_TOOLS_H
#define MCP_UI_TOOLS_H

#pragma once

#include <functional>

class QMainWindow;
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
 * @brief registers the UI automation tools (state inspection, clicking, typing, dialogs,
 * screenshots and waiting for the application to settle) that let an AI agent drive the
 * application like a user for testing.
 * @param server MCP server to register the tools at.
 * @param main_window application main window; must outlive the server.
 * @param activity reports the current background activity of the application; called on the GUI
 * thread.
 */
auto register_ui_tools(
    mcp_server &server, QMainWindow *main_window, std::function<ui_activity()> activity) -> void;

#endif // MCP_UI_TOOLS_H
