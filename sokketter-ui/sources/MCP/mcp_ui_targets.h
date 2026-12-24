#ifndef MCP_UI_TARGETS_H
#define MCP_UI_TARGETS_H

#pragma once

#include <mcp_ui_common.h>

#include <optional>
#include <string>

class QListWidget;
class QWidget;

/**
 * @file
 * @brief how the MCP UI tools find what a call addresses: a named widget, a list row or a widget
 * inside a row.
 */

namespace mcp_ui {
    /**
     * @brief what a tool call addresses: a named widget, a list row or a named widget inside a row.
     */
    struct target
    {
        QWidget *widget = nullptr;
        QListWidget *list = nullptr;
        int row = -1;

        /**
         * @brief row_identity() of the row at resolution time.
         */
        std::optional<std::string> identity;

        [[nodiscard]] auto is_row() const -> bool
        {
            return list != nullptr && widget == nullptr;
        }
    };

    /**
     * @brief the target arguments of a tool call, read and checked once. Small enough to be kept
     * by a deferred click, which resolves it again when it runs.
     */
    struct target_spec
    {
        std::optional<std::string> widget_name;
        std::optional<std::string> list_name;
        std::optional<int> row;
        std::optional<std::string> device_id;
    };

    /**
     * @brief refuses widgets behind an open modal dialog, as a user could not reach them.
     */
    auto ensure_reachable(const QWidget *widget) -> void;

    /**
     * @brief finds a uniquely named widget across all windows, excluding widgets hosted in list
     * rows (those are addressed with list + row).
     */
    auto find_named_widget(const std::string &name) -> QWidget *;

    /**
     * @return what a list row shows independently of its position ("power_strip:<id>",
     * "socket:<index>"), std::nullopt for other rows.
     */
    auto row_identity(QListWidget *list, int row) -> std::optional<std::string>;

    /**
     * @return the row that currently shows the given identity, -1 if no row does.
     */
    auto find_row(QListWidget *list, const std::string &identity) -> int;

    /**
     * @brief reads and checks the target arguments (widget, list, row, id) of a tool call.
     */
    auto parse_target(const json &arguments) -> target_spec;

    auto resolve_target(const target_spec &spec) -> target;

    /**
     * @brief the target as named in tool results.
     */
    auto target_label(const target &resolved) -> std::string;

    /**
     * @brief the target as named in the action log: rows by what they show.
     */
    auto log_subject(const target &resolved) -> std::string;
} // namespace mcp_ui

#endif // MCP_UI_TARGETS_H
