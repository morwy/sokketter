/**
 * @brief the device search rules and the device database, through a core that searches simulated
 * strips instead of using kommpot.
 */
#include "fakes.h"
#include "test_support.h"

#include <libsokketter.h>
#include <sokketter_core.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <thread>

namespace {
    /**
     * @brief the core under test never asks GitHub.
     * @return an empty text, as for a failed request.
     */
    auto no_update_fetch() -> std::string
    {
        return "";
    }

    /**
     * @brief the MAC address of the default simulated LAN strip.
     */
    constexpr auto LAN_ID = "88:B6:27:00:00:01";

    /**
     * @brief the MAC address of a second simulated LAN strip.
     */
    constexpr auto OTHER_LAN_ID = "88:B6:27:00:00:02";

    /**
     * @brief the serial number of the default simulated USB strip.
     */
    constexpr auto USB_ID = "01:01:4f:c9:24";

    /**
     * @brief a filter for USB strips only.
     * @return the filter.
     */
    auto usb_only() -> sokketter::device_filter
    {
        sokketter::device_filter filter;
        filter.ethernet = false;
        return filter;
    }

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
     * @brief a filter that includes no bus.
     * @return the filter.
     */
    auto nothing() -> sokketter::device_filter
    {
        sokketter::device_filter filter;
        filter.usb = false;
        filter.ethernet = false;
        return filter;
    }

    /**
     * @brief the identities of a list of strips, for comparing lists.
     * @param strips the strips.
     * @return their identities, sorted; "<null>" for a null pointer.
     */
    auto ids_of(const std::vector<std::shared_ptr<sokketter::power_strip>> &strips)
        -> std::vector<std::string>
    {
        std::vector<std::string> ids;
        for (const auto &strip : strips)
        {
            ids.push_back(strip ? strip->info().id : "<null>");
        }
        std::sort(ids.begin(), ids.end());
        return ids;
    }

    /**
     * @brief results of one asynchronous search request.
     */
    struct search_run
    {
        /**
         * @brief raised when the search reports COMPLETED.
         */
        test_support::signal completed;

        /**
         * @brief guards deliveries and statuses.
         */
        std::mutex mutex;

        /**
         * @brief every list the device callback received, in order.
         */
        std::vector<std::vector<std::shared_ptr<sokketter::power_strip>>> deliveries;

        /**
         * @brief every status the status callback received, in order.
         */
        std::vector<sokketter::enumeration_status> statuses;

        /**
         * @brief a device callback that records each list.
         * @return the callback; this run must outlive it.
         */
        auto device_cb() -> sokketter::device_callback
        {
            return [this](std::vector<std::shared_ptr<sokketter::power_strip>> &strips) {
                const std::lock_guard<std::mutex> lock(mutex);
                deliveries.push_back(strips);
            };
        }

        /**
         * @brief a status callback that records each status and raises completed at the end.
         * @return the callback; this run must outlive it.
         */
        auto status_cb() -> sokketter::status_callback
        {
            return [this](sokketter::enumeration_status status) {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    statuses.push_back(status);
                }
                if (status == sokketter::enumeration_status::COMPLETED)
                {
                    completed.raise();
                }
            };
        }

