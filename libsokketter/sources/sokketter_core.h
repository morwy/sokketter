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
     */
    auto logs_path() -> std::filesystem::path;
} // namespace sokketter

class sokketter_core
{
public:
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
     * @attention the library uses instance(); a separate core is only for tests, and must be
     * deinitialized before it is destroyed.
     */
    sokketter_core(device_search &search, update_checker::fetch_function fetch);
    ~sokketter_core() = default;

    sokketter_core(const sokketter_core &) = delete;
    auto operator=(const sokketter_core &) -> void = delete;

    auto initialize() -> bool;
    auto deinitialize() -> bool;

    auto logging() -> logging_session &;

    auto updates() -> update_checker &;
    auto registry() -> device_registry &;
    auto enumerator() -> device_enumerator &;

private:
    device_search &m_search;

    logging_session m_logging;
    device_registry m_registry;

    /**
     * @attention declared after the registry, which it uses until it is destroyed.
     */
    device_enumerator m_enumerator;

    update_checker m_updates;
};

#endif // SOKKETTER_CORE_H
