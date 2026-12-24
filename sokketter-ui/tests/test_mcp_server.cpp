#include <mcp_server.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using json = nlohmann::json;

namespace {
    constexpr int IO_TIMEOUT_MSEC = 5000;
    constexpr auto CLIENT_DEADLINE = std::chrono::seconds(30);

    /**
     * @brief header value for make_request() that leaves the header out.
     */
    constexpr auto NO_HEADER = "<no header>";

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

    auto make_request(const std::string &body,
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

    auto make_rpc(int id, const std::string &method, const json &params = json::object()) -> json
    {
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
    }

    auto make_call(int id, const std::string &tool, const json &arguments = json::object()) -> json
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

    auto text_of(const json &response) -> std::string
    {
        return response["result"]["content"][0]["text"].get<std::string>();
    }

    auto is_ipv6_available() -> bool
    {
        QTcpServer probe;
        return probe.listen(QHostAddress::LocalHostIPv6, 0);
    }

    auto text_content(const std::string &text) -> json
    {
        return json::array({{{"type", "text"}, {"text", text}}});
    }
} // namespace

class mcp_server_test : public ::testing::Test
{
protected:
    mcp_server m_server;
    uint16_t m_port = 0;

    auto SetUp() -> void override
    {
        m_server.register_tool({"echo", "Returns its text argument.",
            {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}}}},
            [](const json &arguments) {
                return text_content(arguments.value("text", std::string()));
            }});

        m_server.register_tool({"fail", "Always fails.", {{"type", "object"}},
            [](const json &) -> json { throw mcp_tool_error("The tool failed."); }});

        /**
         * @brief answers after delay_ms, or fails then if fail is set.
         */
        m_server.register_tool({"later", "Answers later.", {{"type", "object"}}, nullptr,
            [this](const json &arguments, const mcp_completion &complete) {
                const auto delay = arguments.value("delay_ms", 100);
                const bool fail = arguments.value("fail", false);
                QTimer::singleShot(delay, &m_server, [complete, fail]() {
                    complete([fail]() -> json {
                        if (fail)
                        {
                            throw mcp_tool_error("The later tool failed.");
                        }

                        return text_content("done");
                    });
                });
            }});

        m_server.register_tool({"throws_early", "Throws before completing.", {{"type", "object"}},
            nullptr, [](const json &arguments, const mcp_completion &) {
                static_cast<void>(arguments.at("missing"));
            }});

        ASSERT_TRUE(m_server.start(0)) << m_server.error_string().toStdString();
        m_port = m_server.port();
    }
};

TEST_F(mcp_server_test, initialize_negotiates_the_protocol_version)
{
    const auto [known, unknown] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.call(make_rpc(1, "initialize", {{"protocolVersion", "2025-06-18"}}));
        auto second = client.call(make_rpc(2, "initialize", {{"protocolVersion", "1999-01-01"}}));
        return std::make_pair(first, second);
    });

    EXPECT_EQ(known["result"]["protocolVersion"], "2025-06-18");
    EXPECT_EQ(unknown["result"]["protocolVersion"], "2025-11-25");
    EXPECT_EQ(known["result"]["serverInfo"]["name"], "sokketter");
    EXPECT_TRUE(known["result"]["capabilities"].contains("tools"));
    EXPECT_FALSE(known["result"]["instructions"].get<std::string>().empty());
}

TEST_F(mcp_server_test, tools_list_reports_every_registered_tool)
{
    const auto response =
        run_client([port = m_port]() { return test_client(port).call(make_rpc(1, "tools/list")); });

    std::vector<std::string> names;
    for (const auto &tool : response["result"]["tools"])
    {
        names.push_back(tool["name"]);
        EXPECT_TRUE(tool.contains("inputSchema"));
    }

    EXPECT_EQ(names, (std::vector<std::string>{"echo", "fail", "later", "throws_early"}));
}

TEST_F(mcp_server_test, tool_call_returns_the_tool_content)
{
    const auto response = run_client([port = m_port]() {
        return test_client(port).call(make_call(1, "echo", {{"text", "hello"}}));
    });

    EXPECT_EQ(response["id"], 1);
    EXPECT_EQ(response["result"]["isError"], false);
    EXPECT_EQ(text_of(response), "hello");
}

