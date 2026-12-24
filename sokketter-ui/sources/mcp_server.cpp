#include <mcp_server.h>

#include <app_logger.h>
#include <libsokketter.h>

#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <tuple>

namespace {
    /**
     * @brief upper bound of the request line plus headers; anything larger is rejected.
     */
    constexpr qsizetype MAX_HEADER_SIZE = 64 * 1024;

    /**
     * @brief upper bound of a request body; tool calls are well below 1 KiB, this only guards
     * memory.
     */
    constexpr qsizetype MAX_BODY_SIZE = 1024 * 1024;

    /**
     * @brief upper bound of simultaneously open connections; an MCP client needs one or two, the
     * limit keeps a misbehaving local process from piling up connections and buffers.
     */
    constexpr size_t MAX_CONNECTIONS = 8;

    /**
     * @brief a connection without incoming data for this long is closed. Announced to clients via
     * the Keep-Alive header, so that they do not reuse a connection the server is about to close.
     */
    constexpr std::chrono::seconds IDLE_TIMEOUT{30};

    /**
     * @brief upper bound of array and object nesting in a request. MCP messages need fewer than
     * ten levels; copying and serializing JSON recurse once per level, so an unbounded depth
     * would let a small request overflow the stack.
     */
    constexpr int MAX_JSON_DEPTH = 64;

    /**
     * @brief upper bound of requests in a JSON-RPC batch. A batch is served in one go on the GUI
     * thread, and its responses are sent as one; MCP clients no longer send batches since the
     * 2025-06-18 revision, so the limit only keeps a single request from freezing the window.
     */
    constexpr size_t MAX_BATCH_SIZE = 16;

    /**
     * @brief upper bound of response data a connection may have waiting to be sent. Beyond it no
     * further request of the connection is served until the client has read some, so that a
     * client pipelining requests without reading the responses cannot grow memory without bound.
     * Well above a single response (a screenshot at native resolution is a few MiB at most).
     */
    constexpr qint64 MAX_PENDING_OUTPUT = 8 * 1024 * 1024;

    constexpr auto MCP_PATH = "/mcp";

