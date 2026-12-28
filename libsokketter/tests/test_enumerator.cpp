/**
 * @brief the search thread on its own: abandoned searches and restarting after stop().
 */
#include "fakes.h"
#include "test_support.h"

#include <device_enumerator.h>
#include <device_registry.h>

#include <atomic>
#include <chrono>
#include <future>

namespace {
    using namespace std::chrono_literals;

    /**
     * @brief a filter for network strips only.
     * @return the filter.
     */
    auto ethernet_only() -> sokketter::device_filter
    {
        sokketter::device_filter filter;
        filter.usb = false;
        return filter;
    }

    /**
     * @brief records when a request's first status arrives.
     */
    struct first_status
    {
        /**
         * @brief raised when the first status arrives.
         */
        test_support::signal arrived;

        /**
         * @brief when the first status arrived; valid once arrived is raised.
         */
        std::chrono::steady_clock::time_point time;

        /**
         * @brief a status callback that records the first status.
         * @return the callback; this object must outlive it.
         */
        auto callback() -> sokketter::status_callback
        {
            return [this](sokketter::enumeration_status) {
                if (!arrived.is_raised())
                {
                    time = std::chrono::steady_clock::now();
                    arrived.raise();
                }
            };
        }
    };

    /**
     * @brief an open registry and one simulated LAN strip, with no core around them.
     */
    class enumerator_test : public ::testing::Test
    {
    protected:
        /**
         * @brief the test's own storage folder.
         */
        test_support::storage_folder storage;

        /**
         * @brief the simulated strips the enumerator finds.
         */
        fakes::search search;

        /**
         * @brief receives the found strips.
         */
        device_registry registry;

        /**
         * @brief opens the registry and adds the simulated LAN strip.
         */
        auto SetUp() -> void override
        {
            ASSERT_TRUE(registry.open());
            auto host = std::make_shared<fakes::lan_host>();
            search.lan_hosts.push_back(host);
        }

        /**
         * @brief ends the searches, then closes the registry.
         */
        auto TearDown() -> void override
        {
            search.stop();
            registry.close();
        }
    };
} // namespace

TEST_F(enumerator_test, late_results_of_an_abandoned_search_are_dropped)
{
    constexpr auto timeout = 300ms;
    test_support::signal completed;
    device_enumerator enumerator(search, registry, timeout);

    /**
     * @brief the search is abandoned: it only answers after its wait ended.
     */
    search.hold_async(true);
    enumerator.start(ethernet_only(), nullptr, [&completed](sokketter::enumeration_status status) {
        if (status == sokketter::enumeration_status::COMPLETED)
        {
            completed.raise();
        }
    });
    EXPECT_TRUE(search.wait_for_async_searches(1));
    std::this_thread::sleep_for(timeout * 2);

    search.hold_async(false);
    EXPECT_TRUE(completed.wait());

    EXPECT_TRUE(registry.snapshot().empty());

    enumerator.stop();
    search.stop();
}

TEST_F(enumerator_test, a_search_during_an_abandoned_one_costs_one_timeout)
{
    constexpr std::chrono::milliseconds completion_timeout = 1000ms;
    test_support::signal second_completed;
    test_support::signal third_completed;
    device_enumerator enumerator(search, registry, completion_timeout);
    auto on_completed = [](test_support::signal &signal) {
        return [&signal](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::COMPLETED)
            {
                signal.raise();
            }
        };
    };

    /**
     * @brief the first search still runs in kommpot after its wait was given up.
     */
    search.hold_async(true);
    enumerator.start(ethernet_only(), nullptr, nullptr);
    EXPECT_TRUE(search.wait_for_async_searches(1));
    std::this_thread::sleep_for(completion_timeout + 300ms);

    /**
     * @brief kommpot ignores the second search, which is given up after one timeout, not two.
     */
    const auto second_started = std::chrono::steady_clock::now();
    enumerator.start(ethernet_only(), nullptr, on_completed(second_completed));
    ASSERT_TRUE(second_completed.wait(3 * completion_timeout));
    EXPECT_LT(std::chrono::steady_clock::now() - second_started, completion_timeout * 3 / 2);
    EXPECT_EQ(search.ignored_async_searches, 1);

    /**
     * @brief the late devices of the first search are dropped; once it ended, the next search
     * runs at once and finds them.
     */
    search.hold_async(false);
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(registry.snapshot().size(), 0u);

    const auto third_started = std::chrono::steady_clock::now();
    enumerator.start(ethernet_only(), nullptr, on_completed(third_completed));
    ASSERT_TRUE(third_completed.wait(3 * completion_timeout));
    EXPECT_LT(std::chrono::steady_clock::now() - third_started, completion_timeout / 2);
    EXPECT_EQ(search.async_searches, 2);
    EXPECT_EQ(registry.snapshot().size(), 1u);

    enumerator.stop();
    search.stop();
}

