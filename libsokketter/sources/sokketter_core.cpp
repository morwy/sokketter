#include "sokketter_core.h"

#include <spdlog/spdlog.h>

sokketter_core::sokketter_core(device_search &search, update_checker::fetch_function fetch)
    : m_search(search)
    , m_enumerator(search, m_registry)
    , m_updates(std::move(fetch))
{}

auto sokketter_core::initialize() -> bool
{
    const auto &shared_data_folder_path = sokketter::storage_path();
    if (!std::filesystem::exists(shared_data_folder_path))
    {
        SPDLOG_DEBUG("No application data storage folder at '{}' was found, creating one.",
            shared_data_folder_path.string());

        std::error_code error_code;
        if (!std::filesystem::create_directories(shared_data_folder_path, error_code))
        {
            SPDLOG_CRITICAL("Failed creating storage directory at '{}' with error '{}'!",
                shared_data_folder_path.string(), error_code.message());
            return false;
        }

        SPDLOG_DEBUG("Folder was created.");
    }

    const auto &logs_folder_path = sokketter::logs_path();
    if (!std::filesystem::exists(logs_folder_path))
    {
        SPDLOG_DEBUG("No logs folder at '{}' was found, creating one.", logs_folder_path.string());

        std::error_code error_code;
        if (!std::filesystem::create_directories(logs_folder_path, error_code))
        {
            SPDLOG_CRITICAL("Failed creating logs directory at '{}' with error '{}'!",
                logs_folder_path.string(), error_code.message());
            return false;
        }

        SPDLOG_DEBUG("Folder was created.");
    }

    m_logging.start();

    if (!m_search.start())
    {
        SPDLOG_CRITICAL("Failed initializing kommpot library!");
        return false;
    }

    if (!m_registry.open())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "The device database could not be read; the device list works, but changes are not "
            "kept.");
    }

    return true;
}

auto sokketter_core::deinitialize() -> bool
{
    m_updates.stop();

    m_enumerator.stop();

    /**
     * @brief wait for any ongoing device enumeration to finish before persisting or releasing
     *        the database, otherwise the enumeration thread mutates the database while it is
     *        being saved or cleared, and devices reported after the save would be lost.
     */
    m_search.stop();

    m_registry.close();

    m_logging.stop();

    return true;
}

auto sokketter_core::logging() -> logging_session &
{
    return m_logging;
}

auto sokketter_core::updates() -> update_checker &
{
    return m_updates;
}

auto sokketter_core::registry() -> device_registry &
{
    return m_registry;
}

auto sokketter_core::enumerator() -> device_enumerator &
{
    return m_enumerator;
}