    /**
     * @brief protocol revisions the server speaks, newest first; the server only ever returns plain
     * JSON responses and needs none of the revision-specific features.
     */
    constexpr std::array<const char *, 4> SUPPORTED_PROTOCOL_VERSIONS = {
        "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

    constexpr auto SERVER_INSTRUCTIONS =
        "Controls the sokketter desktop application (a power strip manager) for UI testing. "
        "Start with get_ui_state to see the current page, lists, dialogs and whether the "
        "application is busy; use list_widgets to discover widget names, then act with click, "
        "set_text and answer_dialog. Actions run on the UI event loop and device I/O runs in the "
        "background, so after an action call wait_for_idle, which returns the resulting state "
        "once the application has settled. Toggling sockets switches real mains power on "
        "connected devices.";

    namespace jsonrpc_code {
        constexpr int PARSE_ERROR = -32700;
        constexpr int INVALID_REQUEST = -32600;
        constexpr int METHOD_NOT_FOUND = -32601;
        constexpr int INVALID_PARAMS = -32602;
        constexpr int INTERNAL_ERROR = -32603;
    } // namespace jsonrpc_code

    /**
     * @brief protocol-level failure of a JSON-RPC request.
     */
    struct jsonrpc_error
    {
        int code;
        std::string message;
    };

    auto make_error(const nlohmann::json &id, int code, const std::string &message)
        -> nlohmann::json
    {
        return nlohmann::json{
            {"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
    }

    auto make_result(const nlohmann::json &id, nlohmann::json result) -> nlohmann::json
    {
        return nlohmann::json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
    }

    /**
     * @brief serializes a response body. Error messages may quote request bytes that are not
     * valid UTF-8 (a header value, the parser's view of a broken body); those are replaced
     * rather than thrown on, which would end the application.
     */
    auto to_body(const nlohmann::json &message) -> QByteArray
    {
        return QByteArray::fromStdString(
            message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    }

    /**
     * @brief whether arrays and objects in the JSON text nest deeper than MAX_JSON_DEPTH. Checked
     * before parsing, as the parsed document could not even be copied safely. Brackets inside
     * strings are skipped; malformed text is left for the parser to reject.
     */
    auto is_nested_too_deep(const QByteArray &text) -> bool
    {
        int depth = 0;
        bool is_in_string = false;
        bool is_escaped = false;

        for (const char character : text)
        {
            if (is_in_string)
            {
                if (is_escaped)
                {
                    is_escaped = false;
                }
                else if (character == '\\')
                {
                    is_escaped = true;
                }
                else if (character == '"')
                {
                    is_in_string = false;
                }
            }
            else if (character == '"')
            {
                is_in_string = true;
            }
            else if (character == '[' || character == '{')
            {
                if (++depth > MAX_JSON_DEPTH)
                {
                    return true;
                }
            }
            else if (character == ']' || character == '}')
            {
                --depth;
            }
        }

        return false;
    }

    /**
     * @brief whether the tool's input schema lists its arguments and allows no others (see
     * mcp_server::register_tool()).
     */
    auto has_closed_properties(const nlohmann::json &schema) -> bool
    {
        const auto properties = schema.find("properties");
        const auto additional = schema.find("additionalProperties");
        return properties != schema.end() && properties->is_object() &&
               additional != schema.end() && *additional == false;
    }

    /**
     * @brief refuses arguments the tool's input schema does not declare. A misspelled optional
     * argument (doubleclick for double_click) would otherwise be ignored silently, and the call
     * do something other than asked. Reported as a tool error, which the model can correct.
     */
    auto ensure_known_arguments(const mcp_tool &tool, const nlohmann::json &arguments) -> void
    {
        if (!has_closed_properties(tool.input_schema))
        {
            return;
        }

        const auto &properties = tool.input_schema["properties"];
        for (const auto &[name, value] : arguments.items())
        {
            if (properties.contains(name))
            {
                continue;
            }

            std::string accepted;
            for (const auto &[property, schema] : properties.items())
            {
                accepted += (accepted.empty() ? "" : ", ") + property;
            }

            throw mcp_tool_error("Unknown argument '" + name + "'; '" + tool.name +
                                 "' accepts: " + (accepted.empty() ? "none" : accepted) + ".");
        }
    }

    /**
     * @brief the params of a JSON-RPC message, without copying them.
     */
    auto params_of(const nlohmann::json &message) -> const nlohmann::json &
    {
        static const auto empty = nlohmann::json::object();
        const auto it = message.find("params");
        return it != message.end() ? *it : empty;
    }
} // namespace

mcp_completion::mcp_completion(
    std::function<void(const produce_function &)> deliver, std::function<bool()> is_abandoned)
    : m_deliver(std::move(deliver))
    , m_is_abandoned(std::move(is_abandoned))
{}

auto mcp_completion::operator()(const produce_function &produce) const -> void
{
    m_deliver(produce);
}

auto mcp_completion::is_abandoned() const -> bool
{
    return m_is_abandoned && m_is_abandoned();
}

mcp_server::mcp_server(QObject *parent)
    : QObject(parent)
{}

mcp_server::~mcp_server()
{
    stop();
}

auto mcp_server::register_tool(mcp_tool tool) -> void
{
    /**
     * @brief a schema that lists its properties is taken as complete, and announced as such, so
     * that clients see the same rule calls are checked against (see ensure_known_arguments()).
     */
    if (tool.input_schema.is_object() && tool.input_schema.contains("properties") &&
        !tool.input_schema.contains("additionalProperties"))
    {
        tool.input_schema["additionalProperties"] = false;
    }

    m_tools.push_back(std::move(tool));
}

auto mcp_server::open_listeners(uint16_t port) -> std::vector<QTcpServer *>
{
    /**
     * @brief with port 0 the IPv4 listener picks a free port, which another program may hold on
     * the IPv6 loopback address; another free port is tried then.
     */
    constexpr int MAX_ATTEMPTS = 5;

    for (int attempt = 0; attempt < MAX_ATTEMPTS; ++attempt)
    {
        /**
         * Loopback only: the server grants full control over the UI (and thereby over the mains
         * power of connected sockets) without any authentication.
         */
        auto *ipv4 = new QTcpServer(this);
        if (!ipv4->listen(QHostAddress::LocalHost, port))
        {
            m_error = ipv4->errorString();
            delete ipv4;
            return {};
        }

        auto *ipv6 = new QTcpServer(this);
        if (ipv6->listen(QHostAddress::LocalHostIPv6, ipv4->serverPort()))
        {
            return {ipv4, ipv6};
        }

        const auto error = ipv6->serverError();
        const auto error_string = ipv6->errorString();
        delete ipv6;

        if (error != QAbstractSocket::AddressInUseError)
        {
            /**
             * IPv6 is disabled or unavailable on this system: nothing can reach the server
             * through ::1 then, IPv4 alone serves every client.
             */
            SPDLOG_LOGGER_WARN(APP_LOGGER,
                "MCP server listens on IPv4 only, the IPv6 loopback address is unavailable: {}",
                error_string.toStdString());
            return {ipv4};
        }

        delete ipv4;

        /**
         * A requested port held by another program on ::1 fails the start: clients resolving
         * "localhost" to ::1 would reach that program instead of this server.
         */
        if (port != 0)
        {
            m_error = QStringLiteral("The port is in use on the IPv6 loopback address: %1")
                          .arg(error_string);
            return {};
        }
    }

    m_error = QStringLiteral("No port is free on both loopback addresses.");
    return {};
}

auto mcp_server::start(uint16_t port) -> bool
{
    /**
     * @brief open the new listeners before touching the current ones: if the port cannot be
     * opened (e.g. it is taken), a running server keeps serving on its old port instead of
     * leaving the client without any way back.
     */
    auto listeners = open_listeners(port);
    if (listeners.empty())
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Failed starting the MCP server on port {}: {}", port,
            m_error.toStdString());
        return false;
    }

    stop();

    m_listeners = std::move(listeners);
    for (auto *listener : m_listeners)
    {
        QObject::connect(listener, &QTcpServer::newConnection, this,
            [this, listener]() { on_new_connection(listener); });
    }

    m_error.clear();
    SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP server is listening on {} ({}).", endpoint().toStdString(),
        m_listeners.size() > 1 ? "IPv4 and IPv6" : "IPv4 only");
    return true;
}

auto mcp_server::stop() -> void
{
    if (!m_listeners.empty())
    {
        /**
         * Accepted connections are re-parented to this object (see on_new_connection()), so
         * deleting the listeners does not cut off responses still being flushed below.
         */
        for (auto *listener : m_listeners)
        {
            listener->close();
            delete listener;
        }

        m_listeners.clear();
        SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP server was stopped.");
    }

    /**
     * Collect the sockets first: closing a socket may emit disconnected() synchronously, which
     * erases it from the connection map. A graceful close is used instead of abort() so that a
     * response still in the write buffer is delivered; requests arriving afterwards are ignored as
     * the socket left the connection map.
     *
     * A connection with a request in progress (e.g. the very click that switched the server off)
     * stays until it is answered, then closes (see finish_exchange()).
     */
    std::vector<QTcpSocket *> sockets;
    for (auto it = m_connections.begin(); it != m_connections.end();)
    {
        if (it->second.is_waiting)
        {
            it->second.is_closing = true;
            ++it;
            continue;
        }

        sockets.push_back(it->first);
        it = m_connections.erase(it);
    }

    for (auto *socket : sockets)
    {
        socket->disconnectFromHost();
    }
}

auto mcp_server::is_running() const -> bool
{
    return !m_listeners.empty();
}

auto mcp_server::port() const -> uint16_t
{
    return m_listeners.empty() ? 0 : m_listeners.front()->serverPort();
}

auto mcp_server::endpoint() const -> QString
{
    return QStringLiteral("http://127.0.0.1:%1%2").arg(port()).arg(MCP_PATH);
}

auto mcp_server::error_string() const -> QString
{
    return m_error;
}

auto mcp_server::on_new_connection(QTcpServer *listener) -> void
{
    while (listener->hasPendingConnections())
    {
        auto *socket = listener->nextPendingConnection();
        if (socket == nullptr)
        {
            continue;
        }

        /**
         * The listeners are replaced when the port changes; owning the socket here keeps a
         * connection alive until its pending response is delivered.
         */
        socket->setParent(this);

        if (m_connections.size() >= MAX_CONNECTIONS)
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER,
                "MCP server refused a connection, {} connections are already open.",
                MAX_CONNECTIONS);

            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            send_response(socket, 503, "Service Unavailable", "text/plain",
                "Too many open connections.", false, {{"Retry-After", "1"}});
            continue;
        }