TEST_F(mcp_server_test, failing_tools_are_reported_as_tool_errors)
{
    const auto [failed, mistyped] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.call(make_call(1, "fail"));
        auto second = client.call(make_call(2, "echo", {{"text", 42}}));
        return std::make_pair(first, second);
    });

    EXPECT_EQ(failed["result"]["isError"], true);
    EXPECT_EQ(text_of(failed), "The tool failed.");
    EXPECT_EQ(mistyped["result"]["isError"], true);
    EXPECT_EQ(text_of(mistyped).rfind("Invalid arguments: ", 0), 0U);
}

TEST_F(mcp_server_test, invalid_tool_calls_are_json_rpc_errors)
{
    const auto responses = run_client([port = m_port]() {
        test_client client(port);
        return std::vector<json>{client.call(make_call(1, "missing")),
            client.call(make_rpc(2, "tools/call", {{"arguments", json::object()}})),
            client.call(make_rpc(3, "tools/call", {{"name", "echo"}, {"arguments", 5}}))};
    });

    for (const auto &response : responses)
    {
        EXPECT_EQ(response["error"]["code"], -32602) << response.dump();
    }
}

TEST_F(mcp_server_test, protocol_errors_use_json_rpc_codes)
{
    const auto [unknown_method, invalid, parse_error] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.call(make_rpc(1, "resources/list"));
        auto second = client.call(json{{"id", 2}, {"method", "ping"}});
        auto third = client.request(make_request("{not json"));
        return std::make_tuple(first, second, third);
    });

    EXPECT_EQ(unknown_method["error"]["code"], -32601);
    EXPECT_EQ(invalid["error"]["code"], -32600);
    ASSERT_TRUE(parse_error.has_value());
    EXPECT_EQ(parse_error->status, 400);
    EXPECT_EQ(parse_error->as_json()["error"]["code"], -32700);
}

TEST_F(mcp_server_test, notifications_are_accepted_without_a_body)
{
    const auto response = run_client([port = m_port]() {
        return test_client(port).request(
            make_request(json{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}.dump()));
    });

    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->status, 202);
    EXPECT_TRUE(response->body.empty());
}

TEST_F(mcp_server_test, batches_answer_each_request)
{
    const auto response = run_client([port = m_port]() {
        const json batch = json::array(
            {make_rpc(1, "ping"), json{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}},
                make_call(2, "echo", {{"text", "batched"}})});
        return test_client(port).call(batch);
    });

    ASSERT_TRUE(response.is_array());
    ASSERT_EQ(response.size(), 2U);
    EXPECT_EQ(response[0]["id"], 1);
    EXPECT_EQ(text_of(response[1]), "batched");
}

TEST_F(mcp_server_test, foreign_origins_are_rejected)
{
    const auto statuses = run_client([port = m_port]() {
        const auto own_port = std::to_string(port);
        std::vector<int> result;
        for (const auto &origin : std::vector<std::string>{"https://evil.example", "null",
                 "http://localhost.evil.example", "http://localhost:3000", "http://127.0.0.1",
                 "http://[::1]:8080", "https://127.0.0.1:" + own_port,
                 "http://127.0.0.1:" + own_port, "http://localhost:" + own_port,
                 "http://[::1]:" + own_port})
        {
            test_client client(port);
            const auto response =
                client.request(make_request(make_rpc(1, "ping").dump(), {{"Origin", origin}}));
            result.push_back(response.has_value() ? response->status : 0);
        }

        return result;
    });

    /**
     * Only the server's own origin is allowed, not other local ports.
     */
    EXPECT_EQ(statuses, (std::vector<int>{403, 403, 403, 403, 403, 403, 403, 200, 200, 200}));
}

TEST_F(mcp_server_test, only_post_to_the_mcp_path_is_served)
{
    const auto [wrong_path, wrong_method] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.request(make_request(make_rpc(1, "ping").dump(), {}, "POST", "/other"));
        auto second = client.request(make_request("", {}, "GET", "/mcp"));
        return std::make_pair(first, second);
    });

    ASSERT_TRUE(wrong_path.has_value());
    EXPECT_EQ(wrong_path->status, 404);
    ASSERT_TRUE(wrong_method.has_value());
    EXPECT_EQ(wrong_method->status, 405);
    EXPECT_EQ(wrong_method->header("allow"), "POST");
}

