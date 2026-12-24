#ifndef MCP_UI_TOOLS_H
#define MCP_UI_TOOLS_H

#pragma once

class QMainWindow;
class mcp_server;

/**
 * @brief registers the UI automation tools (state inspection, clicking, typing, dialogs and
 * screenshots) that let an AI agent drive the application like a user for testing.
 * @param server MCP server to register the tools at.
 * @param main_window application main window; must outlive the server.
 */
auto register_ui_tools(mcp_server &server, QMainWindow *main_window) -> void;

#endif // MCP_UI_TOOLS_H
