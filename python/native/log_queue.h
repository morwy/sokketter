#ifndef SOKKETTER_PYTHON_LOG_QUEUE_H
#define SOKKETTER_PYTHON_LOG_QUEUE_H

#pragma once

#include <libsokketter.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace sokketter_python {
    /**
     * @brief one library log message, with its own copies of the strings.
     */
    struct log_entry
    {
        sokketter::logging_level level = sokketter::logging_level::ERR;
        std::string file = "";
        int line = 0;
        std::string function = "";
        std::string message = "";
    };

    /**
     * @brief thrown by log_queue::wait() once the queue is closed.
     */
    class log_queue_closed : public std::runtime_error
    {
    public:
        log_queue_closed();
    };

    /**
     * @brief moves log messages from the library's threads, which may hold library locks while
     * they log, to one consumer.
     *
     * The queue is a leaf: nothing is called while its mutex is held, and it uses no Python object.
     * When it is full, newer messages are dropped and counted; the consumer receives one message
     * that says how many were dropped, where they would have been.
     */
    class log_queue
    {
    public:
        /**
         * @brief the most messages kept before newer ones are dropped.
         */
        static constexpr std::size_t CAPACITY = 10000;

        /**
         * @brief creates an open, empty queue.
         * @param capacity the most messages kept, at least 1; CAPACITY outside tests.
         */
        explicit log_queue(std::size_t capacity = CAPACITY);

        /**
         * @brief adds a message, unless the queue is full or closed. Never blocks for long and
         * never throws.
         * @param entry the message.
         */
        auto push(log_entry entry) noexcept -> void;

        /**
         * @brief takes the oldest message, waiting for one up to the timeout.
         * @param timeout how long to wait.
         * @return the message, or nothing on timeout.
         * @throw log_queue_closed once the queue is closed; messages still queued then are
         * dropped.
         */
        auto wait(std::chrono::milliseconds timeout) -> std::optional<log_entry>;

        /**
         * @brief closes the queue for good and wakes every waiter.
         */
        auto close() noexcept -> void;

    private:
        /**
         * @brief a kept message and the count of messages dropped right after it.
         */
        struct kept_entry
        {
            log_entry entry;
            std::size_t dropped_after = 0;
        };

        std::size_t m_capacity;
        std::mutex m_mutex;
        std::condition_variable m_ready;
        std::deque<kept_entry> m_entries;

        /**
         * @brief messages dropped while the queue was empty, or after the message taken last.
         */
        std::size_t m_dropped = 0;

        bool m_is_closed = false;
    };

    /**
     * @brief the process's queue, which the library's logging callback feeds; never destroyed.
     */
    auto process_log_queue() -> log_queue &;
} // namespace sokketter_python

#endif // SOKKETTER_PYTHON_LOG_QUEUE_H
