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
    energenie_usb_strip(const power_strip_model &model, persist_function persist);
    ~energenie_usb_strip() override;

    auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool override;

protected:
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;
    auto read_power(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief USB strips have no login, so every password is accepted.
     */
    auto check_password(const std::string &password) -> sokketter::operation_result override;

private:
    /**
     * @brief serializes USB transfers of all strips: two strips must never transfer at once.
     */
    static std::mutex m_usb_communication_mutex;
};

#endif // ENERGENIE_USB_STRIP_H
