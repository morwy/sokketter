/**
 * @brief each way an operation can fail has its own reason (acceptance check A4, device part).
 */
#include "fakes.h"
#include "test_support.h"

#include <devices/energenie_lan_strip.h>
#include <devices/energenie_usb_strip.h>
#include <devices/power_strip_models.h>
#include <devices/test_device.h>

#include <set>
#include <string>
#include <type_traits>

namespace {
    using sokketter::operation_result;

    /**
     * @brief sets or clears the fake strips' opt-in password for one test.
     */
    class test_password
    {
    public:
        /**
         * @brief sets or clears the opt-in password.
         * @param value the password, or nullptr to clear it.
         */
        explicit test_password(const char *value)
        {
            if (value == nullptr)
            {
                test_support::unset_env(NAME);
            }
            else
            {
                test_support::set_env(NAME, value);
            }
        }

        /**
         * @brief clears the opt-in password.
         */
        ~test_password()
        {
            test_support::unset_env(NAME);
        }

        /**
         * @brief not copyable: the password is cleared once.
         */
        test_password(const test_password &) = delete;

        /**
         * @brief not copyable: the password is cleared once.
         */
        auto operator=(const test_password &) -> test_password & = delete;

    private:
        /**
         * @brief the environment variable the fake strips read.
         */
        static constexpr const char *NAME = "LIBSOKKETTER_TEST_DEVICE_PASSWORD";
    };

    /**
     * @brief these strips belong to no device database.
     * @return true, as if the save succeeded.
     */
    auto no_persist() -> bool
    {
        return true;
    }

    /**
     * @brief finds a row of the model table; fails the test if there is none.
     * @param storage_key the model's name in devices.json.
     * @return the model.
     */
    auto model_of(const char *storage_key) -> const power_strip_model &
    {
        const auto *entry = power_strip_models::find(storage_key);
        EXPECT_NE(entry, nullptr);
        return entry->model;
    }

    /**
     * @brief a USB strip whose device operations the tests can call.
     */
    class usb_probe : public energenie_usb_strip
    {
    public:
        /**
         * @brief creates a detached Gembird SIS-PM.
         */
        usb_probe()
            : energenie_usb_strip(model_of("GEMBIRD-SIS-PM"), no_persist)
        {}

        using energenie_usb_strip::check_password;
        using energenie_usb_strip::read_power;
        using energenie_usb_strip::write_power;
    };

    /**
     * @brief a LAN strip whose device operations the tests can call.
     */
    class lan_probe : public energenie_lan_strip
    {
    public:
        /**
         * @brief creates a detached EG-PMxx-LAN.
         */
        lan_probe()
            : energenie_lan_strip(model_of("ENERGENIE-EG-PMXX-LAN"), no_persist)
        {}

        using energenie_lan_strip::check_password;
        using energenie_lan_strip::read_power;
        using energenie_lan_strip::write_power;

        /**
         * @brief stores a password without trying it.
         * @param password the password to store.
         */
        auto store_password(const std::string &password) -> void
        {
            update_state([&password](strip_state &state) { state.password = password; });
        }
    };

    /**
     * @brief a fake strip whose device operations the tests can call.
     */
    class fake_probe : public test_device
    {
    public:
        /**
         * @brief creates fake strip number 1.
         */
        fake_probe()
            : test_device(1)
        {}

        using test_device::check_password;
        using test_device::read_power;
        using test_device::write_power;
    };
} // namespace

TEST(operation_result_test, usb_strip_reports_each_failure)
{
    auto host = std::make_shared<fakes::usb_host>();
    usb_probe strip;

    EXPECT_EQ(strip.write_power(0, true), operation_result::NOT_CONNECTED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::NOT_CONNECTED);

    ASSERT_TRUE(strip.initialize(fakes::make_usb_communication(host)));

    host->fail_open = true;
    EXPECT_EQ(strip.write_power(0, true), operation_result::UNREACHABLE);
    EXPECT_EQ(strip.read_power(0).result, operation_result::UNREACHABLE);
    host->fail_open = false;

    host->fail_transfer = true;
    EXPECT_EQ(strip.write_power(0, true), operation_result::TRANSFER_FAILED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::TRANSFER_FAILED);
    host->fail_transfer = false;

    EXPECT_EQ(strip.write_power(2, true), operation_result::OK);
    const auto reading = strip.read_power(2);
    EXPECT_EQ(reading.result, operation_result::OK);
    EXPECT_EQ(reading.is_on, std::optional<bool>(true));

    EXPECT_EQ(strip.check_password("anything"), operation_result::OK);
}

