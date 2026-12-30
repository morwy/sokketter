/**
 * @brief operations that run at the same time: each test runs two of them against each other.
 */
#include "fakes.h"
#include "test_support.h"

#include <device_enumerator.h>
#include <device_registry.h>
#include <devices/power_strip_base.h>
#include <devices/test_device.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using sokketter::operation_result;

    /**
     * @brief a strip whose device answers from memory, and whose first reading can be held.
     */
    class scripted_strip : public power_strip_base
    {
    public:
        /**
         * @brief creates a detached strip of the fake model.
         * @param persist saves the device database the strip belongs to.
         */
        explicit scripted_strip(persist_function persist = []() { return true; })
            : power_strip_base(test_device::fake_model(), std::move(persist))
        {}

        /**
         * @brief while set, the first reading waits until release is raised.
         */
        std::atomic_bool hold_first_read = false;

        /**
         * @brief raised when the first reading starts.
         */
        test_support::signal first_read_started;

        /**
         * @brief raised when the second reading starts.
         */
        test_support::signal second_read_started;

        /**
         * @brief lets a held first reading go on.
         */
        test_support::signal release;

        /**
         * @brief the number of switchings.
         */
        std::atomic_int writes = 0;

        /**
         * @brief reads a socket's state from memory.
         * @param socket the socket, counted from 0.
         * @return true if the socket is on.
         */
        auto is_on(size_t socket) -> bool
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            return m_states.at(socket);
        }

    protected:
        /**
         * @brief switches a socket in memory.
         * @param socket zero-based and in range.
         * @param on true to switch it on, false to switch it off.
         * @return OK.
         */
        auto write_power(size_t socket, bool on) -> operation_result override
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_states.at(socket) = on;
            ++writes;
            return operation_result::OK;
        }

        /**
         * @brief reads a socket's state from memory, holding the first reading if asked to.
         * @param socket zero-based and in range.
         * @return OK and the state.
         */
        auto read_power(size_t socket) -> sokketter::socket_reading override
        {
            const int reading = ++m_reads;
            if (reading == 1 && hold_first_read)
            {
                first_read_started.raise();
                EXPECT_TRUE(release.wait());
            }
            if (reading == 2)
            {
                second_read_started.raise();
            }

            const std::lock_guard<std::mutex> lock(m_mutex);
            return {operation_result::OK, m_states.at(socket)};
        }

        /**
         * @brief accepts every password.
         * @return OK.
         */
        auto check_password(const std::string &) -> operation_result override
        {
            return operation_result::OK;
        }

    private:
        /**
         * @brief guards the socket states.
         */
        std::mutex m_mutex;

        /**
         * @brief the socket states, true for on.
         */
        std::vector<bool> m_states = std::vector<bool>(4, false);

        /**
         * @brief the number of readings.
         */
        std::atomic_int m_reads = 0;
    };

    /**
     * @brief a strip whose info() throws std::bad_alloc while throw_on_info is set.
     */
    class throwing_strip : public scripted_strip
    {
    public:
        using scripted_strip::scripted_strip;

        /**
         * @brief while set, info() throws std::bad_alloc.
         */
        std::atomic_bool throw_on_info = false;

        /**
         * @brief takes a snapshot of the strip, or throws while throw_on_info is set.
         * @return the strip's identity, connection state and settings.
         */
        [[nodiscard]] auto info() const -> sokketter::power_strip_info override
        {
            if (throw_on_info)
            {
                throw std::bad_alloc();
            }

            return scripted_strip::info();
        }
    };

    /**
     * @brief a connection that runs a function when it is destroyed, i.e. when it closes.
     */
    class watched_communication : public kommpot::device_communication
    {
    public:
        /**
         * @brief creates a connection that does nothing.
         * @param on_destroy runs in the destructor; may be empty.
         */
        explicit watched_communication(std::function<void()> on_destroy)
            : kommpot::device_communication(kommpot::usb_device_identification{})
            , m_on_destroy(std::move(on_destroy))
        {}

        /**
         * @brief runs the function given at construction.
         */
        ~watched_communication() override
        {
            if (m_on_destroy)
            {
                m_on_destroy();
            }
        }

        /**
         * @brief not copyable, like every connection.
         */
        watched_communication(const watched_communication &) = delete;

        /**
         * @brief not copyable, like every connection.
         */
        auto operator=(const watched_communication &) -> watched_communication & = delete;

        /**
         * @brief pretends to open.
         * @return true.
         */
        auto open() -> bool override
        {
            return true;
        }

        /**
         * @brief tells whether the connection is open.
         * @return false.
         */
        auto is_open() -> bool override
        {
            return false;
        }

        /**
         * @brief does nothing.
         */
        void close() override {}

        /**
         * @brief the connection's endpoints.
         * @return an empty list.
         */
        auto endpoints() -> std::vector<kommpot::endpoint_information> override
        {
            return {};
        }

        /**
         * @brief fails every reading.
         * @return false.
         */
        auto read(const kommpot::transfer_configuration &, void *, size_t) -> bool override
        {
            return false;
        }

        /**
         * @brief fails every writing.
         * @return false.
         */
        auto write(const kommpot::transfer_configuration &, void *, size_t) -> bool override
        {
            return false;
        }

        /**
         * @brief describes an error code.
         * @return an empty text.
         */
        auto get_error_string(const uint32_t &) const -> std::string override
        {
            return "";
        }

        /**
         * @brief the operating system's handle.
         * @return nullptr.
         */
        auto native_handle() const -> void * override
        {
            return nullptr;
        }

    private:
        /**
         * @brief runs in the destructor.
         */
        std::function<void()> m_on_destroy;
    };

    /**
     * @brief checks, while a connection closes, that another thread is not kept waiting.
     */
    class close_watch
    {
    public:
        /**
         * @brief joins the checking thread.
         */
        ~close_watch()
        {
            if (m_reader.joinable())
            {
                m_reader.join();
            }
        }

        /**
         * @brief creates a connection whose close runs the check.
         * @param check what the other thread does; it must not wait for the closing thread.
         * @return the connection.
         */
        auto connection(std::function<void()> check)
            -> std::shared_ptr<kommpot::device_communication>
        {
            return std::make_shared<watched_communication>([this, check = std::move(check)]() {
                m_reader = std::thread([this, check]() {
                    check();
                    m_done.raise();
                });
                m_was_free = m_done.wait(2s);
            });
        }

        /**
         * @brief whether the check finished while the connection was still closing.
         * @return true if the other thread was not kept waiting.
         */
        [[nodiscard]] auto was_free() const -> bool
        {
            return m_was_free;
        }

    private:
        /**
         * @brief the other thread.
         */
        std::thread m_reader;

        /**
         * @brief raised when the check finished.
         */
        test_support::signal m_done;

        /**
         * @brief true if the check finished while the connection was closing.
         */
        bool m_was_free = false;
    };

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
     * @brief an open registry, an enumerator and one simulated LAN strip, with no core around
     * them.
     */
    class search_concurrency_test : public ::testing::Test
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
         * @brief runs the searches.
         */
        device_enumerator enumerator{search, registry};

        /**
         * @brief opens the registry and adds the simulated LAN strip.
         */
        auto SetUp() -> void override
        {
            ASSERT_TRUE(registry.open());
            search.lan_hosts.push_back(std::make_shared<fakes::lan_host>());
        }

        /**
         * @brief ends the searches, then closes the registry.
         */
        auto TearDown() -> void override
        {
            search.hold_network(false);
            search.hold_blocking(false);
            enumerator.stop();
            search.stop();
            registry.close();
        }
    };

    /**
     * @brief a registry holding one scripted strip, which saves through the registry.
     */
    class registry_concurrency_test : public ::testing::Test
    {
    protected:
        /**
         * @brief the test's own storage folder.
         */
        test_support::storage_folder storage;

        /**
         * @brief the registry under test.
         */
        device_registry registry;

        /**
         * @brief the strip in the registry.
         */
        std::shared_ptr<scripted_strip> strip;

        /**
         * @brief opens the registry and adds the strip with the identity "X".
         */
        auto SetUp() -> void override
        {
            ASSERT_TRUE(registry.open());

            strip = std::make_shared<scripted_strip>(registry.persist());
            stored_power_strip record;
            record.id = "X";
            record.settings.sockets.resize(4);
            strip->restore(record);

            (void)registry.integrate({strip}, sokketter::device_filter{}, {"X"}, true);
        }

        /**
         * @brief closes the registry.
         */
        auto TearDown() -> void override
        {
            registry.close();
        }
    };
} // namespace

