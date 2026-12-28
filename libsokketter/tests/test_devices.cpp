/**
 * @brief the device classes on simulated connections: what they send and how they read answers.
 */
#include "fakes.h"
#include "test_support.h"

#include <devices/power_strip_base.h>
#include <devices/power_strip_models.h>

#include <libsokketter.h>
#include <map>

#include <thread>

namespace {
    /**
     * @brief creates strips on simulated connections, outside any device database.
     */
    class device_test : public ::testing::Test
    {
    protected:
        /**
         * @brief these strips belong to no device database.
         * @return true, as if the save succeeded.
         */
        static auto no_persist() -> bool
        {
            return true;
        }

        /**
         * @brief creates the strip a search would create for a simulated USB strip.
         * @param host the simulated strip.
         * @return the strip, or nullptr if it did not answer.
         */
        static auto create_usb(const std::shared_ptr<fakes::usb_host> &host)
            -> std::shared_ptr<sokketter::power_strip>
        {
            return power_strip_models::create(fakes::make_usb_communication(host), no_persist);
        }

        /**
         * @brief creates the strip a search would create for a simulated LAN strip.
         * @param host the simulated strip, found at its current address.
         * @return the strip, or nullptr if it did not answer.
         */
        static auto create_lan(const std::shared_ptr<fakes::lan_host> &host)
            -> std::shared_ptr<sokketter::power_strip>
        {
            return power_strip_models::create(
                fakes::make_lan_communication(host, host->current_address()), no_persist);
        }

        /**
         * @brief stores a password without trying it, as loading devices.json does.
         * @param strip the strip; must be one of the library's strips.
         * @param password the password to store.
         */
        static auto store_password(sokketter::power_strip &strip, const std::string &password)
            -> void
        {
            auto &base = dynamic_cast<power_strip_base &>(strip);
            auto record = base.record();
            record.password = password;
            base.restore(record);
        }

        /**
         * @brief the model of one of the library's strips.
         * @param strip the strip.
         * @return its row of the model table.
         */
        static auto model_of(const std::shared_ptr<sokketter::power_strip> &strip)
            -> const power_strip_model &
        {
            return dynamic_cast<const power_strip_base &>(*strip).model();
        }
    };
} // namespace

TEST_F(device_test, usb_strip_reads_its_serial_number_and_port)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);

    ASSERT_NE(strip, nullptr);
    EXPECT_EQ(strip->info().id, "01:01:4f:c9:24");
    EXPECT_EQ(strip->info().address, "USB:1:2:3");
    EXPECT_EQ(model_of(strip).storage_key, "ENERGENIE-EG-PMS2");
    EXPECT_EQ(strip->info().authentication, sokketter::power_strip_authentication_type::NONE);
    EXPECT_EQ(strip->info().settings.sockets.size(), 4u);
    EXPECT_TRUE(strip->is_connected());
}

TEST_F(device_test, usb_models_are_matched_by_product_id)
{
    const std::vector<std::tuple<uint16_t, std::string, size_t>> models = {
        {0xfd10, "GEMBIRD-MSIS-PM", 1},
        {0xfd11, "GEMBIRD-SIS-PM", 4},
        {0xfd12, "GEMBIRD-MSIS-PM2", 1},
        {0xfd13, "ENERGENIE-EG-PMS", 4},
        {0xfd15, "ENERGENIE-EG-PMS2", 4},
    };

    for (const auto &[product_id, storage_key, socket_count] : models)
    {
        auto host = std::make_shared<fakes::usb_host>();
        host->product_id = product_id;
        auto strip = create_usb(host);

        ASSERT_NE(strip, nullptr) << product_id;
        EXPECT_EQ(model_of(strip).storage_key, storage_key) << product_id;
        EXPECT_EQ(strip->info().settings.sockets.size(), socket_count) << product_id;
    }

    auto unknown = std::make_shared<fakes::usb_host>();
    unknown->product_id = 0xfd14;
    EXPECT_EQ(create_usb(unknown), nullptr);
}

TEST_F(device_test, usb_strip_sends_the_switching_commands)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    ASSERT_EQ(strip->power(1, true), sokketter::operation_result::OK);
    ASSERT_EQ(strip->power(1, false), sokketter::operation_result::OK);

    const auto writes = host->recorded_writes();
    ASSERT_EQ(writes.size(), 2u);
    EXPECT_EQ(writes[0].first, 0x0306);
    EXPECT_EQ(writes[0].second, (std::array<uint8_t, 5>{6, 0x03, 0, 0, 0}));
    EXPECT_EQ(writes[1].first, 0x0306);
    EXPECT_EQ(writes[1].second, (std::array<uint8_t, 5>{6, 0x00, 0, 0, 0}));
}

TEST_F(device_test, usb_strip_reads_socket_states)
{
    auto host = std::make_shared<fakes::usb_host>();
    host->states = {false, false, true, false};
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    EXPECT_EQ(strip->power_state(2).is_on, std::optional<bool>(true));
    EXPECT_EQ(strip->power_state(0).is_on, std::optional<bool>(false));

    host->fail_transfer = true;
    EXPECT_EQ(strip->power_state(2).is_on, std::nullopt);
}