        /**
         * @brief the latest list the device callback received.
         * @return the list, or an empty one if none arrived.
         */
        auto last_delivery() -> std::vector<std::shared_ptr<sokketter::power_strip>>
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return deliveries.empty() ? std::vector<std::shared_ptr<sokketter::power_strip>>{}
                                      : deliveries.back();
        }

        /**
         * @brief the number of statuses received.
         * @return the number.
         */
        auto status_count() -> size_t
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return statuses.size();
        }
    };

    /**
     * @brief a core of its own per test, searching simulated strips, with an empty storage
     * folder.
     */
    class core_test : public ::testing::Test
    {
    protected:
        /**
         * @brief the test's own storage folder.
         */
        test_support::storage_folder storage;

        /**
         * @brief the simulated strips the core finds.
         */
        fakes::search search;

        /**
         * @brief the core under test, or nullptr while stopped.
         */
        std::unique_ptr<sokketter_core> core;

        /**
         * @brief creates and initializes a core; fails the test if initializing fails.
         */
        auto start_core() -> void
        {
            core = std::make_unique<sokketter_core>(search, no_update_fetch);
            ASSERT_TRUE(core->initialize());
        }

        /**
         * @brief deinitializes and destroys the core, if one runs.
         */
        auto stop_core() -> void
        {
            if (core)
            {
                core->deinitialize();
                core.reset();
            }
        }

        /**
         * @brief starts a new core, as a new session of an application would.
         */
        auto restart_core() -> void
        {
            stop_core();
            start_core();
        }

        /**
         * @brief stops the core before the storage folder is removed.
         */
        auto TearDown() -> void override
        {
            stop_core();
        }

        /**
         * @brief adds a simulated LAN strip.
         * @param mac its MAC address.
         * @param address its IP address.
         * @return the strip, to change its behavior.
         */
        auto add_lan(const std::string &mac, const std::string &address)
            -> std::shared_ptr<fakes::lan_host>
        {
            auto host = std::make_shared<fakes::lan_host>();
            host->mac = mac;
            host->address = address;
            search.lan_hosts.push_back(host);
            return host;
        }

        /**
         * @brief adds a simulated USB strip with the default serial number.
         * @return the strip, to change its behavior.
         */
        auto add_usb() -> std::shared_ptr<fakes::usb_host>
        {
            auto host = std::make_shared<fakes::usb_host>();
            search.usb_hosts.push_back(host);
            return host;
        }

        /**
         * @brief reads one strip's entry from devices.json.
         * @param id the strip's identity.
         * @return the entry, or null JSON if there is none.
         */
        auto stored_entry(const std::string &id) -> nlohmann::json
        {
            for (const auto &entry : storage.read_database())
            {
                if (entry.is_object() && entry.value("id", "") == id)
                {
                    return entry;
                }
            }
            return nlohmann::json();
        }
    };
} // namespace

TEST_F(core_test, a_new_strip_is_listed_and_stored_with_the_default_name)
{
    add_usb();
    start_core();

    const auto strips = core->enumerator().run({});

    ASSERT_EQ(ids_of(strips), (std::vector<std::string>{USB_ID}));
    EXPECT_EQ(strips[0]->info().settings.name, "Unnamed power strip");
    EXPECT_EQ(stored_entry(USB_ID).value("name", ""), "Unnamed power strip");
    EXPECT_EQ(stored_entry(USB_ID).value("type", ""), "ENERGENIE-EG-PMS2");
}

TEST_F(core_test, the_database_survives_a_restart)
{
    add_usb();
    add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run({});

    auto lan = core->registry().find(LAN_ID);
    ASSERT_NE(lan, nullptr);
    ASSERT_EQ(lan->log_in("secret"), sokketter::operation_result::OK);
    auto settings = lan->info().settings;
    settings.name = "Desk";
    settings.sockets[2] = {"Lamp", "left", 1500};
    ASSERT_EQ(lan->apply(settings), sokketter::operation_result::OK);

    search.lan_hosts.clear();
    search.usb_hosts.clear();
    restart_core();

    auto restored = core->registry().find(LAN_ID);
    ASSERT_NE(restored, nullptr);
    EXPECT_FALSE(restored->is_connected());
    EXPECT_EQ(restored->info().settings.name, "Desk");
    EXPECT_EQ(restored->address(), "192.168.1.20");
    EXPECT_EQ(restored->record().password, "secret");
    EXPECT_EQ(
        restored->info().authentication, sokketter::power_strip_authentication_type::PASSWORD_ONLY);
    ASSERT_EQ(restored->info().settings.sockets.size(), 4u);
    EXPECT_EQ(restored->info().settings.sockets[2].name, "Lamp");
    EXPECT_EQ(restored->info().settings.sockets[2].description, "left");
    EXPECT_EQ(restored->info().settings.sockets[2].configurable_reset_msec, 1500u);
    EXPECT_NE(core->registry().find(USB_ID), nullptr);
}

