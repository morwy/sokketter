#ifndef ENERGENIE_EG_BASE_H
#define ENERGENIE_EG_BASE_H

#pragma once

#include <devices/power_strip_base.h>
#include <libsokketter.h>

#include <mutex>
#include <optional>

class energenie_eg_base : public power_strip_base
{
public:
    energenie_eg_base();

    auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool override;

    [[nodiscard]] auto try_authenticate() -> bool override;

protected:
    static std::mutex m_usb_communication_mutex;

    std::string m_serial_number = "";
    size_t m_socket_number = 0;

    virtual auto power_socket(size_t index, bool is_toggled) -> bool;
    virtual auto socket_status(size_t index) -> std::optional<bool>;
};

#endif // ENERGENIE_EG_BASE_H
