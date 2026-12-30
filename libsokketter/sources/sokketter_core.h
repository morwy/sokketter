#ifndef SOKKETTER_CORE_H
#define SOKKETTER_CORE_H

#pragma once

#include <device_enumerator.h>
#include <device_registry.h>
#include <device_search.h>
#include <kommpot_device_search.h>
#include <libsokketter.h>
#include <logging.h>
#include <update_checker.h>

#include <filesystem>

namespace sokketter {
    /**
     * @brief path to the folder where all logs are stored.
     * @return the logs folder inside the storage folder.
     */
    auto logs_path() -> std::filesystem::path;
} // namespace sokketter

/**
 * @brief starts and stops the library's parts, in a fixed order.
 *
 * Initializing starts logging, then the device search, then loads the registry; deinitializing
 * stops them the other way round, after the update check and the enumerator have ended.
 */
class sokketter_core
{
public:
    /**
     * @brief the core the library uses.
     * @return the one core of this process, which finds devices with kommpot.
     */
    static auto instance() -> sokketter_core &
    {
        /**
         * @attention the search is constructed first, so that it is destroyed after the core.
         */
        static kommpot_device_search search;
        static sokketter_core instance(search, fetch_latest_release);
        return instance;
    }

    /**
     * @brief creates a core that finds devices through the given search, which must outlive it.
     * @param search finds the devices.
     * @param fetch asks GitHub for the latest release.
     * @attention the library uses instance(); a separate core is only for tests, and must be
     * deinitialized before it is destroyed.
     */
    sokketter_core(device_search &search, update_checker::fetch_function fetch);

    /**
     * @brief destroys the core.
     * @attention deinitialize() must have been called.
     */
    ~sokketter_core() = default;

    /**
     * @brief not copyable: the core owns the library's threads and state.
     */
    sokketter_core(const sokketter_core &) = delete;

    /**
     * @brief not copyable: the core owns the library's threads and state.
     */
    auto operator=(const sokketter_core &) -> void = delete;

    /**
     * @brief creates the storage folders, starts logging and the device search, and loads
     * devices.json.
     * @return true unless the storage folders or the device search could not be set up; an
     * unreadable devices.json is logged, but not a failure.
     */
    auto initialize() -> bool;

    /**
     * @brief stops the update check and the enumerator, closes the registry, stops the device
     * search and logging, in this order.
     * @return true if the registry was open; false if devices.json could not be read in this
     * session.
     */
    auto deinitialize() -> bool;

    /**
     * @brief the logging part.
     * @return the logging session.
     */
    auto logging() -> logging_session &;

    /**
     * @brief the update check part.
     * @return the update checker.
     */
    auto updates() -> update_checker &;

    /**
     * @brief the list of known strips.
     * @return the device registry.
     */
    auto registry() -> device_registry &;

    /**
     * @brief the device search part.
     * @return the device enumerator.
     */
    auto enumerator() -> device_enumerator &;

private:
    /**
     * @brief finds the devices; owned by the caller of the constructor.
     */
    device_search &m_search;

    /**
     * @brief routes the log messages to the application.
     */
    logging_session m_logging;

    /**
     * @brief the known strips and devices.json.
     */
    device_registry m_registry;

    /**
     * @brief runs the device searches.
     * @attention declared after the registry, which it uses until it is destroyed.
     */
    device_enumerator m_enumerator;

    /**
     * @brief checks for a newer release.
     */
    update_checker m_updates;
};

#endif // SOKKETTER_CORE_H