TEST_F(core_test, old_files_without_address_and_authentication_type_load)
{
    storage.write_database(R"([
        {"type": "ENERGENIE-EG-PMXX-LAN", "id": "88:B6:27:00:00:01", "name": "Old LAN",
         "description": "", "authentication-password": "",
         "sockets": [{"name": "a"}, {"name": "b"}, {"name": "c"}, {"name": "d"}]},
        {"type": "GEMBIRD-SIS-PM", "id": "aa:bb", "description": "",
         "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]}
    ])");
    start_core();

    auto lan = core->registry().find(LAN_ID);
    ASSERT_NE(lan, nullptr);
    EXPECT_EQ(lan->info().settings.name, "Old LAN");
    EXPECT_EQ(lan->address(), "");
    EXPECT_EQ(
        lan->info().authentication, sokketter::power_strip_authentication_type::PASSWORD_ONLY);
    EXPECT_EQ(lan->info().settings.sockets[3].name, "d");

    auto usb = core->registry().find("aa:bb");
    ASSERT_NE(usb, nullptr);
    /**
     * @brief a missing name loads as an empty text, not as the default name.
     */
    EXPECT_EQ(usb->info().settings.name, "");
    EXPECT_EQ(usb->info().authentication, sokketter::power_strip_authentication_type::NONE);
    EXPECT_EQ(usb->model().storage_key, "GEMBIRD-SIS-PM");
}

TEST_F(core_test, a_stored_lan_strip_is_reattached_at_its_last_known_address)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run(ethernet_only());

    restart_core();

    /**
     * @brief only the probe of the last known address can find it now.
     */
    host->hidden_from_search = true;

    const auto strips = core->enumerator().run(ethernet_only());

    ASSERT_EQ(ids_of(strips), (std::vector<std::string>{LAN_ID}));
    EXPECT_TRUE(core->registry().find(LAN_ID)->is_connected());
}

TEST_F(core_test, a_foreign_host_at_the_last_known_address_is_not_taken_for_the_stored_strip)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run(ethernet_only());
    auto settings = core->registry().find(LAN_ID)->info().settings;
    settings.name = "Desk";
    ASSERT_EQ(core->registry().find(LAN_ID)->apply(settings), sokketter::operation_result::OK);
    restart_core();

    /**
     * @brief the stored strip moved, another strip now answers at its old address.
     */
    host->set_address("192.168.1.30");
    add_lan(OTHER_LAN_ID, "192.168.1.20");

    const auto strips = core->enumerator().run(ethernet_only());

    ASSERT_EQ(ids_of(strips), (std::vector<std::string>{LAN_ID, OTHER_LAN_ID}));
    EXPECT_EQ(core->registry().find(LAN_ID)->address(), "192.168.1.30");
    EXPECT_EQ(core->registry().find(OTHER_LAN_ID)->address(), "192.168.1.20");
    EXPECT_TRUE(core->registry().find(LAN_ID)->is_connected());

    /**
     * @brief the stored settings stay with the strip they belong to.
     */
    EXPECT_EQ(core->registry().find(LAN_ID)->info().settings.name, "Desk");
    EXPECT_EQ(core->registry().find(OTHER_LAN_ID)->info().settings.name, "Unnamed power strip");
}

TEST_F(core_test, a_moved_strip_gets_its_new_address_stored)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run(ethernet_only());

    host->set_address("192.168.1.40");
    core->enumerator().run(ethernet_only());

    EXPECT_EQ(core->registry().find(LAN_ID)->address(), "192.168.1.40");
    EXPECT_EQ(stored_entry(LAN_ID).value("address", ""), "192.168.1.40");
}

TEST_F(core_test, a_strip_that_stops_answering_is_detached_but_kept)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    auto usb = add_usb();
    start_core();
    core->enumerator().run({});
    ASSERT_TRUE(core->registry().find(LAN_ID)->is_connected());
    ASSERT_TRUE(core->registry().find(USB_ID)->is_connected());

    host->present = false;
    usb->present = false;
    const auto strips = core->enumerator().run({});

    EXPECT_EQ(ids_of(strips), (std::vector<std::string>{USB_ID, LAN_ID}));
    EXPECT_FALSE(core->registry().find(LAN_ID)->is_connected());
    EXPECT_FALSE(core->registry().find(USB_ID)->is_connected());
    EXPECT_EQ(core->registry().find(LAN_ID)->address(), "192.168.1.20");

    host->present = true;
    core->enumerator().run({});
    EXPECT_TRUE(core->registry().find(LAN_ID)->is_connected());
}

