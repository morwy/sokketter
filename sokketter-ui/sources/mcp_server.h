#ifndef MCP_SERVER_H
#define MCP_SERVER_H

#pragma once

#include <json/json.hpp>

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class QTcpServer;
class QTcpSocket;
class QTimer;

/**
 * @brief error raised by a tool handler to report a tool-level failure (e.g. a widget was not
 * found); it is returned to the client as a tool result with @c isError set, so the model can see
 * and react to it, instead of as a JSON-RPC protocol error.
 */
class mcp_tool_error : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief a single tool exposed over MCP.
 */
struct mcp_tool
{
    std::string name;
    std::string description;

    /**
     * @brief JSON schema of the tool arguments object.
     */
    nlohmann::json input_schema;

    /**
     * @brief runs on the GUI thread and returns the MCP content array of the tool result.
     * @attention must not block or spin a nested event loop (e.g. open a modal dialog): the
     * response is only sent once the handler returns. Defer such actions to the event loop.
     */
    std::function<nlohmann::json(const nlohmann::json &arguments)> handler;
};

/**
 * @brief minimal Model Context Protocol server using the Streamable HTTP transport in its
 * plain-JSON-response form (no SSE streams), listening on the loopback interface only.
 *
 * All sockets live on the thread the server was created on (the GUI thread), hence tool handlers
 * can safely touch widgets.
 */
class mcp_server : public QObject
{
    Q_OBJECT

public:
    explicit mcp_server(QObject *parent = nullptr);
    ~mcp_server() override;

    mcp_server(const mcp_server &) = delete;
    auto operator=(const mcp_server &) -> mcp_server & = delete;

    auto register_tool(mcp_tool tool) -> void;

    /**
     * @brief starts listening on 127.0.0.1:port; restarts the server if it is already running.
     * @return true in case of success, false otherwise (see error_string()).
     */
    auto start(uint16_t port) -> bool;
    auto stop() -> void;

    [[nodiscard]] auto is_running() const -> bool;
    [[nodiscard]] auto port() const -> uint16_t;
    [[nodiscard]] auto endpoint() const -> QString;
    [[nodiscard]] auto error_string() const -> QString;

private:
    struct http_request
    {
        QByteArray method;
        QByteArray path;
        QByteArray version;
        std::map<QByteArray, QByteArray> headers;
        QByteArray body;
    };

    QTcpServer *m_server = nullptr;

    /**
     * @brief state of an accepted connection.
     */
    struct connection
    {
        /**
         * @brief received bytes not yet consumed by a complete request.
         */
        QByteArray buffer;

        /**
         * @brief closes the connection after a period without incoming data; owned by the socket.
         */
        QTimer *idle_timer = nullptr;
    };

    std::map<QTcpSocket *, connection> m_connections;
    std::vector<mcp_tool> m_tools;
    QString m_error;

    auto on_new_connection() -> void;
    auto on_ready_read(QTcpSocket *socket) -> void;

    /**
     * @brief extracts one complete request from the buffer.
     * @return the request once fully received, std::nullopt if more data is needed. An HTTP error
     * response is sent and the socket closed for malformed or oversized requests.
     */
    auto take_request(QTcpSocket *socket, QByteArray &buffer) -> std::optional<http_request>;
    auto handle_http_request(QTcpSocket *socket, const http_request &request) -> void;

    [[nodiscard]] auto handle_message(const nlohmann::json &message)
        -> std::optional<nlohmann::json>;
    [[nodiscard]] auto handle_initialize(const nlohmann::json &params) const -> nlohmann::json;
    [[nodiscard]] auto handle_tools_list() const -> nlohmann::json;
    [[nodiscard]] auto handle_tools_call(const nlohmann::json &params) const -> nlohmann::json;

    static auto is_allowed_origin(const QByteArray &origin) -> bool;
    static auto send_response(QTcpSocket *socket, int status, const QByteArray &reason,
        const QByteArray &content_type, const QByteArray &body, bool keep_alive,
        const std::map<QByteArray, QByteArray> &extra_headers = {}) -> void;
};

#endif // MCP_SERVER_H
