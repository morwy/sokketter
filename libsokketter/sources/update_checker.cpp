#include "update_checker.h"

#include <logging.h>
#include <update_check_storage.h>

#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <json/json.hpp>
#include <sstream>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

namespace {
    /**
     * @brief the host of GitHub's API.
     */
    constexpr auto RELEASE_API_HOST = "api.github.com";

    /**
     * @brief the API path of the latest release.
     */
    constexpr auto RELEASE_API_PATH = "/repos/morwy/sokketter/releases/latest";

    /**
     * @brief maximum time in milliseconds allowed for the request.
     */
    constexpr uint32_t UPDATE_CHECK_TIMEOUT_MSECS = 10000;

    /**
     * @brief size of the buffer used for draining the response.
     */
    constexpr size_t RESPONSE_CHUNK_SIZE_BYTES = 4096;

    /**
     * @brief strips a version down to digits and dots.
     * @param version e.g. "v1.2.3-beta".
     * @return e.g. "1.2.3", or "0.0.0.0" if nothing is left.
     */
    auto normalize_version_string(std::string version) -> std::string
    {
        while (!version.empty() && (version.front() == 'v' || version.front() == 'V'))
        {
            version.erase(version.begin());
        }

        std::string normalized;
        normalized.reserve(version.size());
        for (const char ch : version)
        {
            if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '.')
            {
                normalized.push_back(ch);
            }
        }

        return normalized.empty() ? "0.0.0.0" : normalized;
    }

    /**
     * @brief splits a version into its numbers.
     * @param version e.g. "v1.2.3".
     * @return at least four numbers; missing or unreadable parts are 0.
     */
    auto parse_version_parts(const std::string &version) -> std::vector<uint32_t>
    {
        std::vector<uint32_t> parts;
        std::stringstream stream(normalize_version_string(version));
        std::string part;

        while (std::getline(stream, part, '.'))
        {
            if (part.empty())
            {
                continue;
            }

            try
            {
                parts.push_back(static_cast<uint32_t>(std::stoul(part)));
            }
            catch (const std::exception &)
            {
                parts.push_back(0u);
            }
        }

        while (parts.size() < 4)
        {
            parts.push_back(0u);
        }

        return parts;
    }

    /**
     * @brief the current time, as the cache stores it.
     * @return the local time, in format YYYY-MM-DD HH:MM:SS.
     */
    auto current_timestamp() -> std::string
    {
        const auto now = std::chrono::system_clock::now();
        const std::time_t now_time = std::chrono::system_clock::to_time_t(now);

        std::tm local_time = {};
#ifdef _WIN32
        localtime_s(&local_time, &now_time);
#else
        localtime_r(&now_time, &local_time);
#endif

        std::ostringstream stream;
        stream << std::put_time(&local_time, "%Y-%m-%d %H:%M:%S");
        return stream.str();
    }

} // namespace

auto is_newer_version(const std::string &current_version, const std::string &candidate_version)
    -> bool
{
    const auto current_parts = parse_version_parts(current_version);
    const auto candidate_parts = parse_version_parts(candidate_version);

    for (size_t i = 0; i < std::max(current_parts.size(), candidate_parts.size()); ++i)
    {
        const auto current_part = i < current_parts.size() ? current_parts[i] : 0u;
        const auto candidate_part = i < candidate_parts.size() ? candidate_parts[i] : 0u;

        if (candidate_part > current_part)
        {
            return true;
        }

        if (candidate_part < current_part)
        {
            return false;
        }
    }

    return false;
}

