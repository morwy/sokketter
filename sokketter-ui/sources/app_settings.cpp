#include <app_settings.h>

void to_json(nlohmann::json &j, const window_settings &ws)
{
    j = nlohmann::json{{"x", ws.x}, {"y", ws.y}, {"width", ws.width}, {"height", ws.height}};
}

void from_json(const nlohmann::json &j, window_settings &ws)
{
    ws.x = j.value("x", 0);
    ws.y = j.value("y", 0);
    ws.width = j.value("width", 450);
    ws.height = j.value("height", 475);
}

void to_json(nlohmann::json &j, const app_settings &s)
{
    j = nlohmann::json{{"window", s.window}, {"socket_toggle", s.socket_toggle}, {"theme", s.theme},
        {"is_usb_devices_allowed", s.is_usb_devices_allowed},
        {"is_ethernet_devices_allowed", s.is_ethernet_devices_allowed},
        {"is_mcp_server_enabled", s.is_mcp_server_enabled},
        {"mcp_server_port", s.mcp_server_port}};
}

void from_json(const nlohmann::json &j, app_settings &s)
{
    s.window = j.value("window", window_settings());
    s.socket_toggle = j.value("socket_toggle", socket_toggle_type::ST_SINGLE_CLICK);
    s.theme = j.value("theme", theme_type::T_AUTO);
    s.is_usb_devices_allowed = j.value("is_usb_devices_allowed", true);
    s.is_ethernet_devices_allowed = j.value("is_ethernet_devices_allowed", false);
    s.is_mcp_server_enabled = j.value("is_mcp_server_enabled", false);

    /**
     * A hand-edited port outside of the valid range falls back to the default instead of
     * silently wrapping around in the narrowing conversion.
     */
    const auto port = j.value("mcp_server_port", static_cast<int>(DEFAULT_MCP_SERVER_PORT));
    s.mcp_server_port = (port > 0 && port <= UINT16_MAX) ? static_cast<uint16_t>(port)
                                                         : DEFAULT_MCP_SERVER_PORT;
}