        auto *idle_timer = new QTimer(socket);
        idle_timer->setSingleShot(true);
        idle_timer->setInterval(IDLE_TIMEOUT);
        QObject::connect(idle_timer, &QTimer::timeout, socket, [socket]() {
            SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP server closes an idle connection.");

            /**
             * A graceful close waits until all pending data was written, which never happens for
             * a client that stopped reading; its unsent responses would be held forever.
             */
            if (socket->bytesToWrite() > 0)
            {
                socket->abort();
                return;
            }

            socket->disconnectFromHost();
        });
        idle_timer->start();

        m_connections[socket] = connection{{}, idle_timer};

        QObject::connect(
            socket, &QTcpSocket::readyRead, this, [this, socket]() { on_ready_read(socket); });
        QObject::connect(socket, &QTcpSocket::bytesWritten, this,
            [this, socket]() { on_bytes_written(socket); });
        QObject::connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            m_connections.erase(socket);
            socket->deleteLater();
        });
    }
}

auto mcp_server::on_ready_read(QTcpSocket *socket) -> void
{
    auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end())
    {
        return;
    }

    auto &state = connection_it->second;
    if (state.is_closing)
    {
        socket->readAll();
        return;
    }

    state.buffer.append(socket->readAll());

    if (state.is_waiting || state.is_scheduled || state.is_paused)
    {
        /**
         * Requests pipelined behind a pending asynchronous call, or behind requests not yet
         * served, stay buffered until their turn; a client that keeps sending meanwhile is cut
         * off instead of growing the buffer without bound.
         */
        if (state.buffer.size() > MAX_HEADER_SIZE + MAX_BODY_SIZE)
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER,
                "MCP server closes a connection that kept sending while requests were pending.");
            socket->abort();
            return;
        }

        if (state.is_waiting)
        {
            return;
        }
    }

    state.idle_timer->start();
    if (!state.is_scheduled && !state.is_paused)
    {
        process_buffer(socket);
    }
}