/**
 * @brief the second toggle reads the state only after the first one switched it (finding 1).
 */
TEST(concurrency_test, two_toggles_at_once_switch_the_socket_twice)
{
    scripted_strip strip;
    strip.hold_first_read = true;

    std::thread first([&strip]() { EXPECT_EQ(strip.toggle(0), operation_result::OK); });
    ASSERT_TRUE(strip.first_read_started.wait());

    std::thread second([&strip]() { EXPECT_EQ(strip.toggle(0), operation_result::OK); });

    /**
     * @brief without the lock the second toggle reads the old state now; with it, it waits.
     */
    (void)strip.second_read_started.wait(300ms);
    strip.release.raise();

    first.join();
    second.join();

    EXPECT_EQ(strip.writes, 2);
    EXPECT_FALSE(strip.is_on(0));
}

/**
 * @brief a socket operation waits for a toggle of the same strip to end (finding 1).
 */
TEST(concurrency_test, switching_waits_for_a_running_toggle)
{
    scripted_strip strip;
    strip.hold_first_read = true;

    std::thread toggling([&strip]() { EXPECT_EQ(strip.toggle(0), operation_result::OK); });
    ASSERT_TRUE(strip.first_read_started.wait());

    std::thread switching([&strip]() { EXPECT_EQ(strip.power(0, false), operation_result::OK); });
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(strip.writes, 0);

    strip.release.raise();
    toggling.join();
    switching.join();

    /**
     * @brief the toggle switched on, then the switching off came after it.
     */
    EXPECT_EQ(strip.writes, 2);
    EXPECT_FALSE(strip.is_on(0));
}

