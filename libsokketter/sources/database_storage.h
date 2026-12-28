#ifndef DATABASE_STORAGE_H
#define DATABASE_STORAGE_H

#pragma once

#include <devices/power_strip_model.h>

#include <filesystem>
#include <optional>
#include <vector>

/**
 * @brief converts stored power strips to and from devices.json.
 */
namespace database_storage {
    /**
     * @brief reads devices.json.
     * @return the stored strips that could be read; empty if there is no file; nullopt if the
     * file exists but cannot be read, or is not a list of devices, in which case it must not be
     * overwritten.
     * @attention a file that holds an entry that cannot be read is first copied to
     * devices.json.corrupt-<local time>, unless a copy with the same content exists; nullopt if
     * that copy fails. The readable entries are then returned, and the unreadable entry is
     * skipped.
     * @attention null entries are skipped with an error in the log.
     */
    auto load() -> std::optional<std::vector<stored_power_strip>>;

    /**
     * @brief replaces devices.json with the given strips.
     * @param records the strips to store, in the order to store them.
     * @return true if the file now holds the strips; false if nothing was written; the previous
     * file is then left as it was.
     */
    auto save(const std::vector<stored_power_strip> &records) -> bool;

    /**
     * @brief the location of devices.json.
     * @return devices.json in the storage folder.
     */
    auto path() -> std::filesystem::path;
} // namespace database_storage

#endif // DATABASE_STORAGE_H
