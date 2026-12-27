#ifndef POWER_STRIP_MODEL_H
#define POWER_STRIP_MODEL_H

#pragma once

#include <libsokketter.h>

#include <cstddef>
#include <functional>
#include <string>

/**
 * @brief what is fixed about one model of power strip.
 * @attention plain data: includes no device class, so that devices, the model table and the
 * storage can all use it.
 */
struct power_strip_model
{
    /**
     * @brief the model's name in devices.json, e.g. "GEMBIRD-MSIS-PM2".
     */
    std::string storage_key;

    /**
     * @brief the model's name shown to users, e.g. "Gembird MSIS-PM (2)".
     */
    std::string display_name;

    sokketter::device_bus bus = sokketter::device_bus::USB;
    sokketter::power_strip_authentication_type authentication =
        sokketter::power_strip_authentication_type::NONE;
    size_t socket_count = 0;
};

/**
 * @brief saves the device database; a required argument of every strip, so that it cannot be
 * forgotten.
 * @return false if nothing was written.
 */
using persist_function = std::function<bool()>;

/**
 * @brief one entry of devices.json.
 */
struct stored_power_strip
{
    std::string storage_key;
    std::string id;
    std::string address;

    /**
     * @brief UNKNOWN in files written before the field existed: the model's default applies.
     */
    sokketter::power_strip_authentication_type authentication =
        sokketter::power_strip_authentication_type::UNKNOWN;

    std::string password;
    sokketter::power_strip_settings settings;
};

#endif // POWER_STRIP_MODEL_H
