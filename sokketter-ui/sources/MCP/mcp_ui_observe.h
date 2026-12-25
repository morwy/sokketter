#ifndef MCP_UI_OBSERVE_H
#define MCP_UI_OBSERVE_H

#pragma once

#include <mcp_server.h>
#include <mcp_ui_common.h>
#include <mcp_ui_tools.h>

class QMainWindow;
class QStackedWidget;

/**
 * @file
 * @brief the MCP UI tools that observe the application: waiting for it to settle, listing its
 * widgets and taking screenshots.
 */

namespace mcp_ui {
    constexpr int DEFAULT_WAIT_TIMEOUT_MSEC = 10000;
    constexpr int MAX_WAIT_TIMEOUT_MSEC = 60000;

    constexpr int MIN_SCREENSHOT_WIDTH = 32;

    /**
     * @brief answers with the UI state once the application is idle, or fails after the timeout.
     */
    auto wait_for_idle_tool(QMainWindow *main_window, const ui_access &access,
        const json &arguments, const mcp_completion &complete) -> void;

    auto list_widgets_tool(
        QMainWindow *main_window, const QStackedWidget *pages, const json &arguments) -> json;

    auto screenshot_tool(QMainWindow *main_window, const json &arguments) -> json;
} // namespace mcp_ui

#endif // MCP_UI_OBSERVE_H
