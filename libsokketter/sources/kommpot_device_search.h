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
     * @brief deinitializes kommpot, which waits for a running asynchronous search.
     */
    auto stop() -> void override;

    /**
     * @brief searches with kommpot, blocking.
     * @param identifications what to search for.
     * @return the connections to the devices that were found.
     */
    auto find(const std::vector<kommpot::device_identification> &identifications)
        -> communications override;

    /**
     * @brief searches with kommpot on kommpot's thread.
     * @param identifications what to search for.
     * @param device_cb receives the connections to the devices that were found.
     * @param status_cb receives the progress of the search.
     */
    auto find_async(const std::vector<kommpot::device_identification> &identifications,
        kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void override;
};

#endif // KOMMPOT_DEVICE_SEARCH_H