auto mcp_server::on_bytes_written(QTcpSocket *socket) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end())
    {
        return;
    }

    auto &state = connection_it->second;

    /**
     * @brief a client reading a large response is active even if it sends nothing meanwhile.
     */
    if (!state.is_waiting)
    {
        state.idle_timer->start();
    }

    if (state.is_paused && socket->bytesToWrite() <= MAX_PENDING_OUTPUT)
    {
        state.is_paused = false;
        schedule_processing(socket);
    }
}

auto mcp_server::schedule_processing(QTcpSocket *socket) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end() || connection_it->second.is_scheduled)
    {
        return;
    }

    connection_it->second.is_scheduled = true;

    const QPointer<QTcpSocket> guard(socket);
    QTimer::singleShot(0, this, [this, guard]() {
        if (guard == nullptr)
        {
            return;
        }

        const auto it = m_connections.find(guard.data());
        if (it == m_connections.end())
        {
            return;
        }

        it->second.is_scheduled = false;
        process_buffer(guard);
    });
}

auto mcp_server::process_buffer(QTcpSocket *socket) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end() || connection_it->second.is_waiting ||
        socket->state() != QAbstractSocket::ConnectedState)
    {
        return;
    }

    if (socket->bytesToWrite() > MAX_PENDING_OUTPUT)
    {
        /**
         * Resumed by on_bytes_written() once the client has read enough.
         */
        connection_it->second.is_paused = true;
        return;
    }

    auto request = take_request(socket, connection_it->second.buffer);
    if (!request.has_value())
    {
        return;
    }

    /**
     * @brief this runs from socket and timer signals: an exception escaping into the Qt event
     * loop would end the application, so a failing request only costs its connection.
     */
    try
    {
        handle_http_request(socket, request.value());
    }
    catch (const std::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(
            APP_LOGGER, "MCP server failed to handle a request: {}", exception.what());
        fail_connection(socket);
        return;
    }
    catch (...)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "MCP server failed to handle a request.");
        fail_connection(socket);
        return;
    }

    /**
     * The handler may have closed the socket or started an asynchronous call, which resumes
     * serving once answered.
     */
    const auto after_it = m_connections.find(socket);
    if (after_it != m_connections.end() && !after_it->second.is_waiting &&
        !after_it->second.buffer.isEmpty() && socket->state() == QAbstractSocket::ConnectedState)
    {
        schedule_processing(socket);
    }
}

auto mcp_server::fail_connection(QTcpSocket *socket) -> void
{
    try
    {
        if (socket->state() == QAbstractSocket::ConnectedState)
        {
            send_response(socket, 500, "Internal Server Error", "text/plain",
                "Internal server error.", false);
            return;
        }
    }
    catch (...)
    {
        /**
         * Nothing more can be done for this connection than to drop it.
         */
    }

    socket->abort();
}

auto mcp_server::take_request(QTcpSocket *socket, QByteArray &buffer) -> std::optional<http_request>
{
    const auto header_end = buffer.indexOf("\r\n\r\n");
    if (header_end < 0)
    {
        if (buffer.size() > MAX_HEADER_SIZE)
        {
            send_response(socket, 431, "Request Header Fields Too Large", "text/plain",
                "Request headers are too large.", false);
        }

        return std::nullopt;
    }

    http_request request;

    const auto lines = buffer.left(header_end).split('\n');
    const auto request_line = lines.value(0).trimmed().split(' ');
    if (request_line.size() != 3)
    {
        send_response(socket, 400, "Bad Request", "text/plain", "Malformed request line.", false);
        return std::nullopt;
    }

    request.method = request_line[0];
    request.path = request_line[1];
    request.version = request_line[2];

    for (qsizetype line_index = 1; line_index < lines.size(); ++line_index)
    {
        const auto &line = lines[line_index];
        const auto colon = line.indexOf(':');
        if (colon <= 0)
        {
            continue;
        }

        request.headers[line.left(colon).trimmed().toLower()] = line.mid(colon + 1).trimmed();
    }

    qsizetype content_length = 0;
    if (const auto it = request.headers.find("content-length"); it != request.headers.end())
    {
        bool is_valid = false;
        content_length = it->second.toLongLong(&is_valid);
        if (!is_valid || content_length < 0)
        {
            send_response(
                socket, 400, "Bad Request", "text/plain", "Invalid Content-Length.", false);
            return std::nullopt;
        }
    }
    else if (request.headers.count("transfer-encoding") > 0)
    {
        send_response(socket, 411, "Length Required", "text/plain",
            "Chunked transfer encoding is not supported.", false);
        return std::nullopt;
    }

    if (content_length > MAX_BODY_SIZE)
    {
        send_response(
            socket, 413, "Content Too Large", "text/plain", "Request body is too large.", false);
        return std::nullopt;
    }

    const auto body_start = header_end + 4;
    if (buffer.size() - body_start < content_length)
    {
        return std::nullopt;
    }

    request.body = buffer.mid(body_start, content_length);
    buffer.remove(0, body_start + content_length);

    return request;
}