TEST_F(enumerator_test, a_search_kommpot_ignored_does_not_stop_later_searches)
{
    constexpr std::chrono::milliseconds completion_timeout = 1000ms;
    std::atomic_int completions = 0;
    test_support::signal first_completed;
    test_support::signal second_completed;
    test_support::signal third_completed;
    device_enumerator enumerator(search, registry, completion_timeout);
    auto counting = [&]() {
        return [&](sokketter::enumeration_status status) {
            if (status != sokketter::enumeration_status::COMPLETED)
            {
                return;
            }
            const int count = ++completions;
            (count == 1      ? first_completed
                : count == 2 ? second_completed
                             : third_completed)
                .raise();
        };
    };

    /**
     * @brief the first search reported COMPLETED but has not ended yet, so kommpot ignores the
     * second one.
     */
    search.hold_after_completion(true);
    enumerator.start(ethernet_only(), nullptr, counting());
    ASSERT_TRUE(first_completed.wait());
    EXPECT_EQ(registry.snapshot().size(), 1u);
    (void)registry.forget(registry.snapshot().front());

    enumerator.start(ethernet_only(), nullptr, counting());
    ASSERT_TRUE(second_completed.wait(3 * completion_timeout));
    EXPECT_EQ(search.ignored_async_searches, 1);
    search.hold_after_completion(false);

    /**
     * @brief the ignored search is given up, and the next one searches again at once instead of
     * waiting another timeout for it.
     */
    const auto third_started = std::chrono::steady_clock::now();
    enumerator.start(ethernet_only(), nullptr, counting());
    ASSERT_TRUE(third_completed.wait(3 * completion_timeout));
    EXPECT_LT(std::chrono::steady_clock::now() - third_started, completion_timeout / 2);
    EXPECT_EQ(search.async_searches, 2);
    EXPECT_EQ(registry.snapshot().size(), 1u);

    enumerator.stop();
    search.stop();
}

TEST_F(enumerator_test, nothing_is_searched_after_stop_until_resume)
{
    test_support::signal completed;
    device_enumerator enumerator(search, registry, 500ms);
    enumerator.stop();

    enumerator.start(ethernet_only(), nullptr,
        [&completed](sokketter::enumeration_status) { completed.raise(); });
    EXPECT_TRUE(enumerator.run(ethernet_only()).empty());
    EXPECT_FALSE(completed.wait(200ms));
    EXPECT_EQ(search.async_searches, 0);
    EXPECT_EQ(search.find_calls, 0);

    enumerator.resume();
    EXPECT_EQ(enumerator.run(ethernet_only()).size(), 1u);

    enumerator.stop();
    search.stop();
}

TEST_F(enumerator_test, stop_waits_for_a_callback_on_kommpots_thread)
{
    test_support::signal entered;
    test_support::signal release;
    std::atomic_bool callback_ended = false;
    device_enumerator enumerator(search, registry, 2s);

    enumerator.start(
        ethernet_only(),
        [&](std::vector<std::shared_ptr<sokketter::power_strip>> &devices) {
            if (devices.empty())
            {
                return;
            }
            entered.raise();
            EXPECT_TRUE(release.wait());
            callback_ended = true;
        },
        nullptr);
    ASSERT_TRUE(entered.wait());

    std::atomic_bool stopped = false;
    std::thread stopping([&]() {
        enumerator.stop();
        stopped = true;
    });

    std::this_thread::sleep_for(100ms);
    EXPECT_FALSE(stopped);

    release.raise();
    stopping.join();
    EXPECT_TRUE(callback_ended);

    search.stop();
}

TEST_F(enumerator_test, a_callback_that_starts_a_search_during_stop_does_not_deadlock)
{
    test_support::signal entered;
    test_support::signal stop_began;
    device_enumerator enumerator(search, registry, 2s);

    sokketter::device_filter nothing;
    nothing.usb = false;
    nothing.ethernet = false;

    /**
     * @brief a search for nothing delivers its list on the search thread itself.
     */
    enumerator.start(
        nothing,
        [&](std::vector<std::shared_ptr<sokketter::power_strip>> &) {
            entered.raise();
            (void)stop_began.wait();
            std::this_thread::sleep_for(50ms);
            enumerator.start(nothing, nullptr, nullptr);
        },
        nullptr);
    ASSERT_TRUE(entered.wait());

    auto stopping = std::async(std::launch::async, [&]() {
        stop_began.raise();
        enumerator.stop();
    });

    EXPECT_EQ(stopping.wait_for(5s), std::future_status::ready);
    stopping.get();
    search.stop();
}

TEST_F(enumerator_test, a_search_starts_again_after_stop)
{
    test_support::signal completed;
    device_enumerator enumerator(search, registry, 500ms);

    search.skip_completion = true;
    enumerator.start(ethernet_only(), nullptr, nullptr);
    ASSERT_TRUE(search.wait_for_async_searches(1));
    enumerator.stop();
    search.stop();
    ASSERT_TRUE(search.start());
    enumerator.resume();

    search.skip_completion = false;
    enumerator.start(ethernet_only(), nullptr, [&completed](sokketter::enumeration_status status) {
        if (status == sokketter::enumeration_status::COMPLETED)
        {
            completed.raise();
        }
    });

    EXPECT_TRUE(completed.wait());
    EXPECT_EQ(registry.snapshot().size(), 1u);

    enumerator.stop();
    search.stop();
}
