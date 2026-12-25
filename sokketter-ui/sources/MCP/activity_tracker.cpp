#include <activity_tracker.h>

activity_tracker::device_operation::device_operation(activity_tracker *tracker)
    : m_tracker(tracker)
{
    ++tracker->m_pending_device_operations;
    emit tracker->changed();
}

activity_tracker::device_operation::~device_operation()
{
    end();
}

auto activity_tracker::device_operation::end() -> void
{
    if (m_is_ended)
    {
        return;
    }

    m_is_ended = true;
    if (m_tracker != nullptr)
    {
        m_tracker->end_device_operation();
    }
}

auto activity_tracker::begin_enumeration() -> quint64
{
    const quint64 generation = ++m_requested_generation;
    emit changed();
    return generation;
}

auto activity_tracker::end_enumeration(quint64 generation) -> void
{
    if (generation != m_requested_generation)
    {
        return;
    }

    m_completed_generation = generation;
    emit changed();
}

auto activity_tracker::begin_device_operation() -> std::shared_ptr<device_operation>
{
    return std::make_shared<device_operation>(this);
}

auto activity_tracker::activity() const -> ui_activity
{
    return ui_activity{
        m_requested_generation != m_completed_generation, m_pending_device_operations};
}

auto activity_tracker::end_device_operation() -> void
{
    --m_pending_device_operations;
    emit changed();
}