TEST_F(mcp_server_test, oversized_and_chunked_requests_are_refused)
{
    const auto [oversized, chunked, malformed] = run_client([port = m_port]() {
        test_client first(port);
        auto too_large = first.request(make_request("", {{"Content-Length", "1048577"}}));

        test_client second(port);
        auto chunked_body = second.request(QByteArray("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                                                      "Transfer-Encoding: chunked\r\n\r\n"));

        test_client third(port);
        auto bad_length = third.request(make_request("{}", {{"Content-Length", "-1"}}));
        return std::make_tuple(too_large, chunked_body, bad_length);
    });

    ASSERT_TRUE(oversized.has_value());
    EXPECT_EQ(oversized->status, 413);
    ASSERT_TRUE(chunked.has_value());
    EXPECT_EQ(chunked->status, 411);
    ASSERT_TRUE(malformed.has_value());
    EXPECT_EQ(malformed->status, 400);
}

TEST_F(mcp_server_test, connections_are_kept_alive_unless_closed_by_the_client)
{
    const auto [kept, closed, is_closed] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.request(make_request(make_rpc(1, "ping").dump()));
        auto second =
            client.request(make_request(make_rpc(2, "ping").dump(), {{"Connection", "close"}}));
        return std::make_tuple(first, second, client.wait_closed());
    });

    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->header("connection"), "keep-alive");
    EXPECT_EQ(kept->header("keep-alive"), "timeout=30");
    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->header("connection"), "close");
    EXPECT_TRUE(is_closed);
}

TEST_F(mcp_server_test, pipelined_requests_are_answered_in_order)
{
    const auto ids = run_client([port = m_port]() {
        test_client client(port);
        QByteArray requests;
        for (int id = 1; id <= 5; ++id)
        {
            requests += make_request(make_call(id, "echo", {{"text", std::to_string(id)}}).dump());
        }

        client.send(requests);

        std::vector<int> result;
        for (int index = 0; index < 5; ++index)
        {
            if (const auto response = client.read(); response.has_value())
            {
                result.push_back(response->as_json()["id"]);
            }
        }

        return result;
    });

    EXPECT_EQ(ids, (std::vector<int>{1, 2, 3, 4, 5}));
}

TEST_F(mcp_server_test, asynchronous_tools_answer_on_completion)
{
    const auto [response, elapsed_msec] = run_client([port = m_port]() {
        test_client client(port);
        QElapsedTimer elapsed;
        elapsed.start();
        auto result = client.call(make_call(1, "later", {{"delay_ms", 300}}));
        return std::make_pair(result, elapsed.elapsed());
    });

    EXPECT_EQ(response["id"], 1);
    EXPECT_EQ(response["result"]["isError"], false);
    EXPECT_EQ(text_of(response), "done");
    EXPECT_GE(elapsed_msec, 250);
}

TEST_F(mcp_server_test, requests_behind_an_asynchronous_call_wait_for_it)
{
    const auto ids = run_client([port = m_port]() {
        test_client client(port);
        client.send(make_request(make_call(1, "later", {{"delay_ms", 300}}).dump()) +
                    make_request(make_rpc(2, "ping").dump()) +
                    make_request(make_call(3, "echo", {{"text", "after"}}).dump()));

        std::vector<int> result;
        for (int index = 0; index < 3; ++index)
        {
            if (const auto response = client.read(); response.has_value())
            {
                result.push_back(response->as_json()["id"]);
            }
        }

        return result;
    });

    EXPECT_EQ(ids, (std::vector<int>{1, 2, 3}));
}

TEST_F(mcp_server_test, asynchronous_tool_failures_are_tool_errors)
{
    const auto [late_failure, early_failure, still_served] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.call(make_call(1, "later", {{"delay_ms", 10}, {"fail", true}}));
        auto second = client.call(make_call(2, "throws_early"));
        auto third = client.call(make_rpc(3, "ping"));
        return std::make_tuple(first, second, third);
    });

    EXPECT_EQ(late_failure["result"]["isError"], true);
    EXPECT_EQ(text_of(late_failure), "The later tool failed.");
    EXPECT_EQ(early_failure["result"]["isError"], true);
    EXPECT_EQ(text_of(early_failure).rfind("Invalid arguments: ", 0), 0U);
    EXPECT_EQ(still_served["id"], 3);
}

