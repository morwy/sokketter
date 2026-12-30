#include <update_check_storage.h>

#include <file_replace.h>
#include <logging.h>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <json/json.hpp>
#include <spdlog/spdlog.h>
#include <sstream>

namespace {
    /**
     * @brief converts a time stored by older versions to the current form.
     * @param epoch_seconds seconds since 1970.
     * @return the time in local time, in format YYYY-MM-DD HH:MM:SS.
     */
    auto epoch_seconds_to_timestamp_string(const int64_t epoch_seconds) -> std::string
    {
        const auto time_point =
            std::chrono::system_clock::time_point(std::chrono::seconds(epoch_seconds));
        const std::time_t date_time = std::chrono::system_clock::to_time_t(time_point);

        std::tm local_time = {};
#ifdef _WIN32
        localtime_s(&local_time, &date_time);
#else
        localtime_r(&date_time, &local_time);
#endif

        std::ostringstream stream;
        stream << std::put_time(&local_time, "%Y-%m-%d %H:%M:%S");
        return stream.str();
    }

    /**
     * @brief reads the cache, also in the forms older versions wrote.
     *
     * The time may be "checked_at", or "timestamp" as text or as seconds since 1970. Without
     * "latest_version", the new version stands in for it.
     *
     * @param j the cache's JSON object.
     * @return the cached result; missing fields are empty.
     */
    auto parse_update_check_status(const nlohmann::json &j) -> update_check_storage::cached_status
    {
        update_check_storage::cached_status r;

        if (j.contains("checked_at") && j["checked_at"].is_string())
        {
            r.status.checked_at = j["checked_at"].get<std::string>();
        }
        else if (j.contains("timestamp") && j["timestamp"].is_string())
        {
            r.status.checked_at = j["timestamp"].get<std::string>();
        }
        else if (j.contains("timestamp") && j["timestamp"].is_number_integer())
        {
            r.status.checked_at = epoch_seconds_to_timestamp_string(j["timestamp"].get<int64_t>());
        }
        else
        {
            r.status.checked_at = "";
        }

        r.status.new_version = j.value("new_version", "");
        r.latest_version = j.value("latest_version", r.status.new_version);

        return r;
    }
} // namespace

auto update_check_storage::save(const cached_status &value) -> bool
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Saving the update check result to '{}' file.", path().string());

    const nlohmann::json j = nlohmann::json{{"checked_at", value.status.checked_at},
        {"new_version", value.status.new_version}, {"latest_version", value.latest_version}};

    /**
     * @attention CLI and GUI both read this cache, so it is replaced as a whole.
     */
    return replace_file(path(), j.dump(4));
}

auto update_check_storage::load() -> cached_status
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Restoring the update check result from '{}' file.", path().string());

    cached_status result = {};

    if (!std::filesystem::exists(path()))
    {
        SPDLOG_LOGGER_INFO(SOKKETTER_LOGGER, "No update check file was found, skipping restoring.");
        return result;
    }

    std::ifstream file(path().string());
    if (!file.is_open())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed opening the update check file for reading!");
        return result;
    }

    nlohmann::json j;
    try
    {
        file >> j;

        result = parse_update_check_status(j);
    }
    catch (const nlohmann::json::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Failed restoring the update check result from '{}' file: {}. Starting with an empty "
            "result.",
            path().string(), exception.what());
    }

    return result;
}

auto update_check_storage::path() -> std::filesystem::path
{
    /**
     * @attention lets tests point the cache at a temp file instead of the real storage path.
     */
    const char *test_path = std::getenv("LIBSOKKETTER_TEST_UPDATE_CHECK_PATH");
    if (test_path != nullptr && test_path[0] != '\0')
    {
        return test_path;
    }

    return sokketter::storage_path() / "update-check.json";
}