TEST_F(core_test, a_partial_search_does_not_detach_the_other_bus)
{
    add_lan(LAN_ID, "192.168.1.20");
    add_usb();
    start_core();
    core->enumerator().run({});

    core->enumerator().run(usb_only());

    EXPECT_TRUE(core->registry().find(LAN_ID)->is_connected());
    EXPECT_TRUE(core->registry().find(USB_ID)->is_connected());
}

TEST_F(core_test, a_background_search_detaches_strips_of_an_excluded_bus)
{
    add_lan(LAN_ID, "192.168.1.20");
    add_usb();
    start_core();
    core->enumerator().run({});

    search_run run;
    core->enumerator().start(usb_only(), run.device_cb(), run.status_cb());
    ASSERT_TRUE(run.completed.wait());

    EXPECT_FALSE(core->registry().find(LAN_ID)->is_connected());
    EXPECT_TRUE(core->registry().find(USB_ID)->is_connected());
    EXPECT_EQ(ids_of(run.last_delivery()), (std::vector<std::string>{USB_ID, LAN_ID}));
}

TEST_F(core_test, a_background_search_with_both_buses_off_still_reports)
{
    add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run({});
    const int finds_before = search.find_calls;

    search_run run;
    core->enumerator().start(nothing(), run.device_cb(), run.status_cb());
    ASSERT_TRUE(run.completed.wait());

    EXPECT_EQ(ids_of(run.last_delivery()), (std::vector<std::string>{LAN_ID}));
    EXPECT_FALSE(core->registry().find(LAN_ID)->is_connected());
    EXPECT_EQ(search.find_calls, finds_before);
}

