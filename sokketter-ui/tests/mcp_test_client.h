#ifndef MCP_TEST_CLIENT_H
#define MCP_TEST_CLIENT_H

#pragma once

#include <json/json.hpp>

#include <gtest/gtest.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpSocket>

#include <chrono>
#include <future>
#include <map>
#include <optional>
#include <string>

/**
 * @brief HTTP and JSON-RPC client side of the MCP tests, shared by the server and the UI tool
 * tests.
 */
namespace mcp_test {
    using json = nlohmann::json;
    inline constexpr int IO_TIMEOUT_MSEC = 5000;
    inline constexpr auto CLIENT_DEADLINE = std::chrono::seconds(30);

    /**
     * @brief header value for make_request() that leaves the header out.
     */
    inline constexpr auto NO_HEADER = "<no header>";

    /**
     * @brief runs a blocking client on a worker thread while the calling (main) thread keeps the
     * Qt event loop of the server turning, as the GUI thread does in the application.
     */
    template<typename F>
    auto run_client(F client) -> decltype(client())
    {
        auto future = std::async(std::launch::async, std::move(client));
        const auto deadline = std::chrono::steady_clock::now() + CLIENT_DEADLINE;
        while (future.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready)
        {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            if (std::chrono::steady_clock::now() > deadline)
            {
                ADD_FAILURE() << "The client did not finish in time.";
                break;
            }
        }

        return future.get();
    }

    struct http_response
    {
        int status = 0;
        std::map<std::string, std::string> headers;
        std::string body;

        [[nodiscard]] auto header(const std::string &name) const -> std::string
        {
            const auto it = headers.find(name);
            return it != headers.end() ? it->second : std::string();
        }

        [[nodiscard]] auto as_json() const -> json
        {
            return json::parse(body);
        }
    };

    inline auto make_request(const std::string &body,
        const std::map<std::string, std::string> &headers = {}, const std::string &method = "POST",
        const std::string &path = "/mcp") -> QByteArray
    {
        std::string request = method + " " + path + " HTTP/1.1\r\n";
        if (headers.count("Host") == 0)
        {
            request += "Host: 127.0.0.1\r\n";
        }
        if (headers.count("Content-Type") == 0)
        {
            request += "Content-Type: application/json\r\n";
        }
        request += "Accept: application/json, text/event-stream\r\n";

        for (const auto &[name, value] : headers)
        {
            if (value != NO_HEADER)
            {
                request += name + ": " + value + "\r\n";
            }
        }

        if (method == "POST" && headers.count("Content-Length") == 0)
        {
            request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        }

        request += "\r\n" + body;
        return QByteArray::fromStdString(request);
    }

    inline auto make_rpc(int id, const std::string &method, const json &params = json::object())
        -> json
    {
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
    }

    inline auto make_call(int id, const std::string &tool, const json &arguments = json::object())
        -> json
    {
        return make_rpc(id, "tools/call", {{"name", tool}, {"arguments", arguments}});
    }

    /**
     * @brief blocking HTTP/1.1 client; lives on the worker thread of run_client().
     */
    class test_client
    {
    public:
        explicit test_client(uint16_t port, const QHostAddress &host = QHostAddress::LocalHost)
        {
            m_socket.connectToHost(host, port);
            m_socket.waitForConnected(IO_TIMEOUT_MSEC);
        }

        [[nodiscard]] auto is_connected() const -> bool
        {
            return m_socket.state() == QAbstractSocket::ConnectedState;
        }

        auto send(const QByteArray &raw) -> void
        {
            m_socket.write(raw);
            m_socket.waitForBytesWritten(IO_TIMEOUT_MSEC);
        }

        auto read(int timeout_msec = IO_TIMEOUT_MSEC) -> std::optional<http_response>
        {
            QElapsedTimer elapsed;
            elapsed.start();
            while (true)
            {
                if (auto response = take_response(); response.has_value())
                {
                    return response;
                }

                const auto remaining = timeout_msec - static_cast<int>(elapsed.elapsed());
                if (remaining <= 0 || !m_socket.waitForReadyRead(remaining))
                {
                    m_buffer.append(m_socket.readAll());
                    return take_response();
                }

                m_buffer.append(m_socket.readAll());
            }
        }

        auto request(const QByteArray &raw) -> std::optional<http_response>
        {
            send(raw);
            return read();
        }

        auto call(const json &message) -> json
        {
            const auto response = request(make_request(message.dump()));
            return response.has_value() && !response->body.empty() ? response->as_json() : json();
        }

        /**
         * @return true once the server closed the connection.
         */
        auto wait_closed(int timeout_msec = IO_TIMEOUT_MSEC) -> bool
        {
            if (m_socket.state() == QAbstractSocket::UnconnectedState)
            {
                return true;
            }

            QElapsedTimer elapsed;
            elapsed.start();
            while (elapsed.elapsed() < timeout_msec)
            {
                m_socket.waitForReadyRead(50);
                m_socket.readAll();
                if (m_socket.state() == QAbstractSocket::UnconnectedState)
                {
                    return true;
                }
            }

            return false;
        }

    private:
        QTcpSocket m_socket;
        QByteArray m_buffer;

        auto take_response() -> std::optional<http_response>
        {
            const auto header_end = m_buffer.indexOf("\r\n\r\n");
            if (header_end < 0)
            {
                return std::nullopt;
            }

            http_response response;
            const auto lines = m_buffer.left(header_end).split('\n');
            response.status = lines.value(0).split(' ').value(1).toInt();
            for (int index = 1; index < lines.size(); ++index)
            {
                const auto line = lines[index].trimmed();
                const auto colon = line.indexOf(':');
                if (colon > 0)
                {
                    response.headers[line.left(colon).trimmed().toLower().toStdString()] =
                        line.mid(colon + 1).trimmed().toStdString();
                }
            }

            const auto length = std::stoi(response.headers.count("content-length") != 0
                                              ? response.headers["content-length"]
                                              : std::string("0"));
            if (m_buffer.size() < header_end + 4 + length)
            {
                return std::nullopt;
            }

            response.body = m_buffer.mid(header_end + 4, length).toStdString();
            m_buffer.remove(0, header_end + 4 + length);
            return response;
        }
    };

    inline auto text_of(const json &response) -> std::string
    {
        return response["result"]["content"][0]["text"].get<std::string>();
    }

    inline auto text_content(const std::string &text) -> json
    {
        return json::array({{{"type", "text"}, {"text", text}}});
    }
} // namespace mcp_test

#endif // MCP_TEST_CLIENT_H
