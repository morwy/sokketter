#ifndef DEVICE_SEARCH_H
#define DEVICE_SEARCH_H

#pragma once

#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <memory>
#include <vector>

/**
 * @brief finds connections to devices.
 *
 * The library uses kommpot (@ref kommpot_device_search); the tests use a fake, so that the device
 * search rules can be tested without hardware.
 *
 * @attention the threading of kommpot is passed through unchanged: find() blocks, find_async()
 * returns at once and reports on a thread of its own, also after an abandoned wait, until stop()
 * returned.
 */
class device_search
{
public:
    /**
     * @brief the connections a search found.
     */
    using communications = std::vector<std::shared_ptr<kommpot::device_communication>>;

    /**
     * @brief destroys the search.
     */
    virtual ~device_search() = default;

    /**
     * @brief prepares the search; kommpot::initialize().
     * @return true if searches can run.
     */
    virtual auto start() -> bool = 0;

    /**
     * @brief waits for a running asynchronous search, then releases the search;
     * kommpot::deinitialize().
     */
    virtual auto stop() -> void = 0;

    /**
     * @brief blocking search for the given identifications.
     * @param identifications what to search for.
     * @return the connections to the devices that were found.
     */
    virtual auto find(const std::vector<kommpot::device_identification> &identifications)
        -> communications = 0;

    /**
     * @brief asynchronous search for the given identifications.
     * @param identifications what to search for.
     * @param device_cb receives the connections to the devices that were found.
     * @param status_cb receives the progress of the search, ending with COMPLETED unless the
     * search was rejected.
     */
    virtual auto find_async(const std::vector<kommpot::device_identification> &identifications,
        kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void = 0;
};

#endif // DEVICE_SEARCH_H