TEST_F(core_test, a_background_search_reports_its_progress)
{
    add_lan(LAN_ID, "192.168.1.20");
    add_usb();
    start_core();

    search_run run;
    core->enumerator().start({}, run.device_cb(), run.status_cb());
    ASSERT_TRUE(run.completed.wait());

    const std::lock_guard<std::mutex> lock(run.mutex);
    ASSERT_GE(run.statuses.size(), 3u);
    EXPECT_EQ(run.statuses.front(), sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
    EXPECT_NE(std::find(run.statuses.begin(), run.statuses.end(),
                  sokketter::enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES),
        run.statuses.end());
    EXPECT_EQ(run.statuses.back(), sokketter::enumeration_status::COMPLETED);
    EXPECT_EQ(ids_of(run.deliveries.back()), (std::vector<std::string>{USB_ID, LAN_ID}));
}

TEST_F(core_test, the_latest_waiting_request_wins)
{
    add_lan(LAN_ID, "192.168.1.20");
    start_core();

    search.hold_network(true);

    search_run first;
    search_run skipped;
    search_run latest;
    core->enumerator().start(ethernet_only(), first.device_cb(), first.status_cb());
    ASSERT_TRUE(search.wait_for_network_searches(1));

    core->enumerator().start(ethernet_only(), skipped.device_cb(), skipped.status_cb());
    core->enumerator().start(ethernet_only(), latest.device_cb(), latest.status_cb());

    search.hold_network(false);

    ASSERT_TRUE(first.completed.wait());
    ASSERT_TRUE(latest.completed.wait());
    EXPECT_EQ(skipped.status_count(), 0u);
    EXPECT_EQ(search.network_searches, 2);
}

TEST_F(core_test, a_search_still_running_at_shutdown_changes_nothing)
{
    start_core();
    add_lan(LAN_ID, "192.168.1.20");
    search.hold_network(true);

    search_run run;
    core->enumerator().start(ethernet_only(), run.device_cb(), run.status_cb());
    ASSERT_TRUE(search.wait_for_network_searches(1));

    /**
     * @brief shutdown waits for the running search, then drops its result instead of handing it
     * to a registry that is being closed. The strip is found again by the next session's search.
     */
    std::thread stopping([this]() { stop_core(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    search.hold_network(false);
    stopping.join();

    EXPECT_TRUE(stored_entry(LAN_ID).is_null());
}

TEST_F(core_test, a_forgotten_strip_is_removed_from_the_file)
{
    add_usb();
    add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run({});

    auto lan = core->registry().find(LAN_ID);
    core->registry().forget(lan);

    EXPECT_EQ(core->registry().find(LAN_ID), nullptr);
    EXPECT_TRUE(stored_entry(LAN_ID).is_null());
    EXPECT_FALSE(stored_entry(USB_ID).is_null());
}

namespace {
    /**
     * @brief the copies of a damaged devices.json kept next to it.
     * @param database the path of devices.json.
     * @return the content of each copy.
     */
    auto corrupt_copies(const std::filesystem::path &database) -> std::vector<std::string>
    {
        std::vector<std::string> copies;
        for (const auto &entry : std::filesystem::directory_iterator(database.parent_path()))
        {
            const auto name = entry.path().filename().string();
            if (name.rfind(database.filename().string() + ".corrupt-", 0) == 0)
            {
                std::ifstream file(entry.path(), std::ios::binary);
                copies.emplace_back(
                    std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
        }
        return copies;
    }
} // namespace

TEST_F(core_test, a_file_that_cannot_be_parsed_is_left_as_it_is)
{
    const std::string content = "[{ \"type\": \"GEMBIRD-SIS-PM\", \"id\": \"aa:bb\", \"na";
    storage.write_database(content);
    start_core();

    add_usb();
    EXPECT_EQ(core->enumerator().run(usb_only()).size(), 1u);
    EXPECT_FALSE(core->deinitialize());
    core.reset();

    std::ifstream file(storage.database_path(), std::ios::binary);
    const std::string stored(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_EQ(stored, content);
    EXPECT_TRUE(corrupt_copies(storage.database_path()).empty());
}

TEST_F(core_test, a_file_without_data_is_replaced)
{
    for (const auto &content : {std::string(), std::string("  \r\n"), std::string(64, '\0')})
    {
        storage.write_database(content);
        start_core();

        add_usb();
        EXPECT_EQ(core->enumerator().run(usb_only()).size(), 1u);
        stop_core();

        EXPECT_EQ(storage.read_database().size(), 1u);
        EXPECT_TRUE(corrupt_copies(storage.database_path()).empty());
        storage.write_database("[]");
        search.usb_hosts.clear();
    }
}

TEST_F(core_test, an_unreadable_entry_is_copied_only_once)
{
    const std::string content =
        R"([{"type": "GEMBIRD-SIS-PM", "id": "cc:dd", "name": 5, "description": "",)"
        R"( "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]}])";

    storage.write_database(content);
    for (int start = 0; start < 3; ++start)
    {
        start_core();
        stop_core();
    }

    const auto copies = corrupt_copies(storage.database_path());
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_EQ(copies[0], content);
}

TEST_F(core_test, an_unreadable_entry_drops_only_itself)
{
    const std::string content =
        R"([{"type": "GEMBIRD-SIS-PM", "id": "aa:bb", "name": "Kept", "description": "",)"
        R"( "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]},)"
        R"( {"type": "GEMBIRD-SIS-PM", "id": "cc:dd", "name": 5, "description": "",)"
        R"( "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]}])";
    storage.write_database(content);
    start_core();

    const auto strips = core->registry().snapshot();
    ASSERT_EQ(strips.size(), 1u);
    EXPECT_EQ(strips[0]->id(), "aa:bb");
    EXPECT_TRUE(core->registry().save());
    stop_core();

    const auto copies = corrupt_copies(storage.database_path());
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_EQ(copies[0], content);

    const auto stored = storage.read_database();
    ASSERT_EQ(stored.size(), 1u);
    EXPECT_EQ(stored[0].value("name", ""), "Kept");
}

TEST_F(core_test, a_session_without_changes_leaves_the_file_as_it_is)
{
    const std::string content =
        R"([{"type": "GEMBIRD-SIS-PM", "id": "aa:bb", "name": "Kept", "description": "",)"
        R"( "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}],)"
        R"( "unknown-field": 1}, {"type": "NO-SUCH-MODEL", "id": "cc:dd"}])";
    storage.write_database(content);
    start_core();
    EXPECT_TRUE(core->deinitialize());
    core.reset();

    std::ifstream file(storage.database_path(), std::ios::binary);
    const std::string stored(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_EQ(stored, content);
}