TEST_F(mcp_server_test, batches_answer_once_their_asynchronous_calls_completed)
{
    const auto response = run_client([port = m_port]() {
        return test_client(port).call(json::array({make_call(1, "later", {{"delay_ms", 100}}),
            make_rpc(2, "ping"), make_call(3, "later", {{"delay_ms", 10}, {"fail", true}}),
            json{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}}));
    });

    /**
     * In request order, the notification without an answer.
     */
    ASSERT_TRUE(response.is_array()) << response.dump();
    ASSERT_EQ(response.size(), 3U);
    EXPECT_EQ(response[0]["id"], 1);
    EXPECT_EQ(text_of(response[0]), "done");
    EXPECT_EQ(response[1]["id"], 2);
    EXPECT_EQ(response[2]["id"], 3);
    EXPECT_TRUE(response[2]["result"]["isError"].get<bool>());
}

TEST_F(mcp_server_test, connections_beyond_the_limit_are_refused)
{
    const auto [served, refused] = run_client([port = m_port]() {
        std::vector<std::unique_ptr<test_client>> clients;
        int served_count = 0;
        for (int index = 0; index < 8; ++index)
        {
            clients.push_back(std::make_unique<test_client>(port));
            if (clients.back()->call(make_rpc(index, "ping"))["id"] == index)
            {
                ++served_count;
            }
        }

        test_client extra(port);
        auto response = extra.read();
        return std::make_pair(served_count, response);
    });

    EXPECT_EQ(served, 8);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->status, 503);
    EXPECT_EQ(refused->header("retry-after"), "1");
}

TEST_F(mcp_server_test, failed_restart_keeps_the_running_server)
{
    QTcpServer blocker;
    ASSERT_TRUE(blocker.listen(QHostAddress::LocalHost, 0));

    EXPECT_FALSE(m_server.start(blocker.serverPort()));
    EXPECT_FALSE(m_server.error_string().isEmpty());
    EXPECT_TRUE(m_server.is_running());
    EXPECT_EQ(m_server.port(), m_port);

    const auto response =
        run_client([port = m_port]() { return test_client(port).call(make_rpc(1, "ping")); });
    EXPECT_EQ(response["id"], 1);
}

TEST_F(mcp_server_test, restart_moves_the_server_to_the_new_port)
{
    const auto old_port = m_port;
    ASSERT_TRUE(m_server.start(0));
    const auto new_port = m_server.port();
    ASSERT_NE(new_port, old_port);

    const auto response =
        run_client([new_port]() { return test_client(new_port).call(make_rpc(1, "ping")); });
    EXPECT_EQ(response["id"], 1);

    /**
     * The old port was released: it can be bound again. (Probing it with a connection is slow on
     * Windows, which retries refused connections for seconds.)
     */
    QTcpServer probe;
    EXPECT_TRUE(probe.listen(QHostAddress::LocalHost, old_port));
}

TEST_F(mcp_server_test, stop_closes_open_connections)
{
    /**
     * Stopped from the event loop while the client waits on its open connection.
     */
    QTimer::singleShot(300, &m_server, [this]() { m_server.stop(); });

    const auto [served, closed] = run_client([port = m_port]() {
        test_client client(port);
        const bool is_served = client.call(make_rpc(1, "ping"))["id"] == 1;
        return std::make_pair(is_served, client.wait_closed());
    });

    EXPECT_TRUE(served);
    EXPECT_TRUE(closed);
    EXPECT_FALSE(m_server.is_running());
}

TEST_F(mcp_server_test, ipv6_loopback_is_served_on_the_same_port)
{
    if (!is_ipv6_available())
    {
        GTEST_SKIP() << "IPv6 loopback is not available.";
    }

    const auto response = run_client([port = m_port]() {
        return test_client(port, QHostAddress::LocalHostIPv6).call(make_rpc(1, "ping"));
    });

    EXPECT_EQ(response["id"], 1);
}

TEST_F(mcp_server_test, port_taken_on_ipv6_only_fails_the_start)
{
    if (!is_ipv6_available())
    {
        GTEST_SKIP() << "IPv6 loopback is not available.";
    }

    /**
     * Another program holds the port on ::1 only: listening on 127.0.0.1 alone would let
     * clients that resolve "localhost" to ::1 reach that program instead.
     */
    QTcpServer blocker;
    ASSERT_TRUE(blocker.listen(QHostAddress::LocalHostIPv6, 0));

    EXPECT_FALSE(m_server.start(blocker.serverPort()));
    EXPECT_TRUE(m_server.error_string().contains("IPv6"));
    EXPECT_TRUE(m_server.is_running());
    EXPECT_EQ(m_server.port(), m_port);
}

