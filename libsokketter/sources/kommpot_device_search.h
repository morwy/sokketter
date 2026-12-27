#ifndef KOMMPOT_DEVICE_SEARCH_H
#define KOMMPOT_DEVICE_SEARCH_H

#pragma once

#include <device_search.h>

/**
 * @brief searches for devices with kommpot.
 */
class kommpot_device_search : public device_search
{
public:
    auto start() -> bool override;
    auto stop() -> void override;
    auto find(const std::vector<kommpot::device_identification> &identifications)
        -> communications override;
    auto find_async(const std::vector<kommpot::device_identification> &identifications,
        kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void override;
};

#endif // KOMMPOT_DEVICE_SEARCH_H
