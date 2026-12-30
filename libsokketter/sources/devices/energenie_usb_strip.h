#ifndef ENERGENIE_USB_STRIP_H
#define ENERGENIE_USB_STRIP_H

#pragma once

#include <devices/power_strip_base.h>
#include <devices/power_strip_model.h>
#include <libsokketter.h>

#include <mutex>
#include <optional>

/**
 * @brief a power strip of any of the USB models (Gembird and Energenie), which all speak the same
 * protocol.
 */
class energenie_usb_strip : public power_strip_base
{
public:
    /**
     * @brief creates a detached strip.
     * @param model the row of the model table the strip belongs to.
     * @param persist saves the device database the strip belongs to.
     */
    energenie_usb_strip(const power_strip_model &model, persist_function persist);

    /**
     * @brief destroys the strip and closes its connection.
     */
    ~energenie_usb_strip() override;

    /**
     * @brief attaches the strip to a connection and reads its identity.
     * @param communication the connection a search found.
     * @return true if the strip answered with its identity; false leaves it detached.
     */
    auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool override;

protected:
    /**
     * @brief switches a socket on the device.
     * @param socket zero-based and in range.
     * @param on true to switch it on, false to switch it off.
     * @return OK, or why the device could not be switched.
     */
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;

    /**
     * @brief reads a socket's state from the device.
     * @param socket zero-based and in range.
     * @return the state, or why it could not be read.
     */
    auto read_power(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief USB strips have no login, so every password is accepted.
     * @param password ignored.
     * @return OK.
     */
    auto check_password(const std::string &password) -> sokketter::operation_result override;

private:
    /**
     * @brief serializes USB transfers of all strips: two strips must never transfer at once.
     */
    static std::mutex m_usb_communication_mutex;
};

#endif // ENERGENIE_USB_STRIP_H