TEST_F(mcp_server_test, stopped_server_reports_no_port)
{
    m_server.stop();

    EXPECT_FALSE(m_server.is_running());
    EXPECT_EQ(m_server.port(), 0);
}

TEST_F(mcp_server_test, only_loopback_hosts_are_served)
{
    const auto statuses = run_client([port = m_port]() {
        std::vector<int> result;
        for (const auto *host : {"localhost", "localhost:48765", "127.0.0.1:1", "[::1]:48765",
                 "LOCALHOST", "evil.example", "localhost.evil.example:48765", "user@localhost",
                 "localhost/path", ""})
        {
            test_client client(port);
            const auto response =
                client.request(make_request(make_rpc(1, "ping").dump(), {{"Host", host}}));
            result.push_back(response.has_value() ? response->status : 0);
        }

        return result;
    });

    EXPECT_EQ(statuses, (std::vector<int>{200, 200, 200, 200, 200, 403, 403, 403, 403, 403}));
}

TEST_F(mcp_server_test, unsupported_protocol_versions_are_refused)
{
    const auto [supported, unsupported] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.request(
            make_request(make_rpc(1, "ping").dump(), {{"MCP-Protocol-Version", "2025-06-18"}}));
        auto second = client.request(
            make_request(make_rpc(2, "ping").dump(), {{"MCP-Protocol-Version", "1999-01-01"}}));
        return std::make_pair(first, second);
    });

    ASSERT_TRUE(supported.has_value());
    EXPECT_EQ(supported->status, 200);
    ASSERT_TRUE(unsupported.has_value());
    EXPECT_EQ(unsupported->status, 400);
    EXPECT_EQ(unsupported->as_json()["error"]["code"], -32600);
}

TEST_F(mcp_server_test, empty_batches_are_invalid_requests)
{
    const auto response =
        run_client([port = m_port]() { return test_client(port).call(json::array()); });

    ASSERT_TRUE(response.is_object()) << response.dump();
    EXPECT_EQ(response["error"]["code"], -32600);
    EXPECT_TRUE(response["id"].is_null());
}

TEST_F(mcp_server_test, request_ids_must_be_strings_or_numbers)
{
    const auto responses = run_client([port = m_port]() {
        test_client client(port);
        std::vector<json> result;
        for (const auto &id : {json::object(), json::array(), json(true), json(nullptr)})
        {
            result.push_back(client.call(json{{"jsonrpc", "2.0"}, {"id", id}, {"method", "ping"}}));
        }

        /**
         * Also on the path of asynchronous tools, which answer later and echo the id then.
         */
        result.push_back(client.call(json{{"jsonrpc", "2.0"}, {"id", json::object()},
            {"method", "tools/call"}, {"params", {{"name", "later"}}}}));
        return result;
    });

    for (const auto &response : responses)
    {
        EXPECT_EQ(response["error"]["code"], -32600) << response.dump();
        EXPECT_TRUE(response["id"].is_null()) << response.dump();
    }
}

TEST_F(mcp_server_test, errors_echo_usable_request_ids)
{
    const auto [string_id, wrong_version] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.call(json{{"jsonrpc", "2.0"}, {"id", "abc"}, {"method", "ping"}});
        auto second = client.call(json{{"jsonrpc", "1.0"}, {"id", 7}, {"method", "ping"}});
        return std::make_pair(first, second);
    });

    EXPECT_EQ(string_id["id"], "abc");
    EXPECT_TRUE(string_id.contains("result"));
    EXPECT_EQ(wrong_version["id"], 7);
    EXPECT_EQ(wrong_version["error"]["code"], -32600);
}

TEST_F(mcp_server_test, notifications_get_no_reply_but_invalid_ones_do)
{
    const auto [unknown, invalid] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.request(
            make_request(json{{"jsonrpc", "2.0"}, {"method", "notifications/unknown"}}.dump()));

        /**
         * JSON-RPC 2.0 answers a request object with a non-string method with Invalid Request
         * and a null id, also without an id member (see its examples).
         */
        auto second = client.request(make_request(json{{"jsonrpc", "2.0"}, {"method", 1}}.dump()));
        return std::make_pair(first, second);
    });

    ASSERT_TRUE(unknown.has_value());
    EXPECT_EQ(unknown->status, 202);
    EXPECT_TRUE(unknown->body.empty());
    ASSERT_TRUE(invalid.has_value());
    EXPECT_EQ(invalid->as_json()["error"]["code"], -32600);
    EXPECT_TRUE(invalid->as_json()["id"].is_null());
}

