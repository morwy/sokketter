#include <database_storage.h>

#include <file_replace.h>
#include <logging.h>

#include <fstream>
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
} // namespace

auto database_storage::load() -> std::optional<std::vector<stored_power_strip>>
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Restoring the device database from '{}' file.", path().string());

    std::vector<stored_power_strip> records;

    if (!std::filesystem::exists(path()))
    {
        SPDLOG_LOGGER_INFO(
            SOKKETTER_LOGGER, "No device database file was found, skipping restoring.");
        return records;
    }

    std::ifstream file(path().string());
    if (!file.is_open())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Failed opening the device database file for reading! It is not written in this "
            "session, so changes of this session are not kept.");
        return std::nullopt;
    }

    try
    {
        nlohmann::json j;
        file >> j;

        if (!j.is_array())
        {
            throw nlohmann::json::type_error::create(302, "the device database is not a list", &j);
        }

        for (const auto &entry : j)
        {
            /**
             * @attention a null entry was written for a strip of an unknown type by older
             * versions; it is dropped instead of becoming a device without a model.
             */
            if (entry.is_null())
            {
                SPDLOG_LOGGER_ERROR(
                    SOKKETTER_LOGGER, "Skipping an empty entry of the device database.");
                continue;
            }

            records.push_back(from_json(entry));
        }
    }
    catch (const nlohmann::json::exception &exception)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Failed restoring the device database from '{}' file: {}. Starting with an empty "
            "database.",
            path().string(), exception.what());
        records.clear();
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
