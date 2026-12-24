#include <mcp_ui_tools.h>

#include <mcp_server.h>
#include <mcp_ui_actions.h>
#include <mcp_ui_common.h>
#include <mcp_ui_describe.h>
#include <mcp_ui_observe.h>

#include <QMainWindow>

#include <string>
#include <utility>

using namespace mcp_ui;

namespace {
    auto target_schema_properties() -> json
    {
        return json{
            {"widget", {{"type", "string"},
                           {"description", "Object name of the widget, as listed by list_widgets. "
                                           "Combined with list + row it names a widget inside that "
                                           "row (e.g. configurable_reset_button)."}}},
            {"list", {{"type", "string"},
                         {"description", "Object name of a list widget, e.g. "
                                         "power_strip_list_widget or socket_list_widget."}}},
            {"row", {{"type", "integer"}, {"minimum", 0},
                        {"description", "Zero-based row of the list, see get_ui_state."}}},
            {"id", {{"type", "string"},
                       {"description", "Instead of row: the id of the device a row of "
                                       "power_strip_list_widget shows, see get_ui_state. Stays "
                                       "valid when a refresh reorders the list."}}},
        };
    }

    /**
     * @brief MCP annotations of a tool that only reads the user interface.
     */
    auto reading_tool(const char *title) -> json
    {
        return json{{"title", title}, {"readOnlyHint", true}, {"openWorldHint", false}};
    }

    /**
     * @brief MCP annotations of a tool that acts like the user. Such actions are never
     * idempotent (a second click toggles a socket back) and may be destructive (deleting a
     * device, overwriting a field); reaching_devices tells clients that an action can reach the
     * power strips, and thereby real mains power.
     */
    auto acting_tool(const char *title, bool reaching_devices) -> json
    {
        return json{{"title", title}, {"readOnlyHint", false}, {"destructiveHint", true},
            {"idempotentHint", false}, {"openWorldHint", reaching_devices}};
    }

    auto annotated(mcp_tool tool, json annotations) -> mcp_tool
    {
        tool.annotations = std::move(annotations);
        return tool;
    }
} // namespace