TEST_F(mcp_server_test, invalid_utf8_is_answered_instead_of_crashing)
{
    const auto [body, header, after] = run_client([port = m_port]() {
        test_client client(port);
        auto first = client.request(make_request("{\"jsonrpc\": \"\xff\xfe\"}"));
        auto second = client.request(
            make_request(make_rpc(1, "ping").dump(), {{"MCP-Protocol-Version", "\xff\xfe"}}));
        auto third = client.call(make_rpc(2, "ping"));
        return std::make_tuple(first, second, third);
    });

    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->status, 400);
    EXPECT_EQ(body->as_json()["error"]["code"], -32700);
    ASSERT_TRUE(header.has_value());
    EXPECT_EQ(header->status, 400);
    EXPECT_EQ(header->as_json()["error"]["code"], -32600);
    EXPECT_TRUE(after.contains("result")) << after.dump();
}

TEST_F(mcp_server_test, deeply_nested_json_is_refused)
{
    const auto nested = [](int depth) {
        return R"({"jsonrpc":"2.0","id":1,"method":"ping","params":{"x":)" +
               std::string(depth, '[') + std::string(depth, ']') + "}}";
    };

    const auto [too_deep, at_limit, brackets_in_text, after] = run_client([&, port = m_port]() {
        test_client client(port);
        auto first = client.request(make_request(nested(20000)));

        /**
         * The message and its params take two of the 64 levels.
         */
        auto second = client.call(json::parse(nested(62)));
        auto third = client.call(make_call(2, "echo", {{"text", std::string(1000, '[')}}));
        auto fourth = client.call(make_rpc(3, "ping"));
        return std::make_tuple(first, second, third, fourth);
    });

    ASSERT_TRUE(too_deep.has_value());
    EXPECT_EQ(too_deep->status, 400);
    EXPECT_EQ(too_deep->as_json()["error"]["code"], -32600);
    EXPECT_TRUE(at_limit.contains("result")) << at_limit.dump();
    EXPECT_EQ(text_of(brackets_in_text), std::string(1000, '['));
    EXPECT_TRUE(after.contains("result")) << after.dump();
}

TEST_F(mcp_server_test, unexpected_tool_exceptions_are_tool_errors)
{
    m_server.register_tool({"throws_std", "Throws a standard exception.", {{"type", "object"}},
        [](const json &) -> json { throw std::runtime_error("defect"); }});
    m_server.register_tool({"throws_anything", "Throws a non-standard exception.",
        {{"type", "object"}}, [](const json &) -> json { throw 42; }});
    m_server.register_tool(
        {"async_throws_std", "Throws before completing.", {{"type", "object"}}, nullptr,
            [](const json &, const mcp_completion &) { throw std::logic_error("early defect"); }});
    m_server.register_tool({"async_completion_throws", "Throws while completing.",
        {{"type", "object"}}, nullptr, [this](const json &, const mcp_completion &complete) {
            QTimer::singleShot(10, &m_server, [complete]() {
                complete([]() -> json { throw std::runtime_error("late defect"); });
            });
        }});

    const auto responses = run_client([port = m_port]() {
        test_client client(port);
        std::vector<json> result;
        result.push_back(client.call(make_call(1, "throws_std")));
        result.push_back(client.call(make_call(2, "throws_anything")));
        result.push_back(client.call(make_call(3, "async_throws_std")));
        result.push_back(client.call(make_call(4, "async_completion_throws")));
        result.push_back(client.call(make_rpc(5, "ping")));
        return result;
    });

    ASSERT_EQ(responses.size(), 5U);
    EXPECT_EQ(text_of(responses[0]), "Internal error: defect");
    EXPECT_EQ(text_of(responses[1]), "Internal error.");
    EXPECT_EQ(text_of(responses[2]), "Internal error: early defect");
    EXPECT_EQ(text_of(responses[3]), "Internal error: late defect");
    for (int index = 0; index < 4; ++index)
    {
        EXPECT_TRUE(responses[index]["result"]["isError"].get<bool>()) << responses[index].dump();
    }

    EXPECT_TRUE(responses[4].contains("result")) << responses[4].dump();
}

