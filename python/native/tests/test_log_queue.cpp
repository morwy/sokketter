#include "log_queue.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

using sokketter_python::log_entry;
using sokketter_python::log_queue;
using sokketter_python::log_queue_closed;

namespace {
    constexpr std::chrono::milliseconds NO_WAIT{0};

    auto message(const std::string &text) -> log_entry
    {
        log_entry entry;
        entry.level = sokketter::logging_level::INFO;
        entry.file = "file.cpp";
        entry.line = 7;
        entry.function = "function";
        entry.message = text;
        return entry;
    }
} // namespace

TEST(log_queue_test, messages_come_out_in_order)
{
    log_queue queue;
    queue.push(message("first"));
    queue.push(message("second"));

    EXPECT_EQ(queue.wait(NO_WAIT)->message, "first");

    const auto second = queue.wait(NO_WAIT);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->message, "second");
    EXPECT_EQ(second->file, "file.cpp");
    EXPECT_EQ(second->line, 7);
    EXPECT_EQ(second->function, "function");
    EXPECT_EQ(second->level, sokketter::logging_level::INFO);
}

TEST(log_queue_test, an_empty_queue_times_out)
{
    log_queue queue;

    const auto started = std::chrono::steady_clock::now();
    EXPECT_FALSE(queue.wait(std::chrono::milliseconds(50)).has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(40));
}

TEST(log_queue_test, a_full_queue_reports_the_dropped_messages_at_the_gap)
{
    log_queue queue(2);
    queue.push(message("kept 1"));
    queue.push(message("kept 2"));
    queue.push(message("dropped 1"));
    queue.push(message("dropped 2"));
    queue.push(message("dropped 3"));

    EXPECT_EQ(queue.wait(NO_WAIT)->message, "kept 1");

    queue.push(message("kept 3"));
    EXPECT_EQ(queue.wait(NO_WAIT)->message, "kept 2");

    const auto report = queue.wait(NO_WAIT);
    ASSERT_TRUE(report.has_value());
    EXPECT_EQ(report->message, "3 log messages were dropped");
    EXPECT_EQ(report->level, sokketter::logging_level::WARN);

    EXPECT_EQ(queue.wait(NO_WAIT)->message, "kept 3");
    EXPECT_FALSE(queue.wait(NO_WAIT).has_value());
}

TEST(log_queue_test, close_wakes_the_waiter)
{
    log_queue queue;
    bool closed_seen = false;

    std::thread waiter([&queue, &closed_seen]() {
        try
        {
            static_cast<void>(queue.wait(std::chrono::seconds(30)));
        }
        catch (const log_queue_closed &)
        {
            closed_seen = true;
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto started = std::chrono::steady_clock::now();
    queue.close();
    waiter.join();

    EXPECT_TRUE(closed_seen);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
}

TEST(log_queue_test, a_closed_queue_takes_nothing)
{
    log_queue queue;
    queue.push(message("before"));
    queue.close();
    queue.push(message("after"));

    EXPECT_THROW(static_cast<void>(queue.wait(NO_WAIT)), log_queue_closed);
}