TEST_F(device_test, usb_strip_needs_no_login)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    EXPECT_EQ(strip->verify_login(), sokketter::operation_result::OK);
    EXPECT_EQ(strip->log_in("anything"), sokketter::operation_result::NOT_SUPPORTED);
}

TEST_F(device_test, toggle_fails_when_the_state_cannot_be_read)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    ASSERT_EQ(strip->toggle(0), sokketter::operation_result::OK);
    EXPECT_TRUE(host->states[0]);

    host->fail_transfer = true;
    EXPECT_NE(strip->toggle(0), sokketter::operation_result::OK);
    host->fail_transfer = false;
    EXPECT_TRUE(host->states[0]);
}

TEST_F(device_test, two_usb_strips_never_transfer_at_once)
{
    fakes::reset_usb_transfer_statistics();

    auto first_host = std::make_shared<fakes::usb_host>();
    auto second_host = std::make_shared<fakes::usb_host>();
    second_host->serial = {0x02, 0x02, 0x02, 0x02, 0x02};
    second_host->port = "4:5:6";

    auto first = create_usb(first_host);
    auto second = create_usb(second_host);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    auto run = [](const std::shared_ptr<sokketter::power_strip> &strip) {
        for (int round = 0; round < 10; ++round)
        {
            EXPECT_EQ(strip->power(0, round % 2 == 0), sokketter::operation_result::OK);
        }
    };

    std::thread a(run, first);
    std::thread b(run, second);
    a.join();
    b.join();

    EXPECT_EQ(fakes::max_concurrent_usb_transfers(), 1);
}

TEST_F(device_test, lan_strip_takes_its_identity_from_the_connection)
{
    auto host = std::make_shared<fakes::lan_host>();
    auto strip = create_lan(host);

    ASSERT_NE(strip, nullptr);
    EXPECT_EQ(strip->info().id, "88:B6:27:00:00:01");
    EXPECT_EQ(strip->info().address, "192.168.1.20");
    EXPECT_EQ(model_of(strip).storage_key, "ENERGENIE-EG-PMXX-LAN");
    EXPECT_EQ(
        strip->info().authentication, sokketter::power_strip_authentication_type::PASSWORD_ONLY);
    EXPECT_EQ(strip->info().settings.sockets.size(), 4u);
    EXPECT_TRUE(host->recorded_requests().empty());
}

TEST_F(device_test, lan_strip_logs_in_switches_and_logs_out)
{
    auto host = std::make_shared<fakes::lan_host>();
    auto strip = create_lan(host);
    ASSERT_NE(strip, nullptr);
    store_password(*strip, "secret");

    ASSERT_EQ(strip->power(1, true), sokketter::operation_result::OK);

    EXPECT_EQ(host->recorded_requests(), (std::vector<std::string>{"POST /login.html pw=secret",
                                             "POST / cte2=1", "GET /login.html "}));
    EXPECT_TRUE(host->states[1]);

    /**
     * @brief the answer to the switch request refreshes the cached states.
     */
    host->clear_requests();
    EXPECT_EQ(strip->power_state(1).is_on, std::optional<bool>(true));
    EXPECT_TRUE(host->recorded_requests().empty());
}

TEST_F(device_test, lan_strip_reads_all_states_with_one_login)
{
    auto host = std::make_shared<fakes::lan_host>();
    host->states = {true, false, true, false};
    auto strip = create_lan(host);
    ASSERT_NE(strip, nullptr);
    store_password(*strip, "secret");

    EXPECT_EQ(strip->power_state(0).is_on, std::optional<bool>(true));
    EXPECT_EQ(strip->power_state(1).is_on, std::optional<bool>(false));
    EXPECT_EQ(strip->power_state(2).is_on, std::optional<bool>(true));

    EXPECT_EQ(host->recorded_requests(),
        (std::vector<std::string>{"POST /login.html pw=secret", "GET /login.html "}));
}

TEST_F(device_test, lan_strip_with_a_wrong_password_reads_nothing)
{
    auto host = std::make_shared<fakes::lan_host>();
    auto strip = create_lan(host);
    ASSERT_NE(strip, nullptr);
    store_password(*strip, "wrong");

    EXPECT_NE(strip->verify_login(), sokketter::operation_result::OK);
    EXPECT_EQ(strip->power_state(0).is_on, std::nullopt);
    EXPECT_NE(strip->power(0, true), sokketter::operation_result::OK);
    EXPECT_FALSE(host->states[0]);

    store_password(*strip, "secret");
    EXPECT_EQ(strip->verify_login(), sokketter::operation_result::OK);
}

