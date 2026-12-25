#include <http_server.h>
#include <mcp_test_client.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

/**
 * @brief the HTTP layer on its own, with a handler that echoes the request path: answered right
 * away, later (/later), with a forced close (/close) or by throwing (/throw).
 */
class http_server_test : public ::testing::Test
{
protected:
    std::vector<std::string> m_handled;
    std::vector<http_server::abandoned_check> m_abandoned_checks;
    http_server::responder m_held;

    http_server m_server{[this](const http_request &request, http_server::responder respond,
                             http_server::abandoned_check is_abandoned) {
                             const auto path = request.path.toStdString();
                             m_handled.push_back(path);
                             m_abandoned_checks.push_back(is_abandoned);

                             ::http_response response;
                             response.content_type = "text/plain";
                             response.body = request.path;

                             if (path == "/throw")
                             {
                                 throw std::runtime_error("handler failed");
                             }

                             if (path == "/close")
                             {
                                 response.close = true;
                             }

                             if (path == "/hold")
                             {
                                 m_held = std::move(respond);
                                 return;
                             }

                             if (path == "/later")
                             {
                                 QTimer::singleShot(
                                     200, &m_server, [respond, response]() { respond(response); });
                                 return;
                             }

                             respond(response);
                         },
        http_server_limits{}, "Test server"};

    uint16_t m_port = 0;

    auto SetUp() -> void override
    {
        ASSERT_TRUE(m_server.start(0)) << m_server.error_string().toStdString();
        m_port = m_server.port();
    }

    [[nodiscard]] static auto get(const std::string &path) -> QByteArray
    {
        return mcp_test::make_request("", {{"Content-Type", mcp_test::NO_HEADER}}, "GET", path);
    }
};

TEST_F(http_server_test, pipelined_requests_are_answered_in_order_also_when_answered_later)
{
    const auto bodies = mcp_test::run_client([port = m_port]() {
        mcp_test::test_client client(port);
        client.send(get("/later") + get("/now"));
        std::vector<std::string> result;
        for (int index = 0; index < 2; ++index)
        {
            const auto response = client.read();
            result.push_back(response.has_value() ? response->body : "<none>");
        }

        return result;
    });

    EXPECT_EQ(bodies, (std::vector<std::string>{"/later", "/now"}));
    EXPECT_EQ(m_handled, (std::vector<std::string>{"/later", "/now"}));
}

TEST_F(http_server_test, connections_are_kept_unless_a_response_closes_them)
{
    const auto [kept, closed, is_closed] = mcp_test::run_client([port = m_port]() {
        mcp_test::test_client client(port);
        auto first = client.request(get("/now"));
        auto second = client.request(get("/close"));
        return std::make_tuple(first, second, client.wait_closed());
    });

    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->header("connection"), "keep-alive");
    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->header("connection"), "close");
    EXPECT_TRUE(is_closed);
}

TEST_F(http_server_test, oversized_headers_are_refused_also_when_complete)
{
    /**
     * The whole request, end of the headers included, arrives in one write: the limit must hold
     * without waiting for more data.
     */
    const auto padded_get = [](qsizetype padding) {
        return QByteArray("GET /now HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Padding: ") +
               QByteArray(padding, 'x') + QByteArray("\r\n\r\n");
    };

    const auto [oversized, is_closed, fitting] =
        mcp_test::run_client([port = m_port, padded_get]() {
            mcp_test::test_client client(port);
            auto refused = client.request(padded_get(http_server_limits{}.max_header_size + 1));
            const auto closed = client.wait_closed();
            auto accepted = mcp_test::test_client(port).request(
                padded_get(http_server_limits{}.max_header_size - 1024));
            return std::make_tuple(refused, closed, accepted);
        });

    ASSERT_TRUE(oversized.has_value());
    EXPECT_EQ(oversized->status, 431);
    EXPECT_TRUE(is_closed);
    ASSERT_TRUE(fitting.has_value());
    EXPECT_EQ(fitting->status, 200);
    EXPECT_EQ(m_handled, (std::vector<std::string>{"/now"}));
}

TEST_F(http_server_test, failing_handlers_cost_only_their_connection)
{
    const auto [failed, next] = mcp_test::run_client([port = m_port]() {
        mcp_test::test_client broken(port);
        auto first = broken.request(get("/throw"));
        mcp_test::test_client other(port);
        return std::make_pair(first, other.request(get("/now")));
    });

    ASSERT_TRUE(failed.has_value());
    EXPECT_EQ(failed->status, 500);
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(next->body, "/now");
}

TEST_F(http_server_test, held_requests_are_answered_when_the_server_stops)
{
    /**
     * Stops the server while the request is held, then answers it, as the click that switches
     * the MCP server off does.
     */
    QTimer::singleShot(300, &m_server, [this]() {
        m_server.stop();
        if (m_held)
        {
            m_held(::http_response{200, "OK", "text/plain", "held", {}, false});
        }
    });

    const auto response = mcp_test::run_client([port = m_port]() {
        mcp_test::test_client client(port);
        client.send(get("/hold"));
        return client.read();
    });

    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->body, "held");
    EXPECT_EQ(response->header("connection"), "close");
    EXPECT_FALSE(m_server.is_running());
}

TEST_F(http_server_test, abandoned_requests_are_detected)
{
    mcp_test::run_client([port = m_port]() {
        mcp_test::test_client client(port);
        client.send(get("/hold"));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        return 0;
    });

    ASSERT_EQ(m_abandoned_checks.size(), 1U);

    /**
     * The client went away without an answer: the handler can tell and stop waiting.
     */
    QElapsedTimer elapsed;
    elapsed.start();
    while (!m_abandoned_checks[0]() && elapsed.elapsed() < 3000)
    {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }

    EXPECT_TRUE(m_abandoned_checks[0]());
    m_held(::http_response{});
}
