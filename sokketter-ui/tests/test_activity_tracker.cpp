#include <activity_tracker.h>

#include <gtest/gtest.h>

#include <memory>

/**
 * @brief the activity the main window reports to the MCP tools that wait for it to settle.
 */
class activity_tracker_test : public ::testing::Test
{
protected:
    activity_tracker m_tracker;
    int m_changes = 0;

    auto SetUp() -> void override
    {
        QObject::connect(&m_tracker, &activity_tracker::changed, [this]() { ++m_changes; });
    }
};

TEST_F(activity_tracker_test, starts_idle)
{
    const auto activity = m_tracker.activity();

    EXPECT_FALSE(activity.is_enumerating);
    EXPECT_EQ(activity.pending_device_operations, 0);
    EXPECT_FALSE(activity.is_busy());
}

TEST_F(activity_tracker_test, enumeration_runs_until_its_request_completes)
{
    const auto generation = m_tracker.begin_enumeration();
    EXPECT_TRUE(m_tracker.activity().is_enumerating);

    m_tracker.end_enumeration(generation);
    EXPECT_FALSE(m_tracker.activity().is_enumerating);
    EXPECT_EQ(m_changes, 2);
}

TEST_F(activity_tracker_test, completion_of_a_superseded_request_does_not_end_the_enumeration)
{
    /**
     * The library runs only the latest of queued requests; the completion of the run that was
     * in progress when the second request came may arrive before the second run starts.
     */
    const auto first = m_tracker.begin_enumeration();
    const auto second = m_tracker.begin_enumeration();
    const auto changes = m_changes;

    m_tracker.end_enumeration(first);
    EXPECT_TRUE(m_tracker.activity().is_enumerating);
    EXPECT_EQ(m_changes, changes);

    m_tracker.end_enumeration(second);
    EXPECT_FALSE(m_tracker.activity().is_enumerating);
}

TEST_F(activity_tracker_test, device_operations_are_counted_until_they_end)
{
    auto first = m_tracker.begin_device_operation();
    auto second = m_tracker.begin_device_operation();
    EXPECT_EQ(m_tracker.activity().pending_device_operations, 2);
    EXPECT_TRUE(m_tracker.activity().is_busy());

    first->end();
    first->end();
    EXPECT_EQ(m_tracker.activity().pending_device_operations, 1);

    /**
     * An operation whose callbacks are dropped without running ends with its last owner.
     */
    second.reset();
    EXPECT_EQ(m_tracker.activity().pending_device_operations, 0);
    EXPECT_FALSE(m_tracker.activity().is_busy());

    first.reset();
    EXPECT_EQ(m_tracker.activity().pending_device_operations, 0);
    EXPECT_EQ(m_changes, 4);
}

TEST(activity_tracker_lifetime_test, operations_may_outlive_the_tracker)
{
    auto tracker = std::make_unique<activity_tracker>();
    auto operation = tracker->begin_device_operation();

    tracker.reset();

    EXPECT_NO_FATAL_FAILURE(operation->end());
    EXPECT_NO_FATAL_FAILURE(operation.reset());
}
