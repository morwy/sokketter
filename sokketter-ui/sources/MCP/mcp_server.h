#ifndef MCP_SERVER_H
#define MCP_SERVER_H

#pragma once

#include <http_server.h>
#include <json/json.hpp>

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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
 * @brief delivers the result of an asynchronous tool call: invoke it exactly once with a function
 * that produces the content array, or throws mcp_tool_error to report a tool failure.
 */
class mcp_completion
{
public:
    using produce_function = std::function<nlohmann::json()>;

    mcp_completion(
        std::function<void(const produce_function &)> deliver, std::function<bool()> is_abandoned);

    auto operator()(const produce_function &produce) const -> void;

    /**
     * @brief whether nobody waits for the answer anymore (the client disconnected): a tool that
     * waits for something may stop, completing is then optional.
     */
    [[nodiscard]] auto is_abandoned() const -> bool;

private:
    std::function<void(const produce_function &)> m_deliver;
    std::function<bool()> m_is_abandoned;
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

    /**
     * @brief alternative to handler for tools that answer later (e.g. waiting for a condition):
     * runs on the GUI thread, must return promptly and invoke the completion once, at any later
     * point from the GUI thread. While the call is pending, the connection does not process
     * further requests, keeping responses in request order.
     */
    std::function<void(const nlohmann::json &arguments, mcp_completion complete)> async_handler;

    /**
     * @brief optional MCP tool annotations (title, readOnlyHint, destructiveHint,
     * idempotentHint, openWorldHint), which clients use to decide which calls to confirm with
     * the user. Listed as given; a title is also listed as the tool's display title.
     */
    nlohmann::json annotations = nullptr;
};

/**
 * @brief resource limits of the MCP server. The defaults are those of the application; tests
 * lower them to exercise the limits quickly.
 */
struct mcp_server_limits
{
    /**
     * @brief upper bound of the request line plus headers; anything larger is rejected.
     */
    qsizetype max_header_size = 64 * 1024;

    /**
     * @brief upper bound of a request body; tool calls are well below 1 KiB, this only guards
     * memory.
     */
    qsizetype max_body_size = 1024 * 1024;

    /**
     * @brief upper bound of simultaneously open connections; an MCP client needs one or two, the
     * limit keeps a misbehaving local process from piling up connections and buffers.
     */
    size_t max_connections = 8;

    /**
     * @brief a connection without traffic for this long is closed. Announced to clients via
     * the Keep-Alive header (in whole seconds, at least one), so that they do not reuse a
     * connection the server is about to close.
     */
    std::chrono::milliseconds idle_timeout = std::chrono::seconds(30);

    /**
     * @brief upper bound of array and object nesting in a request. MCP messages need fewer than
     * ten levels; copying and serializing JSON recurse once per level, so an unbounded depth
     * would let a small request overflow the stack.
     */
    int max_json_depth = 64;

    /**
     * @brief upper bound of requests in a JSON-RPC batch. A batch is served in one go on the GUI
     * thread, and its responses are sent as one; MCP clients no longer send batches since the
     * 2025-06-18 revision, so the limit only keeps a single request from freezing the window.
     */
    size_t max_batch_size = 16;

    /**
     * @brief upper bound of response data a connection may have waiting to be sent. Beyond it no
     * further request of the connection is served until the client has read some, so that a
     * client pipelining requests without reading the responses cannot grow memory without bound.
     * Well above a single response (a screenshot at native resolution is a few MiB at most).
     */
    qint64 max_pending_output = 8 * 1024 * 1024;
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
    explicit mcp_server(QObject *parent = nullptr, const mcp_server_limits &limits = {});
    ~mcp_server() override;

    mcp_server(const mcp_server &) = delete;
    auto operator=(const mcp_server &) -> mcp_server & = delete;

    auto register_tool(mcp_tool tool) -> void;

    /**
     * @brief starts listening on 127.0.0.1:port and [::1]:port (if IPv6 is available); restarts
     * the server if it is already running.
     * @return true in case of success, false otherwise (see error_string()).
     */
    auto start(uint16_t port) -> bool;
    auto stop() -> void;

