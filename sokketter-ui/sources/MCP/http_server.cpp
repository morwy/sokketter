#include <http_server.h>

#include <app_logger.h>

#include <QHostAddress>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace {
    auto plain_response(int status, const QByteArray &reason, const QByteArray &text)
        -> http_response
    {
        http_response response;
        response.status = status;
        response.reason = reason;
        response.content_type = "text/plain";
        response.body = text;
        response.close = true;
        return response;
    }
} // namespace

http_server::http_server(request_handler handler, const http_server_limits &limits,
    std::string log_name, QObject *parent)
    : QObject(parent)
    , m_handler(std::move(handler))
    , m_limits(limits)
    , m_log_name(std::move(log_name))
{}

http_server::~http_server()
{
    stop();
}

auto http_server::open_listeners(uint16_t port) -> std::vector<QTcpServer *>
{
    /**
     * @brief with port 0 the IPv4 listener picks a free port, which another program may hold on
     * the IPv6 loopback address; another free port is tried then.
     */
    constexpr int MAX_ATTEMPTS = 5;

    for (int attempt = 0; attempt < MAX_ATTEMPTS; ++attempt)
    {
        /**
         * Loopback only: the servers built on this one grant control without authentication.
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
                "{} listens on IPv4 only, the IPv6 loopback address is unavailable: {}", m_log_name,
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

auto http_server::start(uint16_t port) -> bool
{
    /**
     * @brief the port is in use by this very server, so opening it again could only fail.
     */
    if (port != 0 && is_running() && port == this->port())
    {
        return true;
    }

    /**
     * @brief open the new listeners before touching the current ones: if the port cannot be
     * opened (e.g. it is taken), a running server keeps serving on its old port instead of
     * leaving the client without any way back.
     */
    auto listeners = open_listeners(port);
    if (listeners.empty())
    {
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
    return true;
}

auto http_server::stop() -> void
{
    /**
     * Accepted connections are re-parented to this object (see on_new_connection()), so deleting
     * the listeners does not cut off responses still being flushed below.
     */
    for (auto *listener : m_listeners)
    {
        listener->close();
        delete listener;
    }

    m_listeners.clear();

    /**
     * Collect the sockets first: closing a socket may emit disconnected() synchronously, which
     * erases it from the connection map. A graceful close is used instead of abort() so that a
     * response still in the write buffer is delivered; requests arriving afterwards are ignored as
     * the socket left the connection map.
     *
     * A connection with a request in progress (e.g. the very request that stopped the server)
     * stays until it is answered, then closes (see finish_request()).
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

auto http_server::is_running() const -> bool
{
    return !m_listeners.empty();
}

auto http_server::port() const -> uint16_t
{
    return m_listeners.empty() ? 0 : m_listeners.front()->serverPort();
}

auto http_server::is_dual_stack() const -> bool
{
    return m_listeners.size() > 1;
}

auto http_server::error_string() const -> QString
{
    return m_error;
}

auto http_server::on_new_connection(QTcpServer *listener) -> void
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

        if (m_connections.size() >= m_limits.max_connections)
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER,
                "{} refused a connection, {} connections are already open.", m_log_name,
                m_limits.max_connections);

            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            auto response =
                plain_response(503, "Service Unavailable", "Too many open connections.");
            response.headers["Retry-After"] = "1";
            send_response(socket, response, false);
            continue;
        }

        auto *idle_timer = new QTimer(socket);
        idle_timer->setSingleShot(true);
        idle_timer->setInterval(m_limits.idle_timeout);
        QObject::connect(idle_timer, &QTimer::timeout, socket, [this, socket]() {
            SPDLOG_LOGGER_DEBUG(APP_LOGGER, "{} closes an idle connection.", m_log_name);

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

auto http_server::on_ready_read(QTcpSocket *socket) -> void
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
         * Requests pipelined behind a pending answer, or behind requests not yet served, stay
         * buffered until their turn; a client that keeps sending meanwhile is cut off instead of
         * growing the buffer without bound.
         */
        if (state.buffer.size() > m_limits.max_header_size + m_limits.max_body_size)
        {
            SPDLOG_LOGGER_WARN(APP_LOGGER,
                "{} closes a connection that kept sending while requests were pending.",
                m_log_name);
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

auto http_server::on_bytes_written(QTcpSocket *socket) -> void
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

    if (state.is_paused && socket->bytesToWrite() <= m_limits.max_pending_output)
    {
        state.is_paused = false;
        schedule_processing(socket);
    }
}

auto http_server::schedule_processing(QTcpSocket *socket) -> void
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

auto http_server::process_buffer(QTcpSocket *socket) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end() || connection_it->second.is_waiting ||
        socket->state() != QAbstractSocket::ConnectedState)
    {
        return;
    }

    if (socket->bytesToWrite() > m_limits.max_pending_output)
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
        handle_request(socket, request.value());
    }
    catch (const std::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(
            APP_LOGGER, "{} failed to handle a request: {}", m_log_name, exception.what());
        fail_connection(socket);
        return;
    }
    catch (...)
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER, "{} failed to handle a request.", m_log_name);
        fail_connection(socket);
        return;
    }

    /**
     * The handler may have closed the socket or not answered yet, which resumes serving once
     * it does.
     */
    const auto after_it = m_connections.find(socket);
    if (after_it != m_connections.end() && !after_it->second.is_waiting &&
        !after_it->second.buffer.isEmpty() && socket->state() == QAbstractSocket::ConnectedState)
    {
        schedule_processing(socket);
    }
}

