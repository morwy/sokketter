#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class QTcpServer;
class QTcpSocket;
class QTimer;

/**
 * @brief a complete HTTP/1.1 request.
 */
struct http_request
{
    QByteArray method;
    QByteArray path;
    QByteArray version;

    /**
     * @brief header names in lower case.
     */
    std::map<QByteArray, QByteArray> headers;
    QByteArray body;

    /**
     * @brief the port the request arrived on.
     */
    uint16_t local_port = 0;

    /**
     * @brief whether the client wants to keep the connection open (HTTP/1.1 unless it sent
     * "Connection: close").
     */
    bool keep_alive = true;
};

/**
 * @brief an HTTP response; Content-Length, Connection and Keep-Alive are added by the server.
 */
struct http_response
{
    int status = 200;
    QByteArray reason = "OK";

    /**
     * @brief omitted when empty.
     */
    QByteArray content_type;
    QByteArray body;
    std::map<QByteArray, QByteArray> headers;

    /**
     * @brief closes the connection after this response even if the client would keep it open.
     */
    bool close = false;
};

/**
 * @brief resource limits of the HTTP server.
 */
struct http_server_limits
{
    /**
     * @brief upper bound of the request line plus headers; anything larger is rejected.
     */
    qsizetype max_header_size = 64 * 1024;

    /**
     * @brief upper bound of a request body.
     */
    qsizetype max_body_size = 1024 * 1024;

    /**
     * @brief upper bound of simultaneously open connections; further ones get 503.
     */
    size_t max_connections = 8;

    /**
     * @brief a connection without traffic for this long is closed. Announced to clients via the
     * Keep-Alive header (in whole seconds, at least one).
     */
    std::chrono::milliseconds idle_timeout = std::chrono::seconds(30);

    /**
     * @brief upper bound of response data a connection may have waiting to be sent; beyond it no
     * further request of the connection is served until the client has read some.
     */
    qint64 max_pending_output = 8 * 1024 * 1024;
};

/**
 * @brief minimal HTTP/1.1 server on the loopback interface, for a protocol served on the GUI
 * thread: requests of a connection are handled one at a time and one per event loop iteration,
 * and a request may be answered later, the connection waiting for the answer meanwhile.
 *
 * Supports keep-alive and pipelining; no chunked transfer encoding, no TLS.
 */
class http_server : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief delivers the response to a request; to be called exactly once, right away or
     * later, on the server's thread.
     */
    using responder = std::function<void(http_response response)>;

    /**
     * @brief whether the client no longer waits for the response (the connection or the server
     * is gone).
     */
    using abandoned_check = std::function<bool()>;

    /**
     * @brief handles one request. Exceptions are answered with 500 and close the connection.
     */
    using request_handler =
        std::function<void(const http_request &request, responder respond, abandoned_check)>;

    /**
     * @param log_name names the server in log messages.
     */
    http_server(request_handler handler, const http_server_limits &limits, std::string log_name,
        QObject *parent = nullptr);
    ~http_server() override;

    http_server(const http_server &) = delete;
    auto operator=(const http_server &) -> http_server & = delete;

    /**
     * @brief starts listening on 127.0.0.1:port and [::1]:port (if IPv6 is available), port 0
     * picking a free one. A running server is moved to the new port only if it can be opened; one
     * already listening on the requested port is left as it is.
     * @return true in case of success, false otherwise (see error_string()).
     */
    auto start(uint16_t port) -> bool;

    /**
     * @brief stops listening and closes the connections; a connection whose request is still
     * being answered delivers that answer, then closes.
     */
    auto stop() -> void;

    [[nodiscard]] auto is_running() const -> bool;

    /**
     * @return the listening port, 0 while stopped.
     */
    [[nodiscard]] auto port() const -> uint16_t;

    /**
     * @return whether both loopback addresses are served (false: IPv4 only).
     */
    [[nodiscard]] auto is_dual_stack() const -> bool;

    [[nodiscard]] auto error_string() const -> QString;

private:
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
         * @brief closes the connection after a period without traffic; owned by the socket.
         */
        QTimer *idle_timer = nullptr;

        /**
         * @brief a request of this connection has not been answered yet.
         */
        bool is_waiting = false;

        /**
         * @brief the server was stopped while a request was in progress: the connection only
         * delivers that request's answer, then closes.
         */
        bool is_closing = false;

        /**
         * @brief serving the next buffered request is scheduled for the next event loop
         * iteration (see schedule_processing()).
         */
        bool is_scheduled = false;

        /**
         * @brief serving is paused until the client has read enough of the responses sent so
         * far (see http_server_limits::max_pending_output).
         */
        bool is_paused = false;
    };

    request_handler m_handler;
    http_server_limits m_limits;
    std::string m_log_name;

    /**
     * @brief listeners on the IPv4 and, where available, the IPv6 loopback address, both on the
     * same port: clients resolve "localhost" to either. Empty while stopped.
     */
    std::vector<QTcpServer *> m_listeners;
    std::map<QTcpSocket *, connection> m_connections;
    QString m_error;

    /**
     * @brief opens the listeners for a port (0 picks a free one).
     * @return the listeners, empty in case of failure (see m_error).
     */
    auto open_listeners(uint16_t port) -> std::vector<QTcpServer *>;

    auto on_new_connection(QTcpServer *listener) -> void;
    auto on_ready_read(QTcpSocket *socket) -> void;
    auto on_bytes_written(QTcpSocket *socket) -> void;

    /**
     * @brief serves the next complete request buffered for the connection, unless it waits for
     * an answer, and schedules the one after it.
     */
    auto process_buffer(QTcpSocket *socket) -> void;

    /**
     * @brief serves the connection's buffered requests on the next event loop iteration. One
     * request per iteration: the server shares the GUI thread, and a client pipelining many
     * requests must not freeze the window or hold back other connections until all are served.
     */
    auto schedule_processing(QTcpSocket *socket) -> void;

    /**
     * @brief answers a request whose handling failed unexpectedly with 500 and closes the
     * connection, whose state is no longer trustworthy.
     */
    auto fail_connection(QTcpSocket *socket) -> void;

    /**
     * @brief extracts one complete request from the buffer.
     * @return the request once fully received, std::nullopt if more data is needed. An HTTP error
     * response is sent and the socket closed for malformed or oversized requests.
     */
    auto take_request(QTcpSocket *socket, QByteArray &buffer) -> std::optional<http_request>;

    /**
     * @brief hands a request to the handler; the connection waits until it is answered.
     */
    auto handle_request(QTcpSocket *socket, const http_request &request) -> void;

    /**
     * @brief sends the answer to the connection's pending request and resumes serving it.
     */
    auto finish_request(QTcpSocket *socket, const http_response &response, bool keep_alive) -> void;

    auto send_response(QTcpSocket *socket, const http_response &response, bool keep_alive) const
        -> void;
};

#endif // HTTP_SERVER_H
