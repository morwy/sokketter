#ifndef MCP_SERVER_CONTROLLER_H
#define MCP_SERVER_CONTROLLER_H

#pragma once

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>

class mcp_server;

/**
 * @brief the persisted MCP server settings the controller works on.
 */
struct mcp_server_settings
{
    bool is_enabled = false;
    uint16_t port = 0;
};

/**
 * @brief runs the MCP server according to its settings, as the settings page changes them: turns
 * it on and off, validates a typed port and moves a running server to it only if the new port can
 * be opened. Knows nothing about widgets; the page shows what status_changed() and
 * port_changed() report.
 */
class mcp_server_controller : public QObject
{
    Q_OBJECT

public:
    using load_function = std::function<mcp_server_settings()>;
    using store_function = std::function<void(const mcp_server_settings &)>;

    /**
     * @param load reads the persisted settings.
     * @param store persists changed settings.
     */
    mcp_server_controller(load_function load, store_function store, QObject *parent = nullptr);
    ~mcp_server_controller() override;

    mcp_server_controller(const mcp_server_controller &) = delete;
    auto operator=(const mcp_server_controller &) -> mcp_server_controller & = delete;

    /**
     * @brief the server, to register tools at; owned by the controller.
     */
    [[nodiscard]] auto server() const -> mcp_server &;

    /**
     * @brief starts or stops the server according to the stored settings.
     */
    auto apply() -> void;

    /**
     * @brief stores whether the server is enabled and applies it.
     */
    auto set_enabled(bool is_enabled) -> void;

    /**
     * @brief validates a port as typed by the user and moves the server to it. An invalid port is
     * only reported in the status; the stored port and the running server stay as they are.
     */
    auto submit_port(const QString &text) -> void;

    [[nodiscard]] auto status() const -> QString;

signals:
    /**
     * @brief the status line to show (listening address, disabled, or an error).
     */
    void status_changed(const QString &status);

    /**
     * @brief the port the settings page should show: the normalized typed port, or the stored
     * one again when moving to the typed port failed.
     */
    void port_changed(uint16_t port);

private:
    load_function m_load;
    store_function m_store;
    mcp_server *m_server = nullptr;
    QString m_status;

    auto change_port(uint16_t port) -> void;
    auto set_status(const QString &status) -> void;
};

#endif // MCP_SERVER_CONTROLLER_H