auto mcp_server::handle_http_request(QTcpSocket *socket, const http_request &request) -> void
{
    bool keep_alive = request.version != "HTTP/1.0";
    if (const auto it = request.headers.find("connection"); it != request.headers.end())
    {
        keep_alive = it->second.toLower() != "close";
    }

    /**
     * @brief DNS rebinding protection required by the MCP transport specification: a browser
     * page from a foreign origin must not be able to drive the application.
     */
    if (const auto it = request.headers.find("origin"); it != request.headers.end())
    {
        if (!is_allowed_origin(it->second, socket->localPort()))
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER, "MCP server rejected a request from origin '{}'.",
                it->second.toStdString());
            send_response(socket, 403, "Forbidden", "text/plain", "Origin is not allowed.", false);
            return;
        }
    }

    /**
     * @brief DNS rebinding protection for clients that send no Origin: a host name an attacker
     * pointed at 127.0.0.1 still shows in the Host header. Requests without one (allowed before
     * HTTP/1.1) cannot come from a browser, which always sends it.
     */
    if (const auto it = request.headers.find("host"); it != request.headers.end())
    {
        if (!is_allowed_host(it->second))
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER, "MCP server rejected a request for host '{}'.",
                it->second.toStdString());
            send_response(socket, 403, "Forbidden", "text/plain", "Host is not allowed.", false);
            return;
        }
    }

    const auto path = request.path.split('?').value(0);
    if (path != MCP_PATH)
    {
        send_response(socket, 404, "Not Found", "text/plain", "Not found.", keep_alive);
        return;
    }

    if (request.method != "POST")
    {
        /**
         * GET would open a server-to-client SSE stream and DELETE would end a session; the
         * server offers neither, which the transport specification allows via 405.
         */
        send_response(socket, 405, "Method Not Allowed", "text/plain", "Only POST is supported.",
            keep_alive, {{"Allow", "POST"}});
        return;
    }

    const auto content_type = request.headers.find("content-type");
    if (content_type == request.headers.end() || !is_json_content_type(content_type->second))
    {
        SPDLOG_LOGGER_WARN(APP_LOGGER, "MCP server rejected a request with Content-Type '{}'.",
            content_type != request.headers.end() ? content_type->second.toStdString() : "");
        send_response(socket, 415, "Unsupported Media Type", "text/plain",
            "Content-Type must be application/json.", keep_alive);
        return;
    }

    /**
     * @brief clients send the negotiated version with every request after initialization; the
     * transport specification requires 400 for one the server does not support. Without the
     * header an older client (2025-03-26) is assumed, which is supported.
     */
    if (const auto it = request.headers.find("mcp-protocol-version"); it != request.headers.end())
    {
        const auto version = it->second.toStdString();
        if (std::find(SUPPORTED_PROTOCOL_VERSIONS.begin(), SUPPORTED_PROTOCOL_VERSIONS.end(),
                version) == SUPPORTED_PROTOCOL_VERSIONS.end())
        {
            const auto response = make_error(nullptr, jsonrpc_code::INVALID_REQUEST,
                "Unsupported MCP protocol version: " + version);
            send_response(
                socket, 400, "Bad Request", "application/json", to_body(response), keep_alive);
            return;
        }
    }

    if (is_nested_too_deep(request.body))
    {
        const auto response = make_error(nullptr, jsonrpc_code::INVALID_REQUEST,
            "JSON nesting exceeds " + std::to_string(MAX_JSON_DEPTH) + " levels.");
        send_response(
            socket, 400, "Bad Request", "application/json", to_body(response), keep_alive);
        return;
    }

    nlohmann::json message;
    try
    {
        message = nlohmann::json::parse(
            request.body.constData(), request.body.constData() + request.body.size());
    }
    catch (const nlohmann::json::parse_error &exception)
    {
        const auto response = make_error(
            nullptr, jsonrpc_code::PARSE_ERROR, std::string("Parse error: ") + exception.what());
        send_response(
            socket, 400, "Bad Request", "application/json", to_body(response), keep_alive);
        return;
    }

    if (message.is_array() && message.empty())
    {
        /**
         * JSON-RPC answers an empty batch with a single error rather than an empty array.
         */
        send_response(socket, 200, "OK", "application/json",
            to_body(make_error(nullptr, jsonrpc_code::INVALID_REQUEST, "Batch must not be empty.")),
            keep_alive);
        return;
    }

    if (message.is_array() && message.size() > MAX_BATCH_SIZE)
    {
        const auto response = make_error(nullptr, jsonrpc_code::INVALID_REQUEST,
            "Batch must not hold more than " + std::to_string(MAX_BATCH_SIZE) + " requests.");
        send_response(
            socket, 400, "Bad Request", "application/json", to_body(response), keep_alive);
        return;
    }

    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end())
    {
        return;
    }

    /**
     * @brief the connection serves no further request until every message of this one is
     * answered, which keeps the responses in request order. Most messages are answered right
     * away; tool calls may answer later.
     */
    connection_it->second.is_waiting = true;
    connection_it->second.idle_timer->stop();

    /**
     * Batches were removed from the 2025-06-18 revision but older clients may still send them;
     * their messages are answered together once the last one is.
     */
    const bool is_batch = message.is_array();
    const size_t count = is_batch ? message.size() : 1;
    auto pending = std::make_shared<exchange>(
        exchange{is_batch, keep_alive, count, std::vector<std::optional<nlohmann::json>>(count)});

    const QPointer<mcp_server> self(this);
    const QPointer<QTcpSocket> guard(socket);

    /**
     * A connection the server closes after the answer (see stop()) still waits for it.
     */
    const auto is_abandoned = [self, guard]() {
        return self == nullptr || guard == nullptr ||
               guard->state() != QAbstractSocket::ConnectedState;
    };

    for (size_t index = 0; index < count; ++index)
    {
        dispatch_message(
            is_batch ? message.at(index) : message,
            [self, guard, pending, index](std::optional<nlohmann::json> response) {
                pending->responses[index] = std::move(response);
                if (--pending->remaining == 0 && self != nullptr && guard != nullptr)
                {
                    self->finish_exchange(guard, *pending);
                }
            },
            is_abandoned);
    }
}

