#include <mcp_server_controller.h>

#include <app_logger.h>
#include <mcp_server.h>

#include <spdlog/spdlog.h>

#include <utility>

mcp_server_controller::mcp_server_controller(
    load_function load, store_function store, QObject *parent)
    : QObject(parent)
    , m_load(std::move(load))
    , m_store(std::move(store))
    , m_server(new mcp_server(this))
{}

mcp_server_controller::~mcp_server_controller() = default;

auto mcp_server_controller::server() const -> mcp_server &
{
    return *m_server;
}

auto mcp_server_controller::apply() -> void
{
    const auto settings = m_load();

    if (!settings.is_enabled)
    {
        m_server->stop();
        set_status("Disabled");
        return;
    }

    if (m_server->is_running() && m_server->port() == settings.port)
    {
        /**
         * Nothing to restart, but refresh the status in case it shows a rejected input.
         */
        set_status("Listening on " + m_server->endpoint());
        return;
    }

    if (m_server->start(settings.port))
    {
        set_status("Listening on " + m_server->endpoint());
    }
    else
    {
        set_status(QString("Failed to listen on port %1: %2")
                .arg(settings.port)
                .arg(m_server->error_string()));
    }
}

auto mcp_server_controller::set_enabled(bool is_enabled) -> void
{
    auto settings = m_load();
    if (settings.is_enabled != is_enabled)
    {
        settings.is_enabled = is_enabled;
        m_store(settings);
    }

    apply();
}

auto mcp_server_controller::submit_port(const QString &text) -> void
{
    /**
     * @brief the port is validated on submission only, so a half-typed number never restarts the
     * server; an invalid value is reported and left in the field for correction.
     */
    const QString trimmed = text.trimmed();

    bool is_number = false;
    const int port = trimmed.toInt(&is_number);
    if (!is_number || port < 1 || port > UINT16_MAX)
    {
        SPDLOG_LOGGER_WARN(
            APP_LOGGER, "Rejected invalid MCP server port '{}'.", trimmed.toStdString());
        set_status(QString("Invalid port '%1': enter a number from 1 to %2.")
                .arg(trimmed)
                .arg(UINT16_MAX));
        return;
    }

    emit port_changed(static_cast<uint16_t>(port));
    change_port(static_cast<uint16_t>(port));
}

auto mcp_server_controller::status() const -> QString
{
    return m_status;
}

auto mcp_server_controller::change_port(uint16_t port) -> void
{
    auto settings = m_load();

    if (!m_server->is_running() || port == settings.port)
    {
        /**
         * No running server to protect: store the port and (re)apply the setting as usual.
         */
        if (port != settings.port)
        {
            settings.port = port;
            m_store(settings);
        }

        apply();
        return;
    }

    /**
     * @brief a running server is only moved if the new port can be opened; otherwise it keeps
     * serving on the old port, which therefore also stays the stored one.
     */
    if (m_server->start(port))
    {
        settings.port = port;
        m_store(settings);

        set_status("Listening on " + m_server->endpoint());
        return;
    }

    emit port_changed(settings.port);
    set_status(QString("Failed to listen on port %1: %2. Still listening on %3.")
            .arg(port)
            .arg(m_server->error_string())
            .arg(m_server->endpoint()));
}

auto mcp_server_controller::set_status(const QString &status) -> void
{
    m_status = status;
    emit status_changed(status);
}
