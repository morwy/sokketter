#ifndef TEST_DEVICE_H
#define TEST_DEVICE_H

#pragma once

#include <devices/power_strip_base.h>
#include <libsokketter.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <mutex>
#include <optional>

class test_device : public power_strip_base
{
public:
    explicit test_device(const size_t &index);
    ~test_device() override;

    /**
     * @brief what every fake strip is; not in the model table, so that devices.json cannot hold
     * one.
     */
    static auto fake_model() -> const power_strip_model &;

    /**
     * @brief a fake strip is always reachable.
     */
    [[nodiscard]] auto is_attached() const -> bool override;

protected:
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;
    auto read_power(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief without the opt-in test password a fake strip has no login.
     */
    auto check_password(const std::string &password) -> sokketter::operation_result override;

private:
    /**
     * @brief opt-in fake authentication password read from the LIBSOKKETTER_TEST_DEVICE_PASSWORD
     * environment variable at construction. When the variable is set, the device is configured
     * with PASSWORD_ONLY authentication and check_password() compares the given password
     * against the variable's value, letting authentication flows be exercised without hardware.
     */
    std::optional<std::string> m_authentication_password;

    size_t m_index = 0;
    std::string m_serial_number = "TEST_SERIAL_NUMBER";
};

#endif // TEST_DEVICE_H