/**
 * @brief a detached connection closes after the strip's lock is released (finding 2).
 */
TEST(concurrency_test, a_detached_connection_closes_outside_the_strip_lock)
{
    scripted_strip strip;
    close_watch watch;
    ASSERT_TRUE(strip.initialize(watch.connection([&strip]() { (void)strip.info(); })));

    (void)strip.detach();

    EXPECT_TRUE(watch.was_free());
    EXPECT_FALSE(strip.is_connected());
}

/**
 * @brief a connection replaced by a new one closes after the strip's lock is released
 * (finding 2).
 */
TEST(concurrency_test, a_replaced_connection_closes_outside_the_strip_lock)
{
    scripted_strip strip;
    close_watch watch;
    ASSERT_TRUE(strip.initialize(watch.connection([&strip]() { (void)strip.info(); })));

    ASSERT_TRUE(strip.initialize(std::make_shared<watched_communication>(nullptr)));

    EXPECT_TRUE(watch.was_free());
    EXPECT_TRUE(strip.is_connected());
}

/**
 * @brief a sort that throws while reading a name leaves every strip in the registry (SORT-1).
 */
TEST_F(registry_concurrency_test, a_sort_that_throws_keeps_every_strip)
{
    auto thrower = std::make_shared<throwing_strip>(registry.persist());
    stored_power_strip record;
    record.id = "Y";
    record.settings.name = "ZZZ, sorted after X";
    record.settings.sockets.resize(4);
    thrower->restore(record);
    (void)registry.integrate({thrower}, sokketter::device_filter{}, {"X", "Y"}, false);

    /**
     * X sorts before Y, so its name is read first: a sort that moved strips out of the list
     * before reading every name would leave X's entry empty when Y's name throws.
     */
    ASSERT_EQ(registry.snapshot().front(), strip);
    thrower->throw_on_info = true;
    EXPECT_THROW((void)registry.integrate({}, sokketter::device_filter{}, {"X", "Y"}, false),
        std::bad_alloc);
    thrower->throw_on_info = false;

    const auto strips = registry.snapshot();
    ASSERT_EQ(strips.size(), 2U);
    for (const auto &item : strips)
    {
        ASSERT_NE(item, nullptr);
    }
    EXPECT_EQ(registry.find("X"), strip);
    EXPECT_EQ(registry.find("Y"), thrower);
}

/**
 * @brief the connection of a strip that did not answer closes after the registry's lock is
 * released (finding 2).
 */
TEST_F(registry_concurrency_test, a_strip_detached_by_a_search_closes_outside_the_registry_lock)
{
    close_watch watch;
    ASSERT_TRUE(strip->initialize(watch.connection([this]() { (void)registry.find("X"); })));

    const auto result = registry.detach_missing(sokketter::device_filter{}, {});

    EXPECT_TRUE(result.has_detached);
    EXPECT_TRUE(watch.was_free());
}

/**
 * @brief a blocking search waits for a running background search (finding 3).
 */
TEST_F(search_concurrency_test, a_blocking_search_waits_for_a_background_search)
{
    search.hold_network(true);

    test_support::signal completed;
    enumerator.start(ethernet_only(), nullptr, [&completed](sokketter::enumeration_status status) {
        if (status == sokketter::enumeration_status::COMPLETED)
        {
            completed.raise();
        }
    });
    ASSERT_TRUE(search.wait_for_network_searches(1));

    const int finds_before = search.find_calls;
    std::thread blocking([this]() { (void)enumerator.run(ethernet_only()); });

    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(search.find_calls, finds_before);

    search.hold_network(false);
    blocking.join();

    EXPECT_TRUE(completed.wait());
    EXPECT_GT(search.find_calls, finds_before + 1);
}

/**
 * @brief a background search requested during a blocking one runs after it (finding 3).
 */
