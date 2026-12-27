#ifndef UPDATE_CHECK_STORAGE_H
#define UPDATE_CHECK_STORAGE_H

#pragma once

#include "../include/libsokketter.h"

#include <filesystem>
#include <string>

/**
 * @brief reads and writes the cached result of the latest update check.
 */
namespace update_check_storage {
    /**
     * @brief what the cache holds.
     */
    struct cached_status
    {
        /**
         * @brief when the check ran, and the newer version it found, if any.
         */
        sokketter::update_check_status status;

        /**
         * @brief the latest release's version, whether it was newer or not.
         */
        std::string latest_version;
    };

    /**
     * @brief reads the cache.
     * @return the cached result, or an empty one if there is no readable cache.
     */
    auto load() -> cached_status;

    /**
     * @brief replaces the cache with the given result.
     * @param value the result to cache.
     * @return true if the cache now holds the result.
     */
    auto save(const cached_status &value) -> bool;

    /**
     * @brief the location of the cache.
     * @return update-check.json in the storage folder.
     */
    auto path() -> std::filesystem::path;
} // namespace update_check_storage

#endif // UPDATE_CHECK_STORAGE_H