    [[nodiscard]] auto is_running() const -> bool;
    [[nodiscard]] auto port() const -> uint16_t;
    [[nodiscard]] auto endpoint() const -> QString;
    [[nodiscard]] auto error_string() const -> QString;

private:
    mcp_server_limits m_limits;
    std::vector<mcp_tool> m_tools;

    /**
     * @brief serves the HTTP side: connections, request parsing, limits; owned by this object.
     */
    http_server *m_http = nullptr;

    /**
     * @brief checks an HTTP request as the MCP transport requires (origin, host, path, method,
     * content type, protocol version) and dispatches its JSON-RPC message or batch.
     */
    auto handle_request(const http_request &request, http_server::responder respond,
        http_server::abandoned_check is_abandoned) -> void;

    /**
     * @brief the messages of one HTTP request (one, or the messages of a batch) and their answers
     * as far as given.
     */
    struct exchange
    {
        bool is_batch = false;
        size_t remaining = 0;
        std::vector<std::optional<nlohmann::json>> responses;

        /**
         * @brief delivers the HTTP response once all messages are answered.
         */
        http_server::responder respond;
    };

    /**
     * @brief takes the answer to a message: a JSON-RPC response, or std::nullopt for messages
     * that get none (notifications); invoked once, right away or later.
     */
    using responder = std::function<void(std::optional<nlohmann::json> response)>;

    /**
     * @brief sends the answers of a request once all of its messages are answered.
     */
    static auto finish_exchange(const exchange &done) -> void;

    /**
     * @param is_abandoned whether the client no longer waits for the answer (see
     * mcp_completion::is_abandoned()).
     */
    auto dispatch_message(const nlohmann::json &message, const responder &respond,
        const std::function<bool()> &is_abandoned) -> void;
    [[nodiscard]] auto handle_method(const nlohmann::json &id, const std::string &method,
        const nlohmann::json &params) const -> nlohmann::json;
    [[nodiscard]] auto handle_initialize(const nlohmann::json &params) const -> nlohmann::json;
    [[nodiscard]] auto handle_tools_list() const -> nlohmann::json;

    /**
     * @brief runs a tool call, synchronous and asynchronous tools alike; the answer is given
     * once the tool completes.
     */
    auto start_tool_call(const nlohmann::json &id, const nlohmann::json &params,
        const responder &respond, const std::function<bool()> &is_abandoned) -> void;

    /**
     * @brief validates the parameters of a tools/call request.
     * @return the tool and its arguments object, which refers into params (or to a shared empty
     * object) instead of copying it; throws a JSON-RPC error for invalid parameters.
     */
    [[nodiscard]] auto find_tool_call(const nlohmann::json &params) const
        -> std::pair<const mcp_tool *, const nlohmann::json *>;

    /**
     * @brief runs a tool and wraps its content, or its tool-level failure, into a tool result.
     */
    static auto run_tool(const std::string &name, const std::function<nlohmann::json()> &produce)
        -> nlohmann::json;

    /**
     * @brief a request id must be a string or a number; MCP, unlike JSON-RPC, also rules out
     * null.
     */
    static auto is_valid_request_id(const nlohmann::json &id) -> bool;

    static auto is_loopback_host(const QString &host) -> bool;

    /**
     * @brief only the server's own origin is allowed. A page of any other origin, also one
     * served on another local port, could not read the responses anyway (the server sends no
     * CORS headers); the check keeps it from acting blindly.
     * @param port the port the request arrived on.
     */
    static auto is_allowed_origin(const QByteArray &origin, uint16_t port) -> bool;

    /**
     * @brief whether the Content-Type header names JSON. Browsers send other types (text/plain,
     * forms) cross-origin without asking first, but must ask with a preflight OPTIONS request,
     * which the server refuses, before sending JSON.
     */
    static auto is_json_content_type(const QByteArray &content_type) -> bool;

    /**
     * @param host value of the Host header: a host name or address with an optional port, IPv6
     * addresses in brackets.
     */
    static auto is_allowed_host(const QByteArray &host) -> bool;
};

#endif // MCP_SERVER_H
