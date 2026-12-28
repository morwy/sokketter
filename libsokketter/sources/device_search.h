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
     * @brief releases the search; kommpot::deinitialize().
     */
    virtual auto stop() -> void = 0;

    /**
     * @brief blocking search for the given identifications.
     * @param identifications what to search for.
     * @return the connections to the devices that were found.
     */
    virtual auto find(const std::vector<kommpot::device_identification> &identifications)
        -> communications = 0;
};

#endif // DEVICE_SEARCH_H
