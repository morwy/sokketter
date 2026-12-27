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
        test_support::signal arrived;
        std::chrono::steady_clock::time_point time;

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

    class enumerator_test : public ::testing::Test
    {
    protected:
        test_support::storage_folder storage;
        fakes::search search;
        device_registry registry;

        auto SetUp() -> void override
        {
            ASSERT_TRUE(registry.open());
            auto host = std::make_shared<fakes::lan_host>();
            search.lan_hosts.push_back(host);
        }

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

    /** @brief the first search is abandoned: its completion only comes after its wait ended. */
    search.hold_async(true);
    enumerator.start(ethernet_only(), nullptr, nullptr);
    ASSERT_TRUE(search.wait_for_async_searches(1));
    std::this_thread::sleep_for(timeout * 2);

    /** @brief the second search never completes on its own. */
    search.skip_completion = true;
    enumerator.start(ethernet_only(), nullptr, nullptr);
    ASSERT_TRUE(search.wait_for_async_searches(2));

    /** @brief now the first search completes, while the second one waits. */
    const auto released = std::chrono::steady_clock::now();
    search.hold_async(false);
    enumerator.start(ethernet_only(), nullptr, third.callback());

    ASSERT_TRUE(third.arrived.wait());
    EXPECT_GE(third.time - released, timeout / 2);

    /** @brief as in the core: abandoned searches may still report until the search stops. */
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