TEST(operation_result_test, lan_strip_reports_each_failure)
{
    auto host = std::make_shared<fakes::lan_host>();
    lan_probe strip;

    EXPECT_EQ(strip.write_power(0, true), operation_result::NOT_CONNECTED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::NOT_CONNECTED);
    EXPECT_EQ(strip.check_password(host->password), operation_result::NOT_CONNECTED);

    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    EXPECT_EQ(strip.write_power(0, true), operation_result::PASSWORD_MISSING);
    EXPECT_EQ(strip.read_power(0).result, operation_result::PASSWORD_MISSING);

    strip.store_password("wrong");
    EXPECT_EQ(strip.write_power(0, true), operation_result::PASSWORD_REJECTED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::PASSWORD_REJECTED);
    EXPECT_EQ(strip.check_password("wrong"), operation_result::PASSWORD_REJECTED);

    strip.store_password(host->password);

    host->fail_open = true;
    EXPECT_EQ(strip.write_power(0, true), operation_result::UNREACHABLE);
    EXPECT_EQ(strip.check_password(host->password), operation_result::UNREACHABLE);
    host->fail_open = false;

    host->fail_requests = true;
    EXPECT_EQ(strip.write_power(0, true), operation_result::TRANSFER_FAILED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::TRANSFER_FAILED);
    host->fail_requests = false;

    EXPECT_EQ(strip.check_password(host->password), operation_result::OK);
    EXPECT_EQ(strip.write_power(1, true), operation_result::OK);
    const auto reading = strip.read_power(1);
    EXPECT_EQ(reading.result, operation_result::OK);
    EXPECT_EQ(reading.is_on, std::optional<bool>(true));

    EXPECT_EQ(strip.read_power(9).result, operation_result::INVALID_SOCKET);
}

TEST(operation_result_test, a_failed_reading_never_carries_a_state)
{
    auto host = std::make_shared<fakes::lan_host>();
    lan_probe strip;
    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    strip.store_password("wrong");
    const auto reading = strip.read_power(0);
    EXPECT_NE(reading.result, operation_result::OK);
    EXPECT_FALSE(reading.is_on.has_value());
}

TEST(operation_result_test, fake_strip_without_test_password_has_no_login)
{
    const test_password password(nullptr);
    fake_probe strip;

    EXPECT_EQ(strip.check_password(""), operation_result::NOT_SUPPORTED);
    EXPECT_EQ(strip.verify_login(), operation_result::NOT_SUPPORTED);
    EXPECT_EQ(strip.log_in(""), operation_result::NOT_SUPPORTED);
    EXPECT_EQ(strip.write_power(0, true), operation_result::OK);
    EXPECT_EQ(strip.read_power(0).result, operation_result::OK);
}

TEST(operation_result_test, fake_strip_with_test_password_checks_it)
{
    const test_password password("pw");
    fake_probe strip;

    EXPECT_EQ(strip.check_password("pw"), operation_result::OK);
    EXPECT_EQ(strip.check_password("other"), operation_result::PASSWORD_REJECTED);
    EXPECT_EQ(strip.read_power(0).result, operation_result::PASSWORD_REJECTED);
}

TEST(operation_result_test, a_rejected_password_is_never_stored)
{
    auto host = std::make_shared<fakes::lan_host>();
    int saves = 0;
    energenie_lan_strip strip(model_of("ENERGENIE-EG-PMXX-LAN"), [&saves]() {
        ++saves;
        return true;
    });
    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    EXPECT_EQ(strip.log_in("wrong"), operation_result::PASSWORD_REJECTED);
    EXPECT_FALSE(strip.info().has_valid_credentials);
    EXPECT_EQ(strip.record().password, "");
    EXPECT_EQ(saves, 0);

    EXPECT_EQ(strip.log_in(host->password), operation_result::OK);
    EXPECT_TRUE(strip.info().has_valid_credentials);
    EXPECT_EQ(saves, 1);

    /**
     * @brief a later rejected password keeps the accepted one.
     */
    EXPECT_EQ(strip.log_in("wrong again"), operation_result::PASSWORD_REJECTED);
    EXPECT_EQ(strip.record().password, host->password);
    EXPECT_EQ(strip.verify_login(), operation_result::OK);
    EXPECT_EQ(saves, 1);

    EXPECT_EQ(strip.log_out(), operation_result::OK);
    EXPECT_FALSE(strip.info().has_valid_credentials);
    EXPECT_EQ(saves, 2);
}

TEST(operation_result_test, a_login_that_cannot_be_saved_reports_not_saved)
{
    auto host = std::make_shared<fakes::lan_host>();
    energenie_lan_strip strip(model_of("ENERGENIE-EG-PMXX-LAN"), []() { return false; });
    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    EXPECT_EQ(strip.log_in(host->password), operation_result::NOT_SAVED);
    EXPECT_TRUE(strip.info().has_valid_credentials);
    EXPECT_EQ(strip.log_out(), operation_result::NOT_SAVED);
}

TEST(operation_result_test, a_stored_authentication_type_never_overrides_the_model)
{
    auto host = std::make_shared<fakes::lan_host>();
    energenie_lan_strip strip(model_of("ENERGENIE-EG-PMXX-LAN"), []() { return true; });

    stored_power_strip record;
    record.id = "aa:bb:cc:dd:ee:ff";
    record.authentication = sokketter::power_strip_authentication_type::NONE;
    strip.restore(record);
    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    EXPECT_EQ(
        strip.info().authentication, sokketter::power_strip_authentication_type::PASSWORD_ONLY);
    EXPECT_EQ(strip.log_in(host->password), operation_result::OK);
    EXPECT_EQ(strip.power(0, true), operation_result::OK);
    EXPECT_EQ(
        strip.record().authentication, sokketter::power_strip_authentication_type::PASSWORD_ONLY);
}

