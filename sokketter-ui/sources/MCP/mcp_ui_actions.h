#ifndef MCP_UI_ACTIONS_H
#define MCP_UI_ACTIONS_H

#pragma once

#include <mcp_server.h>
#include <mcp_ui_common.h>

class QMainWindow;

/**
 * @file
 * @brief the MCP UI tools that act like a user: clicking, typing and answering dialogs.
 */

namespace mcp_ui {
    /**
     * @brief clicks a widget or list row on the next event loop iteration and answers once the
     * click ran.
     */
    auto click_tool(QMainWindow *main_window, const json &arguments, const mcp_completion &complete)
        -> void;

    /**
     * @brief replaces the content of a text field as if typed, optionally pressing Enter.
     */
    auto set_text_tool(const json &arguments) -> json;

    /**
     * @brief clicks a button of the open dialog.
     */
    auto answer_dialog_tool(QMainWindow *main_window, const json &arguments) -> json;
} // namespace mcp_ui

#endif // MCP_UI_ACTIONS_H