TEST_F(core_test, a_readable_file_is_not_copied)
{
    storage.write_database("[]");
    start_core();
    stop_core();

    EXPECT_TRUE(corrupt_copies(storage.database_path()).empty());
}

TEST_F(core_test, a_failed_start_leaves_the_file_alone)
{
    const std::string content =
        R"([{"type": "GEMBIRD-SIS-PM", "id": "aa:bb", "name": "Kept", "description": "",)"
        R"( "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]}])";
    storage.write_database(content);
    const auto before = storage.read_database();

    search.start_result = false;
    core = std::make_unique<sokketter_core>(search, no_update_fetch);
    EXPECT_FALSE(core->initialize());
    core->registry().save();
    stop_core();

    EXPECT_EQ(storage.read_database(), before);
}

TEST_F(core_test, a_forgotten_strip_reports_forgotten_and_saves_nothing)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());

    std::shared_ptr<sokketter::power_strip> strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);
    ASSERT_TRUE(core->registry().forget(strip));

    auto settings = strip->info().settings;
    settings.name = "Renamed after forgetting";
    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::FORGOTTEN);
    EXPECT_EQ(strip->power(0, true), sokketter::operation_result::FORGOTTEN);
    EXPECT_EQ(strip->toggle(0), sokketter::operation_result::FORGOTTEN);
    EXPECT_EQ(strip->power_state(0).result, sokketter::operation_result::FORGOTTEN);
    EXPECT_EQ(strip->log_out(), sokketter::operation_result::FORGOTTEN);
    EXPECT_FALSE(strip->is_connected());
    EXPECT_TRUE(stored_entry(USB_ID).is_null());

    /**
     * @brief found again, the strip is a new object that works.
     */
    core->enumerator().run(usb_only());
    auto found_again = core->registry().find(USB_ID);
    ASSERT_NE(found_again, nullptr);
    EXPECT_NE(found_again.get(), strip.get());
    EXPECT_EQ(found_again->power(0, true), sokketter::operation_result::OK);
}

TEST_F(core_test, a_strip_kept_after_deinitialize_reports_forgotten)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());

    std::shared_ptr<sokketter::power_strip> strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);
    restart_core();

    auto settings = strip->info().settings;
    settings.name = "Renamed after closing";
    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::FORGOTTEN);
    EXPECT_FALSE(strip->is_connected());

    auto restored = core->registry().find(USB_ID);
    ASSERT_NE(restored, nullptr);
    EXPECT_NE(restored->info().settings.name, "Renamed after closing");
}

TEST_F(core_test, deinitialize_reports_a_session_whose_file_could_not_be_read)
{
    storage.write_database("[]");
    start_core();
    EXPECT_TRUE(core->deinitialize());

    /**
     * @brief a folder in place of devices.json can be neither read nor replaced.
     */
    std::filesystem::remove(storage.database_path());
    std::filesystem::create_directories(storage.database_path());
    ASSERT_TRUE(core->initialize());
    EXPECT_FALSE(core->deinitialize());
    std::filesystem::remove_all(storage.database_path());
}

TEST_F(core_test, a_socket_renamed_with_apply_is_saved_and_loaded)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());

    auto strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);
    auto settings = strip->info().settings;
    settings.sockets[1] = {"Fan", "desk", 2500};
    ASSERT_EQ(strip->apply(settings), sokketter::operation_result::OK);

    search.usb_hosts.clear();
    restart_core();

    auto restored = core->registry().find(USB_ID);
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->info().settings.sockets[1].name, "Fan");
    EXPECT_EQ(restored->info().settings.sockets[1].description, "desk");
    EXPECT_EQ(restored->info().settings.sockets[1].configurable_reset_msec, 2500u);
}

