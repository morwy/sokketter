#include <mcp_server.h>

#include <app_logger.h>
#include <libsokketter.h>

#include <QUrl>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <tuple>

namespace {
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
     * @brief whether arrays and objects in the JSON text nest deeper than max_depth. Checked
     * before parsing, as the parsed document could not even be copied safely. Brackets inside
     * strings are skipped; malformed text is left for the parser to reject.
     */
    auto is_nested_too_deep(const QByteArray &text, int max_depth) -> bool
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
                if (++depth > max_depth)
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
    /**
     * @param keep_open false closes the connection after the response.
     */
    auto make_http_response(int status, const QByteArray &reason, const QByteArray &content_type,
        const QByteArray &body, bool keep_open, std::map<QByteArray, QByteArray> headers = {})
        -> http_response
    {
        http_response response;
        response.status = status;
        response.reason = reason;
        response.content_type = content_type;
        response.body = body;
        response.headers = std::move(headers);
        response.close = !keep_open;
        return response;
    }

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

mcp_server::mcp_server(QObject *parent, const mcp_server_limits &limits)
    : QObject(parent)
    , m_limits(limits)
    , m_http(new http_server(
          [this](const http_request &request, http_server::responder respond,
              http_server::abandoned_check is_abandoned) {
              handle_request(request, std::move(respond), std::move(is_abandoned));
          },
          http_server_limits{limits.max_header_size, limits.max_body_size, limits.max_connections,
              limits.idle_timeout, limits.max_pending_output},
          "MCP server", this))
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

auto mcp_server::start(uint16_t port) -> bool
{
    if (!m_http->start(port))
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "Failed starting the MCP server on port {}: {}", port,
            m_http->error_string().toStdString());
        return false;
    }

    SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP server is listening on {} ({}).", endpoint().toStdString(),
        m_http->is_dual_stack() ? "IPv4 and IPv6" : "IPv4 only");
    return true;
}

auto mcp_server::stop() -> void
{
    if (m_http->is_running())
    {
        SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP server was stopped.");
    }

    /**
     * A connection with a request in progress (e.g. the very click that switched the server off)
     * stays until it is answered, then closes.
     */
    m_http->stop();
}

auto mcp_server::is_running() const -> bool
{
    return m_http->is_running();
}

auto mcp_server::port() const -> uint16_t
{
    return m_http->port();
}

auto mcp_server::endpoint() const -> QString
{
    return QStringLiteral("http://127.0.0.1:%1%2").arg(port()).arg(MCP_PATH);
}

auto mcp_server::error_string() const -> QString
{
    return m_http->error_string();
}

auto mcp_server::handle_request(const http_request &request, http_server::responder respond,
    http_server::abandoned_check is_abandoned) -> void
{
    /**
     * @brief DNS rebinding protection required by the MCP transport specification: a browser
     * page from a foreign origin must not be able to drive the application.
     */
    if (const auto it = request.headers.find("origin"); it != request.headers.end())
    {
        if (!is_allowed_origin(it->second, request.local_port))
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER, "MCP server rejected a request from origin '{}'.",
                it->second.toStdString());
            respond(make_http_response(
                403, "Forbidden", "text/plain", "Origin is not allowed.", false));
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
            respond(
                make_http_response(403, "Forbidden", "text/plain", "Host is not allowed.", false));
            return;
        }
    }

    const auto path = request.path.split('?').value(0);
    if (path != MCP_PATH)
    {
        respond(make_http_response(404, "Not Found", "text/plain", "Not found.", true));
        return;
    }

    if (request.method != "POST")
    {
        /**
         * GET would open a server-to-client SSE stream and DELETE would end a session; the
         * server offers neither, which the transport specification allows via 405.
         */
        respond(make_http_response(405, "Method Not Allowed", "text/plain",
            "Only POST is supported.", true, {{"Allow", "POST"}}));
        return;
    }

    const auto content_type = request.headers.find("content-type");
    if (content_type == request.headers.end() || !is_json_content_type(content_type->second))
    {
        SPDLOG_LOGGER_WARN(APP_LOGGER, "MCP server rejected a request with Content-Type '{}'.",
            content_type != request.headers.end() ? content_type->second.toStdString() : "");
        respond(make_http_response(415, "Unsupported Media Type", "text/plain",
            "Content-Type must be application/json.", true));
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
            respond(make_http_response(
                400, "Bad Request", "application/json", to_body(response), true));
            return;
        }
    }

    if (is_nested_too_deep(request.body, m_limits.max_json_depth))
    {
        const auto response = make_error(nullptr, jsonrpc_code::INVALID_REQUEST,
            "JSON nesting exceeds " + std::to_string(m_limits.max_json_depth) + " levels.");
        respond(
            make_http_response(400, "Bad Request", "application/json", to_body(response), true));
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
        respond(
            make_http_response(400, "Bad Request", "application/json", to_body(response), true));
        return;
    }

    if (message.is_array() && message.empty())
    {
        /**
         * JSON-RPC answers an empty batch with a single error rather than an empty array.
         */
        respond(make_http_response(200, "OK", "application/json",
            to_body(make_error(nullptr, jsonrpc_code::INVALID_REQUEST, "Batch must not be empty.")),
            true));
        return;
    }

    if (message.is_array() && message.size() > m_limits.max_batch_size)
    {
        const auto response = make_error(nullptr, jsonrpc_code::INVALID_REQUEST,
            "Batch must not hold more than " + std::to_string(m_limits.max_batch_size) +
                " requests.");
        respond(
            make_http_response(400, "Bad Request", "application/json", to_body(response), true));
        return;
    }

    /**
     * @brief the connection serves no further request until every message of this one is
     * answered (see http_server), which keeps the responses in request order. Most messages are
     * answered right away; tool calls may answer later.
     */
    /**
     * Batches were removed from the 2025-06-18 revision but older clients may still send them;
     * their messages are answered together once the last one is.
     */
    const bool is_batch = message.is_array();
    const size_t count = is_batch ? message.size() : 1;
    auto pending = std::make_shared<exchange>(exchange{
        is_batch, count, std::vector<std::optional<nlohmann::json>>(count), std::move(respond)});

    for (size_t index = 0; index < count; ++index)
    {
        dispatch_message(
            is_batch ? message.at(index) : message,
            [pending, index](std::optional<nlohmann::json> response) {
                pending->responses[index] = std::move(response);
                if (--pending->remaining == 0)
                {
                    finish_exchange(*pending);
                }
            },
            is_abandoned);
    }
}

auto mcp_server::finish_exchange(const exchange &done) -> void
{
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

    if (!response.has_value())
    {
        /**
         * Notifications and responses get an empty 202 Accepted as per the transport
         * specification.
         */
        done.respond(make_http_response(202, "Accepted", "", {}, true));
    }
    else
    {
        done.respond(
            make_http_response(200, "OK", "application/json", to_body(response.value()), true));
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
