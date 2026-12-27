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
    struct cached_status
    {
        sokketter::update_check_status status;
        std::string latest_version;
    };

    /**
     * @brief the cached result, or an empty one if there is no readable cache.
     */
    auto load() -> cached_status;

    /**
     * @brief replaces the cache with the given result.
     */
    auto save(const cached_status &value) -> bool;

    auto path() -> std::filesystem::path;
} // namespace update_check_storage

#endif // UPDATE_CHECK_STORAGE_H
