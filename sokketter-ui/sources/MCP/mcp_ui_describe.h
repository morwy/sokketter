#ifndef MCP_UI_DESCRIBE_H
#define MCP_UI_DESCRIBE_H

#pragma once

#include <mcp_ui_common.h>
#include <mcp_ui_tools.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

class QListWidget;
class QMainWindow;
class QStackedWidget;
class QWidget;

/**
 * @file
 * @brief how the MCP UI tools describe what a user sees: widgets, list rows, forms, dialogs and
 * the application state.
 */

namespace mcp_ui {
    /**
     * @brief what widget descriptions include beyond the always-present fields.
     */
    struct describe_options
    {
        /**
         * @brief position and size within the window; only needed for layout checks, so it is
         * opt-in to keep the frequent state reads small.
         */
        bool include_geometry = false;
    };

    /**
     * @brief widgets of Qt's own making (object names starting with qt_), never reported.
     */
    auto is_internal_widget(const QWidget *widget) -> bool;

    /**
     * @brief the list widget a widget is hosted in as a row widget, if any.
     */
    auto hosting_list(const QWidget *widget) -> QListWidget *;

    /**
     * @brief visible top-level windows a user works with, the main window first.
     */
    auto visible_windows(QMainWindow *main_window) -> std::vector<QWidget *>;

    /**
     * @brief text a user would read on the widget; secrets in password fields are masked.
     */
    auto widget_text(const QWidget *widget) -> std::optional<std::string>;

    /**
     * @brief widgets worth reporting to the agent: anything it can read or interact with.
     */
    auto is_interesting_widget(const QWidget *widget) -> bool;

    auto geometry_of(const QWidget *widget) -> json;
    auto describe_widget(QWidget *widget, const describe_options &options = {}) -> json;
    auto describe_dialog(QWidget *window) -> json;
    auto current_page_name(const QStackedWidget *pages) -> std::string;

    /**
     * @return the object names of all pages, comma-separated.
     */
    auto page_names(const QStackedWidget *pages) -> std::string;

    auto describe_activity(const ui_activity &activity) -> json;

    /**
     * @brief the application state as get_ui_state and wait_for_idle report it.
     */
    auto ui_state(QMainWindow *main_window, const ui_access &access, const ui_activity &activity,
        bool include_settings) -> json;
} // namespace mcp_ui

#endif // MCP_UI_DESCRIBE_H