TEST_F(device_test, lan_strip_without_a_password_sends_nothing)
{
    auto host = std::make_shared<fakes::lan_host>();
    auto strip = create_lan(host);
    ASSERT_NE(strip, nullptr);

    EXPECT_EQ(strip->power_state(0).is_on, std::nullopt);
    EXPECT_NE(strip->power(0, true), sokketter::operation_result::OK);
    EXPECT_TRUE(host->recorded_requests().empty());
}

TEST_F(device_test, lan_strip_that_cannot_be_reached_reports_failure)
{
    auto host = std::make_shared<fakes::lan_host>();
    auto strip = create_lan(host);
    ASSERT_NE(strip, nullptr);
    store_password(*strip, "secret");

    host->fail_open = true;
    EXPECT_NE(strip->verify_login(), sokketter::operation_result::OK);
    EXPECT_EQ(strip->power_state(0).is_on, std::nullopt);

    host->fail_open = false;
    host->fail_requests = true;
    EXPECT_NE(strip->power(0, true), sokketter::operation_result::OK);
}

TEST_F(device_test, a_detached_strip_does_not_talk_to_the_device)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    (void)dynamic_cast<power_strip_base &>(*strip).detach();

    EXPECT_FALSE(strip->is_connected());
    EXPECT_NE(strip->power(0, true), sokketter::operation_result::OK);
    EXPECT_EQ(strip->power_state(0).is_on, std::nullopt);
    EXPECT_TRUE(host->recorded_writes().empty());
    EXPECT_NE(strip->to_string().find("disconnected"), std::string::npos);
}

TEST_F(device_test, a_strip_detached_during_a_transfer_finishes_it)
{
    auto host = std::make_shared<fakes::usb_host>();
    auto strip = create_usb(host);
    ASSERT_NE(strip, nullptr);

    host->hold_writes = true;
    bool result = false;
    std::thread writer(
        [&]() { result = strip->power(0, true) == sokketter::operation_result::OK; });

    while (host->writes_waiting == 0)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    /**
     * @brief a search marks the strip offline while the switch is still on the wire.
     */
    (void)dynamic_cast<power_strip_base &>(*strip).detach();
    host->hold_writes = false;
    writer.join();

    EXPECT_TRUE(result);
    EXPECT_TRUE(host->states[0]);
    EXPECT_FALSE(strip->is_connected());
}

TEST_F(device_test, the_model_table_names_match_the_displayed_names)
{
    /**
     * @brief the names the library showed before the table existed.
     */
    const std::map<std::string, std::string> displayed_names = {
        {"GEMBIRD-MSIS-PM", "Gembird MSIS-PM"},
        {"GEMBIRD-MSIS-PM2", "Gembird MSIS-PM (2)"},
        {"GEMBIRD-SIS-PM", "Gembird SIS-PM"},
        {"ENERGENIE-EG-PMS", "Energenie EG-PMS"},
        {"ENERGENIE-EG-PMS2", "Energenie EG-PMS2"},
        {"ENERGENIE-EG-PMXX-LAN", "Energenie EG-PMxx-LAN"},
    };

    for (const auto &entry : power_strip_models::all())
    {
        /**
         * @brief a model added later has no earlier name to keep.
         */
        const auto earlier = displayed_names.find(entry.model.storage_key);
        if (earlier != displayed_names.end())
        {
            EXPECT_EQ(entry.model.display_name, earlier->second) << entry.model.storage_key;
        }
    }
}

TEST_F(device_test, a_search_asks_only_for_the_allowed_models)
{
    sokketter::device_filter usb;
    usb.ethernet = false;
    const auto usb_identifications = power_strip_models::search_identifications(usb);
    ASSERT_EQ(usb_identifications.size(), 5u);
    for (const auto &identification : usb_identifications)
    {
        EXPECT_NE(std::get_if<kommpot::usb_device_identification>(&identification), nullptr);
    }

    sokketter::device_filter ethernet;
    ethernet.usb = false;
    const auto lan_identifications = power_strip_models::search_identifications(ethernet);
    ASSERT_EQ(lan_identifications.size(), 1u);
    const auto *lan = std::get_if<kommpot::http_device_identification>(&lan_identifications[0]);
    ASSERT_NE(lan, nullptr);
    EXPECT_EQ(lan->address, "*");
    EXPECT_EQ(lan->port, 80);
    EXPECT_EQ(lan->mac, "88:B6:27:*");
}

TEST(test_device_search, empty_callbacks_are_allowed)
{
    /**
     * @brief with fake devices the search reports at once on this thread; like the real search, it
     * must accept callbacks that are empty.
     */
    test_support::set_env("LIBSOKKETTER_TEST_DEVICE_NUMBER", "2");
    EXPECT_NO_THROW(sokketter::start_device_search({}, nullptr, nullptr));

    std::size_t delivered = 0;
    EXPECT_NO_THROW(sokketter::start_device_search(
        {},
        [&delivered](std::vector<std::shared_ptr<sokketter::power_strip>> &devices) {
            delivered = devices.size();
        },
        nullptr));
    test_support::unset_env("LIBSOKKETTER_TEST_DEVICE_NUMBER");

    EXPECT_EQ(delivered, 2U);
}
