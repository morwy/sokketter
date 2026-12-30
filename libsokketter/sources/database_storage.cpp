#include <database_storage.h>

#include <file_replace.h>
#include <logging.h>

#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iterator>
#include <json/json.hpp>
#include <spdlog/spdlog.h>

namespace sokketter {
    /**
     * @brief converts a socket's settings to its devices.json form; found by nlohmann::json.
     * @param j receives the JSON object.
     * @param s the socket's settings.
     */
    void to_json(nlohmann::json &j, const sokketter::socket_configuration &s)
    {
        j = nlohmann::json{{"name", s.name}, {"description", s.description},
            {"configurable-reset-msec", s.configurable_reset_msec}};
    }

    /**
     * @brief reads a socket's settings from devices.json; found by nlohmann::json.
     *
     * A missing field gets an empty or zero value.
     *
     * @param j the JSON object.
     * @param s receives the socket's settings.
     */
    void from_json(const nlohmann::json &j, sokketter::socket_configuration &s)
    {
        s.name = j.value("name", "");
        s.description = j.value("description", "");
        s.configurable_reset_msec = j.value("configurable-reset-msec", 0);
    }

    /**
     * @brief how the authentication type is written in devices.json; UNKNOWN is written as null.
     */
    NLOHMANN_JSON_SERIALIZE_ENUM(sokketter::power_strip_authentication_type,
        {
            {sokketter::power_strip_authentication_type::UNKNOWN, nullptr},
            {sokketter::power_strip_authentication_type::NONE, "NONE"},
            {sokketter::power_strip_authentication_type::PASSWORD_ONLY, "PASSWORD-ONLY"},
        })

} // namespace sokketter

namespace {
    /**
     * @brief converts a stored strip to its devices.json entry.
     * @param record the stored strip.
     * @return the JSON object; the field names never change, as released files use them.
     */
    auto to_json(const stored_power_strip &record) -> nlohmann::json
    {
        return nlohmann::json{{"type", record.storage_key}, {"id", record.id},
            {"name", record.settings.name}, {"description", record.settings.description},
            {"authentication-type", record.authentication},
            {"authentication-password", record.password}, {"address", record.address},
            {"sockets", record.settings.sockets}};
    }

    /**
     * @brief reads a stored strip from its devices.json entry.
     *
     * A missing field gets an empty value; the authentication type then is UNKNOWN.
     *
     * @param j the JSON object of one entry.
     * @return the stored strip.
     */
    auto from_json(const nlohmann::json &j) -> stored_power_strip
    {
        stored_power_strip record;

        /**
         * @attention older versions wrote null for a type they did not know.
         */
        if (j.contains("type") && j["type"].is_string())
        {
            record.storage_key = j["type"].get<std::string>();
        }

        record.id = j.value("id", "");
        record.settings.name = j.value("name", "");
        record.settings.description = j.value("description", "");
        record.address = j.value("address", "");
        record.authentication =
            j.value("authentication-type", sokketter::power_strip_authentication_type::UNKNOWN);
        record.password = j.value("authentication-password", "");
        record.settings.sockets =
            j.value("sockets", std::vector<sokketter::socket_configuration>());

        return record;
    }

    /**
     * @brief tells whether a copy of devices.json with the given content already exists.
     * @param original the path of devices.json.
     * @param content the content of devices.json.
     * @return the path of a devices.json.corrupt-* file holding exactly this content; empty if
     * there is none, or the folder cannot be read.
     */
    auto existing_copy(const std::filesystem::path &original, const std::string &content)
        -> std::filesystem::path
    {
        const auto prefix = original.filename().string() + ".corrupt-";

        std::error_code error_code;
        std::filesystem::directory_iterator it(original.parent_path(), error_code);
        for (; !error_code && it != std::filesystem::directory_iterator(); it.increment(error_code))
        {
            const auto &candidate = it->path();
            if (candidate.filename().string().rfind(prefix, 0) != 0)
            {
                continue;
            }

            std::error_code size_error;
            if (std::filesystem::file_size(candidate, size_error) != content.size() || size_error)
            {
                continue;
            }

            std::ifstream file(candidate.string(), std::ios::binary);
            const std::string existing(
                (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (file.is_open() && existing == content)
            {
                return candidate;
            }
        }

        return {};
    }

    /**
     * @brief copies devices.json next to itself as devices.json.corrupt-<local time>, before a
     * session that could read only part of it may replace it.
     * @param content the content of devices.json, as read.
     * @return true if a copy with this content exists, made now or by an earlier session; false
     * if it could not be made, in which case the file must not be overwritten.
     * @attention a damaged file that is not repaired is seen again at every start: the existing
     * copy is then reused, so that the stored passwords are not copied again each time.
     */
    auto set_aside(const std::string &content) -> bool
    {
        const auto original = database_storage::path();

        const auto kept = existing_copy(original, content);
        if (!kept.empty())
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "The damaged device database is already kept as '{}'; the readable devices are "
                "used.",
                kept.string());
            return true;
        }

        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm local_time{};
#ifdef _WIN32
        localtime_s(&local_time, &now);
#else
        localtime_r(&now, &local_time);
#endif
        std::array<char, 32> stamp{};
        std::strftime(stamp.data(), stamp.size(), "%Y%m%d-%H%M%S", &local_time);

        auto copy = original;
        copy += std::string(".corrupt-") + stamp.data();
        std::error_code exists_error;
        for (int suffix = 1; std::filesystem::exists(copy, exists_error) && suffix < 100; ++suffix)
        {
            copy = original;
            copy += std::string(".corrupt-") + stamp.data() + "-" + std::to_string(suffix);
        }

        std::error_code error_code;
        if (!std::filesystem::copy_file(original, copy, error_code))
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "Failed keeping a copy of the damaged device database as '{}': {}. It is not "
                "written in this session, so changes of this session are not kept.",
                copy.string(), error_code.message());
            return false;
        }

        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "The damaged device database was kept as '{}'; the readable devices are used.",
            copy.string());
        return true;
    }
} // namespace