auto mcp_server::finish_exchange(QTcpSocket *socket, const exchange &done) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end())
    {
        return;
    }

    /**
     * @brief a connection of a server that was stopped meanwhile gets its answer, then closes
     * (see stop()).
     */
    const bool is_closing = connection_it->second.is_closing;
    if (is_closing)
    {
        m_connections.erase(connection_it);
    }
    else
    {
        connection_it->second.is_waiting = false;
        connection_it->second.idle_timer->start();
    }

    if (socket->state() != QAbstractSocket::ConnectedState)
    {
        return;
    }

    std::optional<nlohmann::json> response;
    if (done.is_batch)
    {
        auto responses = nlohmann::json::array();
        for (const auto &item : done.responses)
        {
            if (item.has_value())
            {
                responses.push_back(item.value());
            }
        }

        if (!responses.empty())
        {
            response = std::move(responses);
        }
    }
    else
    {
        response = done.responses.front();
    }

    const bool keep_alive = done.keep_alive && !is_closing;
    if (!response.has_value())
    {
        /**
         * Notifications and responses get an empty 202 Accepted as per the transport
         * specification.
         */
        send_response(socket, 202, "Accepted", "", {}, keep_alive);
    }
    else
    {
        send_response(socket, 200, "OK", "application/json", to_body(response.value()), keep_alive);
    }

    /**
     * Requests that arrived meanwhile are served on the next event loop iteration, so that an
     * answer given from within a handler does not recurse into it.
     */
    if (!is_closing)
    {
        schedule_processing(socket);
    }
}

auto mcp_server::dispatch_message(const nlohmann::json &message, const responder &respond,
    const std::function<bool()> &is_abandoned) -> void
{
    if (!message.is_object())
    {
        respond(make_error(nullptr, jsonrpc_code::INVALID_REQUEST, "Invalid JSON-RPC message."));
        return;
    }

    /**
     * @brief errors echo the id where it is usable, so that the client can match them to its
     * request; JSON-RPC requires null where it is not.
     */
    const bool has_id = message.contains("id");
    const auto id = has_id && is_valid_request_id(message["id"]) ? message["id"] : nlohmann::json();

    if (!message.contains("jsonrpc") || message["jsonrpc"] != "2.0")
    {
        respond(make_error(id, jsonrpc_code::INVALID_REQUEST, "Invalid JSON-RPC message."));
        return;
    }

    if (!message.contains("method"))
    {
        /**
         * A response to a server-initiated request; the server never sends any, so ignore it.
         */
        respond(std::nullopt);
        return;
    }

    if (has_id && id.is_null())
    {
        respond(make_error(
            nullptr, jsonrpc_code::INVALID_REQUEST, "Request id must be a string or a number."));
        return;
    }

    const bool is_request = has_id;
    if (!message["method"].is_string())
    {
        respond(make_error(id, jsonrpc_code::INVALID_REQUEST, "Method must be a string."));
        return;
    }

    const auto method = message["method"].get<std::string>();
    const auto &params = params_of(message);

    if (!is_request)
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP server received notification '{}'.", method);
        respond(std::nullopt);
        return;
    }

    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP server received request '{}'.", method);

    if (method == "tools/call")
    {
        start_tool_call(id, params, respond, is_abandoned);
        return;
    }

    respond(handle_method(id, method, params));
}