TEST(operation_result_test, every_result_has_its_own_text)
{
    std::set<std::string> texts;
    for (uint8_t value = 0; value <= static_cast<uint8_t>(operation_result::FORGOTTEN); ++value)
    {
        const auto text =
            sokketter::operation_result_to_string(static_cast<operation_result>(value));
        EXPECT_FALSE(text.empty());
        EXPECT_NE(text, "unknown result");
        texts.insert(text);
    }
    EXPECT_EQ(texts.size(), static_cast<size_t>(operation_result::FORGOTTEN) + 1);
}

TEST(operation_result_test, only_ok_and_not_saved_succeeded)
{
    for (uint8_t value = 0; value <= static_cast<uint8_t>(operation_result::FORGOTTEN); ++value)
    {
        const auto result = static_cast<operation_result>(value);
        EXPECT_EQ(sokketter::succeeded(result),
            result == operation_result::OK || result == operation_result::NOT_SAVED);
    }
}

TEST(operation_result_test, usb_strip_has_no_login_to_change)
{
    usb_probe strip;
    EXPECT_EQ(strip.log_in("x"), operation_result::NOT_SUPPORTED);
    EXPECT_EQ(strip.log_out(), operation_result::NOT_SUPPORTED);
    EXPECT_EQ(strip.verify_login(), operation_result::OK);
}

/**
 * @brief acceptance check A3: an application cannot copy a strip, nor make one of its own.
 */
static_assert(!std::is_copy_constructible_v<sokketter::power_strip>);
static_assert(!std::is_copy_assignable_v<sokketter::power_strip>);
static_assert(std::is_abstract_v<sokketter::power_strip>);

TEST(operation_result_test, a_socket_the_strip_does_not_have_is_rejected)
{
    auto host = std::make_shared<fakes::usb_host>();
    energenie_usb_strip strip(model_of("GEMBIRD-SIS-PM"), no_persist);
    ASSERT_TRUE(strip.initialize(fakes::make_usb_communication(host)));

    EXPECT_EQ(strip.power(4, true), operation_result::INVALID_SOCKET);
    EXPECT_EQ(strip.toggle(4), operation_result::INVALID_SOCKET);
    const auto reading = strip.power_state(4);
    EXPECT_EQ(reading.result, operation_result::INVALID_SOCKET);
    EXPECT_FALSE(reading.is_on.has_value());
    EXPECT_TRUE(host->recorded_writes().empty());

    EXPECT_EQ(strip.power(3, true), operation_result::OK);
}

TEST(operation_result_test, toggle_reports_why_the_state_could_not_be_read)
{
    energenie_usb_strip strip(model_of("GEMBIRD-SIS-PM"), no_persist);

    EXPECT_EQ(strip.toggle(0), operation_result::NOT_CONNECTED);
}

TEST(operation_result_test, restore_keeps_the_sockets_both_sides_have)
{
    energenie_usb_strip strip(model_of("GEMBIRD-SIS-PM"), no_persist);

    stored_power_strip fewer;
    fewer.settings.sockets = {{"a", "", 0}, {"b", "", 100}};
    strip.restore(fewer);

    auto sockets = strip.info().settings.sockets;
    ASSERT_EQ(sockets.size(), 4u);
    EXPECT_EQ(sockets[0].name, "a");
    EXPECT_EQ(sockets[1].configurable_reset_msec, 100u);
    EXPECT_EQ(sockets[2].name, "Unnamed socket");

    stored_power_strip more;
    more.settings.sockets = {{"1"}, {"2"}, {"3"}, {"4"}, {"5"}, {"6"}};
    strip.restore(more);

    sockets = strip.info().settings.sockets;
    ASSERT_EQ(sockets.size(), 4u);
    EXPECT_EQ(sockets[3].name, "4");
}

/**
 * @brief saving reads every strip's state, so it must never run while the strip holds its state
 * mutex (A8): here the save reads this strip itself.
 */
TEST(operation_result_test, saving_reads_the_strip_without_deadlocking)
{
    auto host = std::make_shared<fakes::lan_host>();
    energenie_lan_strip *self = nullptr;
    int saves = 0;
    energenie_lan_strip strip(model_of("ENERGENIE-EG-PMXX-LAN"), [&self, &saves]() {
        (void)self->record();
        ++saves;
        return true;
    });
    self = &strip;
    ASSERT_TRUE(strip.initialize(fakes::make_lan_communication(host, host->current_address())));

    EXPECT_EQ(strip.log_in(host->password), operation_result::OK);
    EXPECT_EQ(strip.apply(strip.info().settings), operation_result::OK);
    EXPECT_EQ(strip.log_out(), operation_result::OK);
    EXPECT_EQ(saves, 3);
}