TEST_F(core_test, entries_of_unknown_type_and_empty_entries_are_skipped)
{
    storage.write_database(R"([
        null,
        {"type": "FUTURE-MODEL", "id": "ff:ff", "name": "New", "description": "",
         "sockets": [{"name": "a"}]},
        {"type": null, "id": "ee:ee", "name": "Old unknown", "description": "",
         "sockets": [{"name": "a"}]},
        {"type": "GEMBIRD-SIS-PM", "id": "aa:bb", "name": "Kept", "description": "",
         "sockets": [{"name": "x"}, {"name": "y"}, {"name": "z"}, {"name": "w"}]}
    ])");
    start_core();

    const auto strips = core->registry().snapshot();
    ASSERT_EQ(strips.size(), 1u);
    EXPECT_EQ(strips[0]->id(), "aa:bb");

    ASSERT_TRUE(core->registry().save());
    const auto stored = storage.read_database();
    ASSERT_EQ(stored.size(), 1u);
    EXPECT_EQ(stored[0].value("id", ""), "aa:bb");
}

TEST_F(core_test, a_name_that_is_not_text_keeps_the_previous_file)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());
    const auto before = storage.read_database();

    auto strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);
    auto settings = strip->info().settings;
    settings.name = "\xff\xfe";

    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::NOT_SAVED);
    EXPECT_EQ(storage.read_database(), before);

    settings.name = "Fixed";
    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::OK);
}

TEST_F(core_test, a_device_list_that_cannot_be_read_is_not_overwritten)
{
    /**
     * @brief a folder where the file should be cannot be read as a device list.
     */
    std::filesystem::create_directories(storage.database_path());
    {
        std::ofstream marker(storage.database_path() / "keep");
        marker << "keep";
    }

    add_usb();
    start_core();
    EXPECT_EQ(ids_of(core->enumerator().run(usb_only())), (std::vector<std::string>{USB_ID}));

    EXPECT_FALSE(core->registry().save());
    stop_core();

    EXPECT_TRUE(std::filesystem::is_directory(storage.database_path()));
    EXPECT_TRUE(std::filesystem::exists(storage.database_path() / "keep"));
}

TEST_F(core_test, a_rename_does_not_undo_an_address_the_search_just_stored)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run(ethernet_only());

    auto strip = core->registry().find(LAN_ID);
    ASSERT_NE(strip, nullptr);

    /**
     * @brief the edit page was opened before the search found the strip at a new address.
     */
    auto settings = strip->info().settings;

    host->set_address("192.168.1.40");
    core->enumerator().run(ethernet_only());

    settings.name = "Renamed";
    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::OK);

    EXPECT_EQ(strip->info().address, "192.168.1.40");
    EXPECT_EQ(strip->info().settings.name, "Renamed");
    EXPECT_EQ(stored_entry(LAN_ID).value("address", ""), "192.168.1.40");
    EXPECT_EQ(stored_entry(LAN_ID).value("name", ""), "Renamed");
}

TEST_F(core_test, renaming_while_a_search_stores_addresses_loses_nothing)
{
    auto host = add_lan(LAN_ID, "192.168.1.20");
    start_core();
    core->enumerator().run(ethernet_only());

    auto strip = core->registry().find(LAN_ID);
    ASSERT_NE(strip, nullptr);

    std::atomic_bool stop = false;
    std::thread searcher([&]() {
        for (int round = 0; !stop; ++round)
        {
            host->set_address("192.168.1." + std::to_string(30 + round % 2));
            core->enumerator().run(ethernet_only());
        }
    });

    for (int round = 0; round < 50; ++round)
    {
        auto settings = strip->info().settings;
        settings.name = "Name " + std::to_string(round);
        settings.sockets[0].name = "Socket " + std::to_string(round);
        EXPECT_EQ(strip->apply(settings), sokketter::operation_result::OK);
    }

    stop = true;
    searcher.join();
    core->enumerator().run(ethernet_only());

    const auto info = strip->info();
    EXPECT_EQ(info.settings.name, "Name 49");
    EXPECT_EQ(info.settings.sockets[0].name, "Socket 49");
    EXPECT_EQ(info.address, host->current_address());
    EXPECT_EQ(stored_entry(LAN_ID).value("name", ""), "Name 49");
    EXPECT_EQ(stored_entry(LAN_ID).value("address", ""), host->current_address());
}

TEST_F(core_test, apply_with_a_different_socket_count_changes_nothing)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());

    auto strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);
    const auto before = strip->info();
    const auto stored_before = storage.read_database();

    auto settings = before.settings;
    settings.name = "Changed";
    settings.sockets.pop_back();

    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::INVALID_SOCKET);
    EXPECT_EQ(strip->info().settings.name, before.settings.name);
    EXPECT_EQ(storage.read_database(), stored_before);
}