auto mcp_server::handle_method(const nlohmann::json &id, const std::string &method,
    const nlohmann::json &params) const -> nlohmann::json
{
    try
    {
        if (method == "initialize")
        {
            return make_result(id, handle_initialize(params));
        }

        if (method == "ping")
        {
            return make_result(id, nlohmann::json::object());
        }

        if (method == "tools/list")
        {
            return make_result(id, handle_tools_list());
        }

        return make_error(id, jsonrpc_code::METHOD_NOT_FOUND, "Method not found: " + method);
    }
    catch (const jsonrpc_error &error)
    {
        return make_error(id, error.code, error.message);
    }
    catch (const std::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "MCP request '{}' failed: {}", method, exception.what());
        return make_error(id, jsonrpc_code::INTERNAL_ERROR, exception.what());
    }
    catch (...)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "MCP request '{}' failed.", method);
        return make_error(id, jsonrpc_code::INTERNAL_ERROR, "Internal error.");
    }
}

auto mcp_server::handle_initialize(const nlohmann::json &params) const -> nlohmann::json
{
    std::string protocol_version = SUPPORTED_PROTOCOL_VERSIONS.front();
    if (params.is_object() && params.contains("protocolVersion") &&
        params["protocolVersion"].is_string())
    {
        const auto requested = params["protocolVersion"].get<std::string>();
        const auto it = std::find(
            SUPPORTED_PROTOCOL_VERSIONS.begin(), SUPPORTED_PROTOCOL_VERSIONS.end(), requested);
        if (it != SUPPORTED_PROTOCOL_VERSIONS.end())
        {
            protocol_version = requested;
        }
    }

    return nlohmann::json{
        {"protocolVersion", protocol_version},
        {"capabilities", {{"tools", {{"listChanged", false}}}}},
        {"serverInfo", {{"name", "sokketter"}, {"title", "sokketter UI test automation"},
                           {"version", sokketter::version().to_string()}}},
        {"instructions", SERVER_INSTRUCTIONS},
    };
}

auto mcp_server::handle_tools_list() const -> nlohmann::json
{
    auto tools = nlohmann::json::array();
    for (const auto &tool : m_tools)
    {
        nlohmann::json listed{{"name", tool.name}, {"description", tool.description},
            {"inputSchema", tool.input_schema}};
        if (tool.annotations.is_object())
        {
            listed["annotations"] = tool.annotations;
            if (const auto title = tool.annotations.find("title"); title != tool.annotations.end())
            {
                listed["title"] = *title;
            }
        }

        tools.push_back(std::move(listed));
    }

    return nlohmann::json{{"tools", std::move(tools)}};
}

auto mcp_server::find_tool_call(const nlohmann::json &params) const
    -> std::pair<const mcp_tool *, const nlohmann::json *>
{
    if (!params.is_object() || !params.contains("name") || !params["name"].is_string())
    {
        throw jsonrpc_error{jsonrpc_code::INVALID_PARAMS, "Tool name is missing."};
    }

    const auto name = params["name"].get<std::string>();
    const auto tool_it = std::find_if(m_tools.begin(), m_tools.end(),
        [&name](const mcp_tool &tool) { return tool.name == name; });
    if (tool_it == m_tools.end())
    {
        throw jsonrpc_error{jsonrpc_code::INVALID_PARAMS, "Unknown tool: " + name};
    }

    static const auto no_arguments = nlohmann::json::object();
    const auto arguments_it = params.find("arguments");
    if (arguments_it == params.end() || arguments_it->is_null())
    {
        return {&*tool_it, &no_arguments};
    }

    if (!arguments_it->is_object())
    {
        throw jsonrpc_error{jsonrpc_code::INVALID_PARAMS, "Tool arguments must be an object."};
    }

    return {&*tool_it, &*arguments_it};
}

auto mcp_server::start_tool_call(const nlohmann::json &id, const nlohmann::json &params,
    const responder &respond, const std::function<bool()> &is_abandoned) -> void
{
    /**
     * @attention arguments refers into params: handlers receive it by reference and must copy
     * whatever they keep beyond the call.
     */
    const mcp_tool *tool = nullptr;
    const nlohmann::json *arguments = nullptr;
    try
    {
        std::tie(tool, arguments) = find_tool_call(params);
    }
    catch (const jsonrpc_error &error)
    {
        respond(make_error(id, error.code, error.message));
        return;
    }

    /**
     * @attention arguments are not logged: set_text may carry a device password.
     */
    SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP server calls tool '{}'.", tool->name);

    auto is_completed = std::make_shared<bool>(false);
    const mcp_completion complete(
        [respond, is_completed, id, name = tool->name](
            const mcp_completion::produce_function &produce) {
            if (*is_completed)
            {
                SPDLOG_LOGGER_ERROR(
                    APP_LOGGER, "MCP tool '{}' completed more than once, ignoring.", name);
                return;
            }

            *is_completed = true;
            respond(make_result(id, run_tool(name, produce)));
        },
        is_abandoned);

    /**
     * @brief one path for both kinds of tools: a synchronous one completes right away. Whatever
     * fails before completing (unknown arguments, a handler throwing on wrongly typed ones) is
     * handed to run_tool(), which turns every kind of exception into a tool error; none may
     * escape into the event loop, where it would end the application.
     */
    try
    {
        ensure_known_arguments(*tool, *arguments);
        if (tool->async_handler)
        {
            tool->async_handler(*arguments, complete);
        }
        else
        {
            complete([tool, arguments]() { return tool->handler(*arguments); });
        }
    }
    catch (...)
    {
        complete([exception = std::current_exception()]() -> nlohmann::json {
            std::rethrow_exception(exception);
        });
    }
}