auto database_storage::load() -> std::optional<std::vector<stored_power_strip>>
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Restoring the device database from '{}' file.", path().string());

    std::vector<stored_power_strip> records;

    std::error_code error_code;
    if (!std::filesystem::exists(path(), error_code) && !error_code)
    {
        SPDLOG_LOGGER_INFO(
            SOKKETTER_LOGGER, "No device database file was found, skipping restoring.");
        return records;
    }

    /**
     * @attention a folder in place of the file opens without an error on macOS and reads as
     * empty, which would pass for a file that holds no data, so anything but a regular file is
     * refused before it is opened.
     */
    if (!error_code && !std::filesystem::is_regular_file(path(), error_code) && !error_code)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "The device database '{}' is not a file! It is not written in this session, so "
            "changes of this session are not kept.",
            path().string());
        return std::nullopt;
    }

    std::string content;
    {
        std::ifstream file(path().string(), std::ios::binary);
        if (!file.is_open())
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "Failed opening the device database file for reading! It is not written in this "
                "session, so changes of this session are not kept.");
            return std::nullopt;
        }

        /**
         * @attention libstdc++ opens a folder as a file and then throws from the read instead of
         * setting badbit, so a read error is caught here and treated like a bad stream.
         */
        bool is_read_failed = false;
        try
        {
            content.assign(
                std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
        catch (const std::ios_base::failure &)
        {
            is_read_failed = true;
        }

        if (is_read_failed || file.bad())
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "Failed reading the device database file! It is not written in this session, so "
                "changes of this session are not kept.");
            return std::nullopt;
        }
    }

    /**
     * @attention a file of only whitespace or zero bytes holds no data: it is what an interrupted
     * write or a power loss leaves behind, so it is treated like a missing file and replaced by
     * the next save instead of blocking every save.
     */
    if (content.find_first_not_of(std::string(" \t\r\n\0", 5)) == std::string::npos)
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
            "The device database file '{}' holds no data, starting with an empty device list.",
            path().string());
        return records;
    }

    const auto j = nlohmann::json::parse(content, nullptr, false);
    if (j.is_discarded() || !j.is_array())
    {
        /**
         * @attention nothing of the file could be read, so it is left exactly as it is: the
         * session keeps no changes, and the user can repair the file by hand.
         */
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "The device database file '{}' is not a list of devices. It is not written in this "
            "session, so changes of this session are not kept.",
            path().string());
        return std::nullopt;
    }

    bool has_unreadable_entry = false;
    for (const auto &entry : j)
    {
        /**
         * @attention a null entry was written for a strip of an unknown type by older versions;
         * it is dropped instead of becoming a device without a model.
         */
        if (entry.is_null())
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "Skipping an empty entry of the device database.");
            continue;
        }

        try
        {
            records.push_back(from_json(entry));
        }
        catch (const nlohmann::json::exception &exception)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "Skipping an unreadable entry of the device database: {}.", exception.what());
            has_unreadable_entry = true;
        }
    }

    if (has_unreadable_entry && !set_aside(content))
    {
        return std::nullopt;
    }

    return records;
}

auto database_storage::save(const std::vector<stored_power_strip> &records) -> bool
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Saving the device database to '{}' file.", path().string());

    /**
     * @attention the text is created before the file is touched: a name that is not valid UTF-8
     * makes the conversion fail, and the previous file then stays as it was.
     */
    std::string content;
    try
    {
        nlohmann::json j = nlohmann::json::array();
        for (const auto &record : records)
        {
            j.push_back(to_json(record));
        }
        content = j.dump(4);
    }
    catch (const nlohmann::json::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Failed converting the device database, the file is not written: {}.",
            exception.what());
        return false;
    }

    return replace_file(path(), content);
}

auto database_storage::path() -> std::filesystem::path
{
    return sokketter::storage_path() / "devices.json";
}