auto fetch_latest_release() -> std::string
{
    kommpot::http_device_identification identification;
    identification.address = RELEASE_API_HOST;
    identification.port = 443;
    identification.use_tls = true;

    auto communication = kommpot::device(identification);
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_WARN(
            SOKKETTER_LOGGER, "Failed to create the HTTP communication for update check.");
        return "";
    }

    kommpot::http_device_configuration communication_configuration;
    communication_configuration.timeout_ms = UPDATE_CHECK_TIMEOUT_MSECS;
    communication_configuration.user_agent = "sokketter";
    communication->set_configuration(communication_configuration);

    if (!communication->open())
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER, "Failed to open the HTTP session for update check.");
        return "";
    }

    kommpot::http_transfer_configuration http_configuration;
    http_configuration.type = kommpot::http_transfer_type::GET;
    http_configuration.resource_path = RELEASE_API_PATH;
    http_configuration.headers = {{"Accept", "application/vnd.github+json"}};

    kommpot::transfer_configuration configuration = http_configuration;

    std::string response = "";
    if (communication->write(configuration, nullptr, 0))
    {
        const auto *performed_configuration =
            std::get_if<kommpot::http_transfer_configuration>(&configuration);

        std::array<char, RESPONSE_CHUNK_SIZE_BYTES> chunk = {};
        while (performed_configuration != nullptr &&
               communication->read(configuration, chunk.data(), chunk.size()))
        {
            response.append(chunk.data(), performed_configuration->bytes_read);
        }
    }
    else
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER, "Failed checking GitHub releases.");
    }

    communication->close();

    return response;
}

namespace {
    /**
     * @brief finds the release tag in GitHub's answer.
     * @param response GitHub's answer.
     * @return the tag, e.g. "v1.2.3", or an empty text if there is none.
     */
    auto latest_version_from(const std::string &response) -> std::string
    {
        if (response.empty())
        {
            return "";
        }

        try
        {
            const auto json_response = nlohmann::json::parse(response);
            if (!json_response.contains("tag_name") || !json_response["tag_name"].is_string())
            {
                return "";
            }

            return json_response["tag_name"].get<std::string>();
        }
        catch (const nlohmann::json::exception &exception)
        {
            SPDLOG_LOGGER_WARN(
                SOKKETTER_LOGGER, "Failed parsing GitHub release response: {}.", exception.what());
            return "";
        }
    }
} // namespace

update_checker::update_checker(fetch_function fetch)
    : m_fetch(std::move(fetch))
{}

update_checker::~update_checker()
{
    stop();
}

auto update_checker::check_async() -> void
{
    /**
     * @attention lets tests stub out the real GitHub request.
     */
    if (std::getenv("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK") != nullptr)
    {
        return;
    }

    const std::lock_guard<std::mutex> lock(m_thread_mutex);

    if (m_running.load())
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "Skipping update check request because another check is already running.");
        return;
    }

    if (m_thread.joinable())
    {
        m_thread.join();
    }

    m_running.store(true);

    m_thread = std::thread([this]() {
        struct update_check_running_guard
        {
            std::atomic_bool &running;
            ~update_check_running_guard()
            {
                running.store(false);
            }
        };

        update_check_running_guard running_guard{m_running};

        run_check();
    });
}

auto update_checker::run_check() -> void
{
    const std::string latest_version = latest_version_from(m_fetch());
    if (latest_version.empty())
    {
        return;
    }

    const bool has_update = is_newer_version(sokketter::version().to_string(), latest_version);

    update_check_storage::cached_status result;
    result.status.checked_at = current_timestamp();
    result.status.new_version = has_update ? latest_version : std::string();
    result.latest_version = latest_version;

    const std::lock_guard<std::mutex> lock(m_cache_mutex);
    update_check_storage::save(result);
}

auto update_checker::last_status() const -> sokketter::update_check_status
{
    const std::lock_guard<std::mutex> lock(m_cache_mutex);

    auto result = update_check_storage::load();

    if (!result.latest_version.empty())
    {
        const auto current_version = sokketter::version().to_string();
        result.status.new_version =
            is_newer_version(current_version, result.latest_version) ? result.latest_version : "";
    }

    return result.status;
}

auto update_checker::stop() -> void
{
    const std::lock_guard<std::mutex> lock(m_thread_mutex);

    if (m_thread.joinable())
    {
        m_thread.join();
    }
}