auto mcp_server::run_tool(const std::string &name, const std::function<nlohmann::json()> &produce)
    -> nlohmann::json
{
    try
    {
        return nlohmann::json{{"content", produce()}, {"isError", false}};
    }
    catch (const mcp_tool_error &error)
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP tool '{}' failed: {}", name, error.what());
        return nlohmann::json{
            {"content", nlohmann::json::array({{{"type", "text"}, {"text", error.what()}}})},
            {"isError", true}};
    }
    catch (const nlohmann::json::exception &exception)
    {
        /**
         * Wrongly typed arguments surface as JSON type errors; report them to the model as a
         * tool error so it can correct the call.
         */
        return nlohmann::json{
            {"content", nlohmann::json::array({{{"type", "text"},
                            {"text", std::string("Invalid arguments: ") + exception.what()}}})},
            {"isError", true}};
    }
    catch (const std::exception &exception)
    {
        /**
         * A defect in the tool rather than a wrong call; reported to the model, and logged, so
         * that it does not take the application down.
         */
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "MCP tool '{}' failed: {}", name, exception.what());
        return nlohmann::json{
            {"content", nlohmann::json::array({{{"type", "text"},
                            {"text", std::string("Internal error: ") + exception.what()}}})},
            {"isError", true}};
    }
    catch (...)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "MCP tool '{}' failed.", name);
        return nlohmann::json{
            {"content", nlohmann::json::array({{{"type", "text"}, {"text", "Internal error."}}})},
            {"isError", true}};
    }
}

auto mcp_server::is_allowed_origin(const QByteArray &origin, uint16_t port) -> bool
{
    if (origin == "null")
    {
        return false;
    }

    const QUrl url(QString::fromLatin1(origin));
    return url.scheme() == QStringLiteral("http") && is_loopback_host(url.host()) &&
           url.port(80) == port;
}

auto mcp_server::is_json_content_type(const QByteArray &content_type) -> bool
{
    const auto media_type = content_type.split(';').value(0).trimmed().toLower();
    return media_type == "application/json";
}

auto mcp_server::is_valid_request_id(const nlohmann::json &id) -> bool
{
    return id.is_string() || id.is_number();
}

auto mcp_server::is_loopback_host(const QString &host) -> bool
{
    const auto lower = host.toLower();
    return lower == "localhost" || lower == "127.0.0.1" || lower == "::1";
}

auto mcp_server::is_allowed_host(const QByteArray &host) -> bool
{
    /**
     * Parsed as the authority of a URL, which handles the optional port and bracketed IPv6
     * addresses; anything else (a path, credentials) makes it no plain host and is refused.
     */
    const QUrl url(QStringLiteral("http://") + QString::fromLatin1(host));
    return url.isValid() && url.userInfo().isEmpty() && url.path().isEmpty() && !url.hasQuery() &&
           !url.hasFragment() && is_loopback_host(url.host());
}

auto mcp_server::send_response(QTcpSocket *socket, int status, const QByteArray &reason,
    const QByteArray &content_type, const QByteArray &body, bool keep_alive,
    const std::map<QByteArray, QByteArray> &extra_headers) -> void
{
    QByteArray response;
    response.append("HTTP/1.1 ");
    response.append(QByteArray::number(status));
    response.append(' ');
    response.append(reason);
    response.append("\r\n");

    if (!content_type.isEmpty())
    {
        response.append("Content-Type: ");
        response.append(content_type);
        response.append("\r\n");
    }

    response.append("Content-Length: ");
    response.append(QByteArray::number(body.size()));
    response.append("\r\n");

    if (keep_alive)
    {
        response.append("Connection: keep-alive\r\nKeep-Alive: timeout=");
        response.append(QByteArray::number(static_cast<qlonglong>(IDLE_TIMEOUT.count())));
        response.append("\r\n");
    }
    else
    {
        response.append("Connection: close\r\n");
    }

    for (const auto &[name, value] : extra_headers)
    {
        response.append(name);
        response.append(": ");
        response.append(value);
        response.append("\r\n");
    }

    response.append("\r\n");
    response.append(body);

    socket->write(response);

    if (!keep_alive)
    {
        socket->disconnectFromHost();
    }
}