TEST_F(mcp_server_test, unknown_arguments_are_refused)
{
    m_server.register_tool({"async_echo", "Returns its text argument later.",
        {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}}}}, nullptr,
        [](const json &arguments, const mcp_completion &complete) {
            complete(
                [text = arguments.value("text", std::string())]() { return text_content(text); });
        }});
    m_server.register_tool({"open_echo", "Accepts any argument.",
        {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}}},
            {"additionalProperties", true}},
        [](const json &arguments) {
            return text_content(arguments.value("text", std::string()));
        }});

    const auto responses = run_client([port = m_port]() {
        test_client client(port);
        std::vector<json> result;
        result.push_back(client.call(make_rpc(1, "tools/list")));
        result.push_back(client.call(make_call(2, "echo", {{"text", "a"}, {"txt", "b"}})));
        result.push_back(client.call(make_call(3, "async_echo", {{"txt", "b"}})));
        result.push_back(client.call(make_call(4, "echo", {{"text", "a"}})));
        result.push_back(client.call(make_call(5, "async_echo", {{"text", "a"}})));

        /**
         * Schemas without properties, or allowing additional ones, are not checked.
         */
        result.push_back(client.call(make_call(6, "later", {{"delay_ms", 1}, {"extra", 1}})));
        result.push_back(client.call(make_call(7, "open_echo", {{"text", "a"}, {"extra", 1}})));
        return result;
    });

    ASSERT_EQ(responses.size(), 7U);
    for (const auto &tool : responses[0]["result"]["tools"])
    {
        if (tool["name"] == "echo" || tool["name"] == "async_echo")
        {
            EXPECT_EQ(tool["inputSchema"]["additionalProperties"], false) << tool.dump();
        }
        else if (tool["name"] == "open_echo")
        {
            EXPECT_EQ(tool["inputSchema"]["additionalProperties"], true) << tool.dump();
        }
        else
        {
            EXPECT_FALSE(tool["inputSchema"].contains("additionalProperties")) << tool.dump();
        }
    }

    EXPECT_TRUE(responses[1]["result"]["isError"].get<bool>());
    EXPECT_EQ(text_of(responses[1]), "Unknown argument 'txt'; 'echo' accepts: text.");
    EXPECT_TRUE(responses[2]["result"]["isError"].get<bool>());
    EXPECT_EQ(text_of(responses[2]), "Unknown argument 'txt'; 'async_echo' accepts: text.");
    EXPECT_EQ(text_of(responses[3]), "a");
    EXPECT_EQ(text_of(responses[4]), "a");
    EXPECT_EQ(text_of(responses[5]), "done");
    EXPECT_EQ(text_of(responses[6]), "a");
}

TEST_F(mcp_server_test, only_json_content_is_accepted)
{
    const auto statuses = run_client([port = m_port]() {
        std::vector<int> result;
        for (const auto *content_type :
            {NO_HEADER, "", "text/plain", "application/x-www-form-urlencoded",
                "multipart/form-data; boundary=x", "application/jsonp", "application/json",
                "Application/JSON", "application/json; charset=utf-8"})
        {
            test_client client(port);
            const auto response = client.request(
                make_request(make_rpc(1, "ping").dump(), {{"Content-Type", content_type}}));
            result.push_back(response.has_value() ? response->status : 0);
        }

        return result;
    });

    EXPECT_EQ(statuses, (std::vector<int>{415, 415, 415, 415, 415, 415, 200, 200, 200}));
}

TEST_F(mcp_server_test, batches_are_limited)
{
    const auto make_batch = [](int size) {
        auto batch = json::array();
        for (int index = 0; index < size; ++index)
        {
            batch.push_back(make_call(index + 1, "echo", {{"text", std::to_string(index)}}));
        }

        return batch;
    };

    const auto [at_limit, over_limit] = run_client([&, port = m_port]() {
        test_client client(port);
        auto first = client.call(make_batch(16));
        auto second = client.request(make_request(make_batch(17).dump()));
        return std::make_pair(first, second);
    });

    ASSERT_TRUE(at_limit.is_array());
    EXPECT_EQ(at_limit.size(), 16U);
    ASSERT_TRUE(over_limit.has_value());
    EXPECT_EQ(over_limit->status, 400);
    EXPECT_EQ(over_limit->as_json()["error"]["code"], -32600);
}

