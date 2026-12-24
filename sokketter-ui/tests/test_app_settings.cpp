#include <app_settings.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using json = nlohmann::json;

namespace {
    auto settings_with_port(const json &port) -> app_settings
    {
        return json{{"theme", "dark"}, {"is_mcp_server_enabled", true}, {"mcp_server_port", port}}
            .get<app_settings>();
    }
} // namespace

TEST(app_settings_test, valid_mcp_server_ports_are_taken)
{
    EXPECT_EQ(settings_with_port(1).mcp_server_port, 1);
    EXPECT_EQ(settings_with_port(8080).mcp_server_port, 8080);
    EXPECT_EQ(settings_with_port(65535).mcp_server_port, 65535);
    EXPECT_EQ(settings_with_port(json(static_cast<int64_t>(8080))).mcp_server_port, 8080);
}

TEST(app_settings_test, missing_mcp_server_port_is_the_default)
{
    const auto settings = json{{"theme", "dark"}}.get<app_settings>();
    EXPECT_EQ(settings.mcp_server_port, DEFAULT_MCP_SERVER_PORT);
}

TEST(app_settings_test, out_of_range_mcp_server_ports_do_not_wrap_around)
{
    /**
     * 2^32 + 8080 used to become 8080 in the conversion to int, and 2^16 + 8080 would become 8080
     * in a conversion to uint16_t.
     */
    EXPECT_EQ(settings_with_port(4294975376ULL).mcp_server_port, DEFAULT_MCP_SERVER_PORT);
    EXPECT_EQ(settings_with_port(73616).mcp_server_port, DEFAULT_MCP_SERVER_PORT);
    EXPECT_EQ(settings_with_port(65536).mcp_server_port, DEFAULT_MCP_SERVER_PORT);
    EXPECT_EQ(settings_with_port(0).mcp_server_port, DEFAULT_MCP_SERVER_PORT);
    EXPECT_EQ(settings_with_port(-8080).mcp_server_port, DEFAULT_MCP_SERVER_PORT);
}

TEST(app_settings_test, wrongly_typed_mcp_server_port_keeps_the_other_settings)
{
    for (const auto &port : {json("8080"), json(8080.5), json(true), json(nullptr), json::array()})
    {
        app_settings settings;
        ASSERT_NO_THROW(settings = settings_with_port(port)) << port.dump();
        EXPECT_EQ(settings.mcp_server_port, DEFAULT_MCP_SERVER_PORT) << port.dump();
        EXPECT_EQ(settings.theme, theme_type::T_DARK) << port.dump();
        EXPECT_TRUE(settings.is_mcp_server_enabled) << port.dump();
    }
}
