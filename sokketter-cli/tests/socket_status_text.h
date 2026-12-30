#ifndef SOCKET_STATUS_TEXT_H
#define SOCKET_STATUS_TEXT_H

#pragma once

#include "libsokketter.h"

#include <memory>
#include <string>

/**
 * @brief the text the CLI prints for a socket's status.
 * @param device the strip to read.
 * @param socket zero-based.
 * @return "NAME, status: on", "off", or "unknown" if the state could not be read.
 */
inline auto socket_status_text(const std::shared_ptr<sokketter::power_strip> &device, size_t socket)
    -> std::string
{
    const auto state = device->power_state(socket).is_on;
    const std::string status = !state.has_value() ? "unknown" : (*state ? "on" : "off");

    return device->info().settings.sockets.at(socket).name + ", status: " + status;
}

#endif // SOCKET_STATUS_TEXT_H