TEST_F(search_concurrency_test, a_background_search_requested_during_a_blocking_one_runs_after_it)
{
    search.hold_blocking(true);
    std::thread blocking([this]() { (void)enumerator.run(ethernet_only()); });
    while (search.blocking_waiting == 0)
    {
        std::this_thread::sleep_for(1ms);
    }
    const int finds_before = search.find_calls;

    test_support::signal completed;
    enumerator.start(ethernet_only(), nullptr, [&completed](sokketter::enumeration_status status) {
        if (status == sokketter::enumeration_status::COMPLETED)
        {
            completed.raise();
        }
    });

    /**
     * @brief the background search must not even enter the search layer: the fake's hold would
     * catch it there too, before it is counted as a network search.
     */
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(search.find_calls, finds_before);
    EXPECT_EQ(search.blocking_waiting, 1);

    search.hold_blocking(false);
    blocking.join();

    /**
     * @brief the blocking search's own network search, then the background one.
     */
    EXPECT_TRUE(completed.wait());
    EXPECT_EQ(search.network_searches, 2);
}

/**
 * @brief a search callback that asks for a blocking search gets the known strips instead of
 * waiting forever for the search that runs it (finding 3).
 */
TEST_F(search_concurrency_test, a_blocking_search_from_a_search_callback_does_not_wait)
{
    test_support::signal completed;
    std::atomic_bool called = false;

    enumerator.start(
        ethernet_only(),
        [this, &called](std::vector<std::shared_ptr<sokketter::power_strip>> &) {
            if (!called.exchange(true))
            {
                (void)enumerator.run(ethernet_only());
            }
        },
        [&completed](sokketter::enumeration_status status) {
            if (status == sokketter::enumeration_status::COMPLETED)
            {
                completed.raise();
            }
        });

    EXPECT_TRUE(completed.wait());
    EXPECT_TRUE(called);
}

/**
 * @brief saves from several threads leave the file with the latest settings (finding 4).
 */
TEST_F(registry_concurrency_test, concurrent_saves_leave_the_latest_settings)
{
    auto rename = [this](const std::string &prefix) {
        for (int index = 0; index < 20; ++index)
        {
            auto settings = strip->info().settings;
            settings.name = prefix + std::to_string(index);
            EXPECT_EQ(strip->apply(settings), operation_result::OK);
        }
    };

    std::thread first(rename, "a");
    std::thread second(rename, "b");
    first.join();
    second.join();

    const auto stored = storage.read_database();
    ASSERT_EQ(stored.size(), 1u);
    EXPECT_EQ(stored[0].value("name", ""), strip->info().settings.name);
}

/**
 * @brief a lookup does not wait for devices.json to be written (finding 4).
 */
TEST_F(registry_concurrency_test, a_lookup_does_not_wait_for_the_file)
{
#ifdef _WIN32
    /**
     * @brief Windows retries renaming over a file another handle keeps open for about a second,
     * which makes the write slow enough to measure.
     */
    std::ifstream holder(storage.database_path());
    ASSERT_TRUE(holder.is_open());

    std::thread saving([this]() { (void)registry.save(); });
    std::this_thread::sleep_for(100ms);

    const auto start = std::chrono::steady_clock::now();
    EXPECT_NE(registry.find("X"), nullptr);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 300ms);

    saving.join();
    holder.close();
#else
    GTEST_SKIP() << "only Windows keeps a write waiting long enough to measure";
#endif
}

/**
 * @brief a strip forgotten while its change is being saved reports FORGOTTEN, not OK, for a
 * change the saved list no longer holds (second board, M4).
 */
TEST_F(registry_concurrency_test, a_strip_forgotten_during_its_save_reports_forgotten)
{
    std::shared_ptr<scripted_strip> racing;
    racing = std::make_shared<scripted_strip>([this, &racing]() {
        /**
         * @brief forget() runs between the strip's change and the registry's copy of the list.
         */
        (void)registry.forget(racing);
        return registry.save();
    });
    stored_power_strip record;
    record.id = "Y";
    record.settings.sockets.resize(4);
    racing->restore(record);
    (void)registry.integrate({racing}, sokketter::device_filter{}, {"Y"}, true);

    auto settings = racing->info().settings;
    settings.name = "Lost";
    EXPECT_EQ(racing->apply(settings), operation_result::FORGOTTEN);

    for (const auto &stored : storage.read_database())
    {
        EXPECT_NE(stored.value("id", ""), "Y");
    }
}

/**
 * @brief a strip retired while a search attaches it never ends up connected (second board, M4).
 */
TEST(concurrency_test, a_strip_retired_while_it_is_attached_stays_detached)
{
    for (int round = 0; round < 2000; ++round)
    {
        scripted_strip strip;
        test_support::signal go;

        std::thread attach([&strip, &go]() {
            go.wait();
            (void)strip.initialize(std::make_shared<watched_communication>(nullptr));
        });
        std::thread retire([&strip, &go]() {
            go.wait();
            (void)strip.retire();
        });

        go.raise();
        attach.join();
        retire.join();

        ASSERT_FALSE(strip.is_connected()) << "round " << round;
    }
}