auto http_server::fail_connection(QTcpSocket *socket) -> void
{
    try
    {
        if (socket->state() == QAbstractSocket::ConnectedState)
        {
            send_response(socket,
                plain_response(500, "Internal Server Error", "Internal server error."), false);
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

auto http_server::take_request(QTcpSocket *socket, QByteArray &buffer)
    -> std::optional<http_request>
{
    /**
     * @brief the limit holds whether or not the end of the headers has arrived yet: a request
     * read in one go would otherwise have headers of any size parsed.
     */
    const auto header_end = buffer.indexOf("\r\n\r\n");
    const auto header_size = header_end < 0 ? buffer.size() : header_end;
    if (header_size > m_limits.max_header_size)
    {
        send_response(socket,
            plain_response(
                431, "Request Header Fields Too Large", "Request headers are too large."),
            false);
        return std::nullopt;
    }

    if (header_end < 0)
    {
        return std::nullopt;
    }

    http_request request;
    request.local_port = socket->localPort();

    const auto lines = buffer.left(header_end).split('\n');
    const auto request_line = lines.value(0).trimmed().split(' ');
    if (request_line.size() != 3)
    {
        send_response(socket, plain_response(400, "Bad Request", "Malformed request line."), false);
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

    request.keep_alive = request.version != "HTTP/1.0";
    if (const auto it = request.headers.find("connection"); it != request.headers.end())
    {
        request.keep_alive = it->second.toLower() != "close";
    }

    qsizetype content_length = 0;
    if (const auto it = request.headers.find("content-length"); it != request.headers.end())
    {
        bool is_valid = false;
        content_length = it->second.toLongLong(&is_valid);
        if (!is_valid || content_length < 0)
        {
            send_response(
                socket, plain_response(400, "Bad Request", "Invalid Content-Length."), false);
            return std::nullopt;
        }
    }
    else if (request.headers.count("transfer-encoding") > 0)
    {
        send_response(socket,
            plain_response(411, "Length Required", "Chunked transfer encoding is not supported."),
            false);
        return std::nullopt;
    }

    if (content_length > m_limits.max_body_size)
    {
        send_response(
            socket, plain_response(413, "Content Too Large", "Request body is too large."), false);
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

auto http_server::handle_request(QTcpSocket *socket, const http_request &request) -> void
{
    const auto connection_it = m_connections.find(socket);
    if (connection_it == m_connections.end())
    {
        return;
    }

    /**
     * @brief the connection serves no further request until this one is answered, which keeps
     * the responses in request order.
     */
    connection_it->second.is_waiting = true;
    connection_it->second.idle_timer->stop();

    const QPointer<http_server> self(this);
    const QPointer<QTcpSocket> guard(socket);

    /**
     * A connection the server closes after the answer (see stop()) still waits for it.
     */
    auto is_abandoned = [self, guard]() {
        return self == nullptr || guard == nullptr ||
               guard->state() != QAbstractSocket::ConnectedState;
    };

    auto is_answered = std::make_shared<bool>(false);
    auto respond = [self, guard, is_answered, keep_alive = request.keep_alive](
                       http_response response) {
        if (*is_answered)
        {
            return;
        }

        *is_answered = true;
        if (self != nullptr && guard != nullptr)
        {
            self->finish_request(guard, response, keep_alive && !response.close);
        }
    };

    m_handler(request, std::move(respond), std::move(is_abandoned));
}

auto http_server::finish_request(QTcpSocket *socket, const http_response &response, bool keep_alive)
    -> void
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

    send_response(socket, response, keep_alive && !is_closing);

    /**
     * Requests that arrived meanwhile are served on the next event loop iteration, so that an
     * answer given from within a handler does not recurse into it.
     */
    if (!is_closing)
    {
        schedule_processing(socket);
    }
}

auto http_server::send_response(
    QTcpSocket *socket, const http_response &response, bool keep_alive) const -> void
{
    QByteArray message;
    message.append("HTTP/1.1 ");
    message.append(QByteArray::number(response.status));
    message.append(' ');
    message.append(response.reason);
    message.append("\r\n");

    if (!response.content_type.isEmpty())
    {
        message.append("Content-Type: ");
        message.append(response.content_type);
        message.append("\r\n");
    }

    message.append("Content-Length: ");
    message.append(QByteArray::number(response.body.size()));
    message.append("\r\n");

    if (keep_alive)
    {
        message.append("Connection: keep-alive\r\nKeep-Alive: timeout=");
        const auto seconds = std::max<qlonglong>(
            1, std::chrono::ceil<std::chrono::seconds>(m_limits.idle_timeout).count());
        message.append(QByteArray::number(seconds));
        message.append("\r\n");
    }
    else
    {
        message.append("Connection: close\r\n");
    }

    for (const auto &[name, value] : response.headers)
    {
        message.append(name);
        message.append(": ");
        message.append(value);
        message.append("\r\n");
    }

    message.append("\r\n");
    message.append(response.body);

    socket->write(message);

    if (!keep_alive)
    {
        socket->disconnectFromHost();
    }
}
