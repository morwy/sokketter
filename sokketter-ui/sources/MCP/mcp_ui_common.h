#ifndef MCP_UI_COMMON_H
#define MCP_UI_COMMON_H

#pragma once

#include <json/json.hpp>

#include <QString>

#include <optional>
#include <string>

class QWidget;

/**
 * @file
 * @brief helpers shared by the MCP UI tools: text and JSON conversions and strict reading of
 * tool arguments.
 */

namespace mcp_ui {
    using nlohmann::json;

    auto to_std(const QString &text) -> std::string;

    /**
     * @brief an MCP text content item.
     */
    auto text_content(const std::string &text) -> json;

    /**
     * @brief a tool result holding the value as compact JSON text.
     */
    auto json_content(const json &value) -> json;

    /**
     * @brief strips mnemonic ampersands so that "&Yes" matches "Yes".
     */
    auto plain_button_text(const QString &text) -> QString;

    /**
     * @brief the name a dialog is reported by: its title, else its object name, else the first
     * line of a message box's text. macOS drops the title of message boxes, so the title alone
     * would leave them nameless there.
     */
    auto dialog_label(const QWidget *dialog) -> std::string;

    auto optional_string(const json &arguments, const char *key) -> std::optional<std::string>;

    /**
     * @brief an integer argument, read strictly; throws mcp_tool_error for anything but a whole
     * number within the range of int.
     */
    auto optional_int(const json &arguments, const char *key) -> std::optional<int>;
} // namespace mcp_ui

#endif // MCP_UI_COMMON_H
