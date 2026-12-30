#ifndef TEST_DEVICE_H
#define TEST_DEVICE_H

#pragma once

#include <devices/power_strip_base.h>
#include <libsokketter.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <mutex>
#include <optional>

/**
 * @brief a fake power strip for testing without hardware.
 */
class test_device : public power_strip_base
{
public:
    /**
     * @brief creates an attached fake strip.
     * @param index the strip's number, which makes its serial number and name unique.
     */
    explicit test_device(const size_t &index);

    /**
     * @brief destroys the strip.
     */
    ~test_device() override;

    /**
     * @brief what every fake strip is; not in the model table, so that devices.json cannot hold
     * one.
     * @return the fake model.
     */
    static auto fake_model() -> const power_strip_model &;

    /**
     * @brief a fake strip is always reachable.
     * @return true.
     */
    [[nodiscard]] auto is_attached() const -> bool override;

protected:
    /**
     * @brief records a socket's new state; fake strips with the same serial number share it.
     * @param socket zero-based and in range.
     * @param on true to switch it on, false to switch it off.
     * @return OK.
     */
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;

    /**
     * @brief reads a socket's recorded state.
     * @param socket zero-based and in range.
     * @return the recorded state; with the opt-in test password, why the stored password was
     * not accepted if it does not match.
     */
    auto read_power(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief without the opt-in test password a fake strip has no login.
     * @param password the password to try.
     * @return NOT_SUPPORTED without the opt-in test password; OK if the password matches it,
     * otherwise PASSWORD_REJECTED.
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

    /**
     * @brief the strip's number.
     */
    size_t m_index = 0;

    /**
     * @brief the serial number; the index is appended at construction.
     */
    std::string m_serial_number = "TEST_SERIAL_NUMBER";
};

#endif // TEST_DEVICE_H
