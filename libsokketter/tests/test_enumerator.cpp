/**
 * @brief the search thread on its own: abandoned searches and restarting after stop().
 */
#include "fakes.h"
#include "test_support.h"

#include <device_enumerator.h>
#include <device_registry.h>

#include <chrono>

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

TEST_F(enumerator_test, a_late_completion_of_an_abandoned_search_does_not_end_the_next_one)
{
    constexpr auto timeout = 500ms;
    first_status third;
    device_enumerator enumerator(search, registry, timeout);

    /**
     * @brief the first search is abandoned: its completion only comes after its wait ended.
     */
    search.hold_async(true);
    enumerator.start(ethernet_only(), nullptr, nullptr);
    ASSERT_TRUE(search.wait_for_async_searches(1));
    std::this_thread::sleep_for(timeout * 2);

    /**
     * @brief the second search never completes on its own.
     */
    search.skip_completion = true;
    enumerator.start(ethernet_only(), nullptr, nullptr);
    ASSERT_TRUE(search.wait_for_async_searches(2));

    /**
     * @brief now the first search completes, while the second one waits.
     */
    const auto released = std::chrono::steady_clock::now();
    search.hold_async(false);
    enumerator.start(ethernet_only(), nullptr, third.callback());

    ASSERT_TRUE(third.arrived.wait());
    EXPECT_GE(third.time - released, timeout / 2);

    /**
     * @brief as in the core: abandoned searches may still report until the search stops.
     */
    enumerator.stop();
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
