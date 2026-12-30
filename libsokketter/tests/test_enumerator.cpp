/**
 * @brief the search thread on its own: stopping and restarting.
 */
#include "fakes.h"
#include "test_support.h"

#include <device_enumerator.h>
#include <device_registry.h>

#include <atomic>
#include <chrono>
#include <future>
#include <thread>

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

TEST_F(enumerator_test, nothing_is_searched_after_stop_until_resume)
{
    test_support::signal completed;
    device_enumerator enumerator(search, registry);
    enumerator.stop();

    enumerator.start(ethernet_only(), nullptr,
        [&completed](sokketter::enumeration_status) { completed.raise(); });
    EXPECT_TRUE(enumerator.run(ethernet_only()).empty());
    EXPECT_FALSE(completed.wait(200ms));
    EXPECT_EQ(search.find_calls, 0);

    enumerator.resume();
    EXPECT_EQ(enumerator.run(ethernet_only()).size(), 1u);

    enumerator.stop();
    search.stop();
}

TEST_F(enumerator_test, stop_waits_for_a_callback_on_the_search_thread)
{
    test_support::signal entered;
    test_support::signal release;
    std::atomic_bool callback_ended = false;
    device_enumerator enumerator(search, registry);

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
    device_enumerator enumerator(search, registry);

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

TEST_F(enumerator_test, a_search_running_at_stop_delivers_nothing_and_searches_start_again)
{
    std::atomic_bool delivered = false;
    std::atomic_bool first_completed = false;
    test_support::signal completed;
    device_enumerator enumerator(search, registry);

    /**
     * @brief stop() waits for the running network search, then drops what it found.
     */
    search.hold_network(true);
    enumerator.start(
        ethernet_only(),
        [&delivered](std::vector<std::shared_ptr<sokketter::power_strip>> &devices) {
            if (!devices.empty())
            {
                delivered = true;
            }
        },
        [&first_completed](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::COMPLETED)
            {
                first_completed = true;
            }
        });
    ASSERT_TRUE(search.wait_for_network_searches(1));

    auto stopping = std::async(std::launch::async, [&]() { enumerator.stop(); });
    EXPECT_EQ(stopping.wait_for(100ms), std::future_status::timeout);
    search.hold_network(false);
    ASSERT_EQ(stopping.wait_for(5s), std::future_status::ready);

    EXPECT_FALSE(delivered);
    EXPECT_FALSE(first_completed);
    EXPECT_TRUE(registry.snapshot().empty());

    search.stop();
    ASSERT_TRUE(search.start());
    enumerator.resume();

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

TEST_F(enumerator_test, a_search_stopped_during_the_probe_runs_no_network_search)
{
    device_enumerator enumerator(search, registry);

    /**
     * @brief a first search stores the strip with its address, so that the next one probes it.
     */
    ASSERT_EQ(enumerator.run(ethernet_only()).size(), 1U);
    const int network_searches_before = search.network_searches;

    std::atomic_int deliveries = 0;
    std::atomic_bool looked_for_new = false;
    std::atomic_bool completed = false;
    search.hold_blocking(true);
    enumerator.start(
        ethernet_only(),
        [&deliveries](std::vector<std::shared_ptr<sokketter::power_strip>> &) { ++deliveries; },
        [&looked_for_new, &completed](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES)
            {
                looked_for_new = true;
            }
            if (status == sokketter::enumeration_status::COMPLETED)
            {
                completed = true;
            }
        });

    /**
     * @brief the probe is the search's first find; stop() waits for it, then the search ends.
     */
    while (search.blocking_waiting == 0)
    {
        std::this_thread::sleep_for(1ms);
    }

    auto stopping = std::async(std::launch::async, [&]() { enumerator.stop(); });
    EXPECT_EQ(stopping.wait_for(100ms), std::future_status::timeout);
    search.hold_blocking(false);
    ASSERT_EQ(stopping.wait_for(5s), std::future_status::ready);

    EXPECT_EQ(search.network_searches, network_searches_before);
    EXPECT_EQ(deliveries, 0);
    EXPECT_FALSE(looked_for_new);
    EXPECT_FALSE(completed);
}

TEST_F(enumerator_test, a_search_stopped_during_its_last_delivery_reports_no_completed)
{
    device_enumerator enumerator(search, registry);

    /**
     * @brief the registry starts empty, so the first list with a strip is the delivery after the
     * network search, the search's last step before COMPLETED.
     */
    test_support::signal delivering;
    test_support::signal release;
    std::atomic_bool completed = false;
    enumerator.start(
        ethernet_only(),
        [&delivering, &release](std::vector<std::shared_ptr<sokketter::power_strip>> &devices) {
            if (!devices.empty())
            {
                delivering.raise();
                (void)release.wait();
            }
        },
        [&completed](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::COMPLETED)
            {
                completed = true;
            }
        });
    ASSERT_TRUE(delivering.wait());

    auto stopping = std::async(std::launch::async, [&]() { enumerator.stop(); });
    EXPECT_EQ(stopping.wait_for(100ms), std::future_status::timeout);
    release.raise();
    ASSERT_EQ(stopping.wait_for(5s), std::future_status::ready);

    EXPECT_FALSE(completed);
}

TEST_F(enumerator_test, a_stop_during_a_status_report_starts_no_search)
{
    device_enumerator enumerator(search, registry);

    /**
     * @brief the status callback blocks while it reports the network search, so stop() arrives
     * after the check before the report and before the search the report announces.
     */
    test_support::signal reporting;
    test_support::signal release;
    enumerator.start(
        ethernet_only(), nullptr, [&reporting, &release](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES)
            {
                reporting.raise();
                (void)release.wait();
            }
        });
    ASSERT_TRUE(reporting.wait());

    auto stopping = std::async(std::launch::async, [&]() { enumerator.stop(); });
    EXPECT_EQ(stopping.wait_for(100ms), std::future_status::timeout);
    release.raise();
    ASSERT_EQ(stopping.wait_for(5s), std::future_status::ready);

    EXPECT_EQ(search.network_searches, 0);
}
