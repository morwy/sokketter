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

    m_enumerator.resume();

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

    /**
     * @brief once the enumerator is stopped, no search and no search callback runs anymore, so
     * the registry can be saved and closed. Closing it retires the strips and releases their
     * connections while the search layer that made them still runs; the search layer is torn
     * down last.
     */
    m_enumerator.stop();

    const bool is_saved = m_registry.close();

    m_search.stop();

    m_logging.stop();

    return is_saved;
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
