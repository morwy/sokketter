#include "log_queue.h"

#include <utility>

sokketter_python::log_queue_closed::log_queue_closed()
    : std::runtime_error("the sokketter log queue is closed")
{
}

sokketter_python::log_queue::log_queue(std::size_t capacity)
    : m_capacity(capacity == 0 ? 1 : capacity)
{
}

auto sokketter_python::log_queue::push(log_entry entry) noexcept -> void
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_is_closed)
        {
            return;
        }

        if (m_entries.size() >= m_capacity)
        {
            ++m_entries.back().dropped_after;
            return;
        }

        try
        {
            m_entries.push_back(kept_entry{std::move(entry), 0});
        }
        catch (...)
        {
            if (m_entries.empty())
            {
                ++m_dropped;
            }
            else
            {
                ++m_entries.back().dropped_after;
            }
            return;
        }
    }

    m_ready.notify_one();
}

auto sokketter_python::log_queue::wait(std::chrono::milliseconds timeout)
    -> std::optional<log_entry>
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_ready.wait_for(lock, timeout, [this]() {
        return m_is_closed || !m_entries.empty() || m_dropped > 0;
    });

    if (m_is_closed)
    {
        throw log_queue_closed();
    }

    /**
     * @attention the drop report comes where the dropped messages would have been: after the
     * message taken last, before the ones kept after the gap.
     */
    if (m_dropped > 0)
    {
        log_entry report;
        report.level = sokketter::logging_level::WARN;
        report.message = std::to_string(m_dropped) + " log messages were dropped";
        m_dropped = 0;
        return report;
    }

    if (m_entries.empty())
    {
        return std::nullopt;
    }

    kept_entry kept = std::move(m_entries.front());
    m_entries.pop_front();
    m_dropped = kept.dropped_after;
    return std::move(kept.entry);
}

auto sokketter_python::log_queue::close() noexcept -> void
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_is_closed = true;
        m_entries.clear();
    }

    m_ready.notify_all();
}

auto sokketter_python::process_log_queue() -> log_queue &
{
    /**
     * @attention allocated once and never destroyed, so that a library thread that still logs while
     * the process exits never reaches a destroyed queue.
     */
    static auto *queue = new log_queue();
    return *queue;
}