TEST_F(mcp_server_test, pipelined_requests_take_turns_with_other_events)
{
    /**
     * @brief records the order in which the calls ran; the first one also posts an event, which
     * runs before the second call only if the server returns to the event loop in between.
     */
    auto order = std::make_shared<std::vector<std::string>>();
    m_server.register_tool(
        {"mark", "Records its call.", {{"type", "object"}}, [this, order](const json &arguments) {
             const auto name = arguments.value("name", std::string());
             order->push_back(name);
             if (name == "first")
             {
                 QTimer::singleShot(0, &m_server, [order]() { order->push_back("event"); });
             }

             return text_content(name);
         }});

    const auto responses = run_client([port = m_port]() {
        test_client client(port);
        client.send(make_request(make_call(1, "mark", {{"name", "first"}}).dump()) +
                    make_request(make_call(2, "mark", {{"name", "second"}}).dump()) +
                    make_request(make_call(3, "mark", {{"name", "third"}}).dump()));
        std::vector<std::string> texts;
        for (int index = 0; index < 3; ++index)
        {
            const auto response = client.read();
            texts.push_back(response.has_value() ? text_of(response->as_json()) : "");
        }

        return texts;
    });

    EXPECT_EQ(responses, (std::vector<std::string>{"first", "second", "third"}));
    EXPECT_EQ(*order, (std::vector<std::string>{"first", "event", "second", "third"}));
}

TEST_F(mcp_server_test, clients_that_do_not_read_are_not_served_ahead)
{
    /**
     * @brief 1 MiB responses: 40 of them are far beyond the 8 MiB of unsent data a connection
     * may hold, plus what the operating system buffers.
     */
    constexpr int CALLS = 40;
    auto served = std::make_shared<std::atomic<int>>(0);
    m_server.register_tool(
        {"big", "Returns 1 MiB of text.", {{"type", "object"}}, [served](const json &) {
             ++*served;
             return text_content(std::string(1024 * 1024, 'x'));
         }});

    const auto [served_before_reading, received] = run_client([&, port = m_port]() {
        test_client client(port);
        QByteArray requests;
        for (int index = 0; index < CALLS; ++index)
        {
            requests += make_request(make_call(index + 1, "big").dump());
        }
        client.send(requests);

        /**
         * The main thread keeps serving meanwhile, as far as the server lets it.
         */
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const int before = served->load();

        int count = 0;
        for (int index = 0; index < CALLS; ++index)
        {
            const auto response = client.read();
            if (response.has_value() && response->body.size() > 1024 * 1024)
            {
                ++count;
            }
        }

        return std::make_pair(before, count);
    });

    EXPECT_LT(served_before_reading, CALLS);
    EXPECT_EQ(received, CALLS);
    EXPECT_EQ(served->load(), CALLS);
}

TEST_F(mcp_server_test, calls_in_progress_are_answered_when_the_server_stops)
{
    /**
     * @brief like the click that unticks the MCP server checkbox: the call stops the server and
     * answers afterwards, or stops it right away and answers synchronously.
     */
    m_server.register_tool({"stop_later", "Stops the server, then answers.", {{"type", "object"}},
        nullptr, [this](const json &, const mcp_completion &complete) {
            QTimer::singleShot(0, &m_server, [this]() { m_server.stop(); });
            QTimer::singleShot(50, &m_server,
                [complete]() { complete([]() { return text_content("stopped"); }); });
        }});
    m_server.register_tool(
        {"stop_now", "Stops the server and answers.", {{"type", "object"}}, [this](const json &) {
             m_server.stop();
             return text_content("stopped");
         }});

    for (const auto *tool : {"stop_later", "stop_now"})
    {
        ASSERT_TRUE(m_server.start(0));
        const auto [response, closed] = run_client([tool, port = m_server.port()]() {
            test_client client(port);
            auto answer = client.call(make_call(1, tool));
            return std::make_pair(answer, client.wait_closed());
        });

        EXPECT_EQ(text_of(response), "stopped") << tool << ": " << response.dump();
        EXPECT_TRUE(closed) << tool;
        EXPECT_FALSE(m_server.is_running()) << tool;
    }
}