auto register_ui_tools(mcp_server &server, QMainWindow *main_window, ui_access access) -> void
{
    auto bind = [main_window](json (*tool)(QMainWindow *, const json &)) {
        return [main_window, tool](const json &arguments) { return tool(main_window, arguments); };
    };

    const json include_settings_schema = {{"type", "boolean"},
        {"description", "Also return the application settings (sokketter-ui.json), default "
                        "false."}};

    server.register_tool(annotated(
        {"get_ui_state",
            "Returns the application state as a user would see it: the current page (one of: " +
                page_names(access.pages) +
                "), the rows of the visible lists (power strips with connection state, sockets "
                "with "
                "power state), whether the application is busy (device enumeration or device "
                "operations running) and open dialogs.",
            {{"type", "object"}, {"properties", {{"include_settings", include_settings_schema}}}},
            [main_window, access](const json &arguments) {
                return json_content(ui_state(main_window, access, access.activity(),
                    arguments.value("include_settings", false)));
            }},
        reading_tool("Get UI state")));

    server.register_tool(annotated(
        {"wait_for_idle",
            "Waits until the application has settled: no device enumeration and no device "
            "operation (socket toggle, state read, authentication, timed reset) running. Returns "
            "the resulting UI state, as get_ui_state does. Call it after click, set_text and "
            "answer_dialog instead of sleeping. Fails with the remaining activity if the "
            "application is still busy after timeout_ms.",
            {{"type", "object"},
                {"properties",
                    {{"timeout_ms",
                         {{"type", "integer"}, {"minimum", 0}, {"maximum", MAX_WAIT_TIMEOUT_MSEC},
                             {"description", "How long to wait at most, default 10000."}}},
                        {"ignore_enumeration",
                            {{"type", "boolean"},
                                {"description",
                                    "Wait for device operations only, not for a device enumeration "
                                    "(a network search can take long), e.g. after toggling a "
                                    "socket; default false. The returned state still reports "
                                    "it."}}},
                        {"include_settings", include_settings_schema}}}},
            nullptr,
            [main_window, access](const json &arguments, mcp_completion complete) {
                wait_for_idle_tool(main_window, access, arguments, complete);
            }},
        reading_tool("Wait for idle")));

    server.register_tool(annotated(
        {"list_widgets",
            "Lists the readable and interactive widgets (labels, clickable labels, buttons, "
            "checkboxes, radio buttons, text fields, lists) of every open window with their object "
            "names, texts and states. Use the names with click and set_text.",
            {{"type", "object"},
                {"properties",
                    {{"include_hidden",
                         {{"type", "boolean"},
                             {"description",
                                 "Also list widgets of the pages that are not shown."}}},
                        {"include_geometry",
                            {{"type", "boolean"},
                                {"description",
                                    "Also report each widget's position and size within "
                                    "its window (logical pixels), for layout checks."}}}}}},
            [main_window, pages = access.pages](const json &arguments) {
                return list_widgets_tool(main_window, pages, arguments);
            }},
        reading_tool("List widgets")));

    auto click_properties = target_schema_properties();
    click_properties["double_click"] = {{"type", "boolean"},
        {"description", "Double-click instead of a single click (socket rows when the "
                        "'Double click' socket activation setting is selected)."}};

    server.register_tool(annotated(
        {"click",
            "Clicks a widget (button, checkbox, radio button, clickable label such as "
            "settings_back_label or power_strip_list_refresh_label) or a list row (open a power "
            "strip, toggle a socket). Give 'widget', or 'list' + 'row' (or 'list' + 'id' for a "
            "power strip), or a widget together with its row for a widget inside a row. Answers "
            "once the click ran, and tells if it opened a dialog. The checks "
            "run again right before the click: a click that a dialog, a page change or a running "
            "action now blocks is not performed and reported as an error. Clicking a socket row "
            "switches real mains power.",
            {{"type", "object"}, {"properties", click_properties}}, nullptr,
            [main_window](const json &arguments, mcp_completion complete) {
                click_tool(main_window, arguments, complete);
            }},
        acting_tool("Click", true)));

    auto set_text_properties = target_schema_properties();
    set_text_properties["text"] = {
        {"type", "string"}, {"description", "New content of the text field."}};
    set_text_properties["submit"] = {
        {"type", "boolean"}, {"description", "Press Enter afterwards (e.g. to log in)."}};

    server.register_tool(annotated(
        {"set_text",
            "Replaces the content of a text field as if typed by the user, e.g. "
            "authentication_password_line_edit or, with list + row, the fields of the device "
            "configuration form (device_name_line_edit, socket_name_line_edit, ...). Use submit to "
            "apply settings_mcp_server_port_line_edit; changing the MCP port restarts this server "
            "on "
            "the new port.",
            {{"type", "object"}, {"properties", set_text_properties},
                {"required", json::array({"text"})}},
            [](const json &arguments) { return set_text_tool(arguments); }},
        acting_tool("Set text", true)));

    server.register_tool(annotated(
        {"answer_dialog",
            "Clicks a button of the open dialog (e.g. 'Yes' or 'No' of a confirmation, 'OK' of the "
            "license dialog). get_ui_state lists open dialogs and their buttons.",
            {{"type", "object"},
                {"properties",
                    {{"button",
                        {{"type", "string"}, {"description", "Button text, case-insensitive."}}}}},
                {"required", json::array({"button"})}},
            bind(answer_dialog_tool)},
        acting_tool("Answer dialog", false)));

    server.register_tool(annotated(
        {"screenshot",
            "Takes a PNG screenshot of the main window (or of the open modal dialog, or of a named "
            "widget), at the window's logical size regardless of display scaling.",
            {{"type", "object"},
                {"properties",
                    {{"widget", {{"type", "string"},
                                    {"description", "Object name of the widget to capture."}}},
                        {"max_width",
                            {{"type", "integer"}, {"minimum", MIN_SCREENSHOT_WIDTH},
                                {"description", "Scales the image down to at most this width, "
                                                "keeping the aspect ratio."}}},
                        {"native_resolution",
                            {{"type", "boolean"},
                                {"description", "Keep the screen's physical pixels (larger on "
                                                "scaled displays), default false."}}}}}},
            bind(screenshot_tool)},
        reading_tool("Screenshot")));
}