TEST_F(core_test, info_describes_the_strip)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());

    const auto info = core->registry().find(USB_ID)->info();
    EXPECT_EQ(info.id, USB_ID);
    EXPECT_EQ(info.model, "Energenie EG-PMS2");
    EXPECT_EQ(info.bus, sokketter::device_bus::USB);
    EXPECT_EQ(info.authentication, sokketter::power_strip_authentication_type::NONE);
    EXPECT_TRUE(info.has_valid_credentials);
    EXPECT_TRUE(info.is_connected);
    EXPECT_EQ(info.settings.sockets.size(), 4u);
}

TEST_F(core_test, apply_after_the_registry_closed_reports_forgotten)
{
    add_usb();
    start_core();
    core->enumerator().run(usb_only());
    auto strip = core->registry().find(USB_ID);
    ASSERT_NE(strip, nullptr);

    /**
     * @brief as the library's own core, this one outlives deinitialize().
     */
    core->deinitialize();

    auto settings = strip->info().settings;
    settings.name = "Too late";
    EXPECT_EQ(strip->apply(settings), sokketter::operation_result::FORGOTTEN);
    EXPECT_NE(strip->info().settings.name, "Too late");
}

TEST_F(core_test, a_blocking_search_returns_only_the_strips_the_filter_includes)
{
    add_lan(LAN_ID, "192.168.1.20");
    add_usb();
    start_core();
    EXPECT_EQ(ids_of(core->enumerator().run({})), (std::vector<std::string>{USB_ID, LAN_ID}));

    EXPECT_EQ(ids_of(core->enumerator().run(usb_only())), (std::vector<std::string>{USB_ID}));
    EXPECT_EQ(ids_of(core->enumerator().run(ethernet_only())), (std::vector<std::string>{LAN_ID}));
    EXPECT_TRUE(core->enumerator().run(nothing()).empty());

    /**
     * @brief the strips left out are still stored.
     */
    EXPECT_NE(core->registry().find(LAN_ID), nullptr);
    EXPECT_NE(core->registry().find(USB_ID), nullptr);
}

TEST(device_filter_test, fake_strips_are_always_included)
{
    sokketter::device_filter filter;
    EXPECT_TRUE(filter.includes(sokketter::device_bus::USB));
    EXPECT_TRUE(filter.includes(sokketter::device_bus::ETHERNET));

    filter.usb = false;
    filter.ethernet = false;
    EXPECT_FALSE(filter.includes(sokketter::device_bus::USB));
    EXPECT_FALSE(filter.includes(sokketter::device_bus::ETHERNET));
    EXPECT_TRUE(filter.includes(sokketter::device_bus::TEST));
}

TEST_F(core_test, a_search_stopped_during_the_probe_keeps_the_addresses_it_found)
{
    using namespace std::chrono_literals;

    auto host = add_lan(LAN_ID, "192.168.1.20");
    auto other_host = add_lan(OTHER_LAN_ID, "192.168.1.30");
    start_core();
    ASSERT_EQ(core->enumerator().run(ethernet_only()).size(), 2U);

    /**
     * @brief the two strips swap addresses, so the probe finds each at the other's address and
     * has new addresses to save.
     */
    host->set_address("192.168.1.30");
    other_host->set_address("192.168.1.20");

    search.hold_blocking(true);
    core->enumerator().start(ethernet_only(), nullptr, nullptr);
    while (search.blocking_waiting == 0)
    {
        std::this_thread::sleep_for(1ms);
    }

    /**
     * @brief stopped during the probe: the search ends after it, but the probe's save is kept.
     */
    auto stopping = std::async(std::launch::async, [this]() { core->enumerator().stop(); });
    EXPECT_EQ(stopping.wait_for(100ms), std::future_status::timeout);
    search.hold_blocking(false);
    ASSERT_EQ(stopping.wait_for(5s), std::future_status::ready);

    EXPECT_EQ(stored_entry(LAN_ID).value("address", ""), "192.168.1.30");
    EXPECT_EQ(stored_entry(OTHER_LAN_ID).value("address", ""), "192.168.1.20");
}
