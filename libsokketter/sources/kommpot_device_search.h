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
    /**
     * @brief initializes kommpot.
     * @return true if kommpot was initialized.
     */
    auto start() -> bool override;

    /**
     * @brief deinitializes kommpot.
     */
    auto stop() -> void override;

    /**
     * @brief searches with kommpot, blocking.
     * @param identifications what to search for.
     * @return the connections to the devices that were found.
     */
    auto find(const std::vector<kommpot::device_identification> &identifications)
        -> communications override;
};

#endif // KOMMPOT_DEVICE_SEARCH_H
