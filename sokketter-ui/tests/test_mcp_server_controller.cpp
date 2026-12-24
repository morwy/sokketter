#include <mcp_server.h>
#include <mcp_server_controller.h>

#include <gtest/gtest.h>

#include <QHostAddress>
#include <QTcpServer>

#include <cstdint>
#include <string>
#include <vector>

namespace {
    /**
     * @return a port that was free a moment ago.
     */
    auto free_port() -> uint16_t
    {
        QTcpServer probe;
        probe.listen(QHostAddress::LocalHost, 0);
        return probe.serverPort();
    }

    auto starts_with(const QString &text, const char *prefix) -> bool
    {
        return text.startsWith(QString::fromUtf8(prefix));
    }
} // namespace

/**
 * @brief drives the controller as the settings page does, with the settings kept in memory
 * instead of the application's settings file.
 */
class mcp_server_controller_test : public ::testing::Test
{
protected:
    mcp_server_settings m_settings{false, free_port()};
    int m_store_count = 0;
    std::vector<uint16_t> m_shown_ports;

    mcp_server_controller m_controller{[this]() { return m_settings; },
        [this](const mcp_server_settings &changed) {
            m_settings = changed;
            ++m_store_count;
        }};

    auto SetUp() -> void override
    {
        QObject::connect(&m_controller, &mcp_server_controller::port_changed,
            [this](uint16_t port) { m_shown_ports.push_back(port); });
    }

    [[nodiscard]] auto server() const -> mcp_server &
    {
        return m_controller.server();
    }

    [[nodiscard]] auto listening_status(uint16_t port) const -> QString
    {
        return QString("Listening on http://127.0.0.1:%1/mcp").arg(port);
    }
};

TEST_F(mcp_server_controller_test, disabled_server_does_not_run)
{
    m_controller.apply();

    EXPECT_FALSE(server().is_running());
    EXPECT_EQ(m_controller.status(), "Disabled");
    EXPECT_EQ(m_store_count, 0);
}

TEST_F(mcp_server_controller_test, enabling_starts_the_server_and_stores_the_setting)
{
    m_controller.apply();
    m_controller.set_enabled(true);

    ASSERT_TRUE(server().is_running()) << m_controller.status().toStdString();
    EXPECT_EQ(server().port(), m_settings.port);
    EXPECT_EQ(m_controller.status(), listening_status(m_settings.port));
    EXPECT_TRUE(m_settings.is_enabled);
    EXPECT_EQ(m_store_count, 1);

    m_controller.set_enabled(false);
    EXPECT_FALSE(server().is_running());
    EXPECT_EQ(m_controller.status(), "Disabled");
    EXPECT_FALSE(m_settings.is_enabled);
}

TEST_F(mcp_server_controller_test, invalid_ports_are_reported_and_change_nothing)
{
    m_controller.set_enabled(true);
    const auto port = m_settings.port;
    const auto stored = m_store_count;

    for (const char *text : {"abc", "0", "70000", "", "-1", "80.5"})
    {
        m_controller.submit_port(text);
        EXPECT_TRUE(starts_with(m_controller.status(), "Invalid port '"))
            << text << ": " << m_controller.status().toStdString();
    }

    EXPECT_EQ(server().port(), port);
    EXPECT_EQ(m_settings.port, port);
    EXPECT_EQ(m_store_count, stored);
    EXPECT_TRUE(m_shown_ports.empty());
}

TEST_F(mcp_server_controller_test, running_server_moves_to_a_free_port)
{
    m_controller.set_enabled(true);
    const auto new_port = free_port();

    m_controller.submit_port(QString(" %1 ").arg(new_port));

    ASSERT_TRUE(server().is_running());
    EXPECT_EQ(server().port(), new_port);
    EXPECT_EQ(m_settings.port, new_port);
    EXPECT_EQ(m_controller.status(), listening_status(new_port));
    EXPECT_EQ(m_shown_ports, std::vector<uint16_t>{new_port});
}

TEST_F(mcp_server_controller_test, running_server_stays_when_the_new_port_is_taken)
{
    m_controller.set_enabled(true);
    const auto old_port = m_settings.port;

    QTcpServer blocker;
    ASSERT_TRUE(blocker.listen(QHostAddress::LocalHost, 0));
    const auto taken_port = blocker.serverPort();

    m_controller.submit_port(QString::number(taken_port));

    ASSERT_TRUE(server().is_running());
    EXPECT_EQ(server().port(), old_port);
    EXPECT_EQ(m_settings.port, old_port);
    EXPECT_TRUE(starts_with(m_controller.status(),
        QString("Failed to listen on port %1:").arg(taken_port).toUtf8().constData()))
        << m_controller.status().toStdString();
    EXPECT_TRUE(m_controller.status().endsWith(
        QString("Still listening on http://127.0.0.1:%1/mcp.").arg(old_port)));

    /**
     * The field first shows the typed port, then the stored one again.
     */
    EXPECT_EQ(m_shown_ports, (std::vector<uint16_t>{taken_port, old_port}));
}

TEST_F(mcp_server_controller_test, port_of_a_disabled_server_is_only_stored)
{
    m_controller.apply();
    const auto new_port = free_port();

    m_controller.submit_port(QString::number(new_port));

    EXPECT_FALSE(server().is_running());
    EXPECT_EQ(m_settings.port, new_port);
    EXPECT_EQ(m_controller.status(), "Disabled");
}

TEST_F(mcp_server_controller_test, resubmitting_the_current_port_clears_an_error)
{
    m_controller.set_enabled(true);
    m_controller.submit_port("abc");
    const auto stored = m_store_count;

    m_controller.submit_port(QString::number(m_settings.port));

    EXPECT_EQ(m_controller.status(), listening_status(m_settings.port));
    EXPECT_EQ(m_store_count, stored);
}
