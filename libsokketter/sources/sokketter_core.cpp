#include "sokketter_core.h"

#include <devices/power_strip_base.h>
#include <devices/power_strip_factory.h>
#include <devices/test_device.h>
#include <libsokketter.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <json/json.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>
#include <thread>

#ifdef _WIN32
#    include <spdlog/sinks/msvc_sink.h>
#endif

#ifdef __linux__
#    include <spdlog/sinks/syslog_sink.h>
#endif

#ifdef __APPLE__
#    include <spdlog/sinks/syslog_sink.h>
#endif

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

    initialize_logger();

    if (!kommpot::initialize())
    {
        SPDLOG_CRITICAL("Failed initializing kommpot library!");
        return false;
    }

    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);
        m_database.load();
    }

    return true;
}

auto sokketter_core::deinitialize() -> bool
{
    {
        const std::lock_guard<std::mutex> lock(m_update_check_thread_mutex);
        if (m_update_check_thread.joinable())
        {
            m_update_check_thread.join();
        }
    }

    /**
     * @brief the search thread may be blocked waiting for a kommpot completion that can no
     * longer arrive while the core is being torn down, and a queued pending request must not run
     * anymore, so the wait is cut short (and the pending request discarded) before joining the
     * thread. The flag is set and the wait notified under the completion mutex, so that the
     * search thread cannot miss the wake-up in the window between evaluating its wait predicate
     * and actually going to sleep.
     */
    {
        const std::lock_guard<std::mutex> completion_lock(m_enumeration_completion_mutex);
        m_search_thread_abort = true;
        m_enumeration_completion_cv.notify_all();
    }

    {
        const std::lock_guard<std::mutex> lock(m_search_thread_mutex);
        if (m_search_thread.joinable())
        {
            m_search_thread.join();
        }
    }

    m_search_thread_abort = false;

    /**
     * @brief wait for any ongoing device enumeration to finish before persisting or releasing
     *        the database, otherwise the enumeration thread mutates the database while it is
     *        being saved or cleared, and devices reported after the save would be lost.
     */
    kommpot::deinitialize();

    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);

        m_database.save();

        m_database.release_resources();
    }

    deinitialize_logger();

    return true;
}

auto sokketter_core::settings() noexcept -> sokketter::settings_structure
{
    return m_settings;
}

auto sokketter_core::set_settings(const sokketter::settings_structure &settings) noexcept -> void
{
    m_settings = settings;

    if (m_settings.logging_level == sokketter::logging_level::OFF)
    {
        deinitialize_logger();
    }
    else
    {
        initialize_logger();
    }
}

auto sokketter_core::save_database() -> void
{
    const std::lock_guard<std::mutex> database_lock(m_database_mutex);

    m_database.save();
}

auto sokketter_core::remove_device(std::shared_ptr<sokketter::power_strip> &device) -> void
{
    const std::lock_guard<std::mutex> database_lock(m_database_mutex);

    m_database.remove(device);
    m_database.save();
}

auto sokketter_core::devices(const sokketter::device_filter &filter)
    -> std::vector<std::shared_ptr<sokketter::power_strip>>
{
    /**
     * @brief mirrors the asynchronous path's snapshot discipline: the (blocking, multi-second)
     * network I/O runs without the database mutex held, and the mutex is taken only to read a
     * snapshot, to integrate discovered devices, and to copy the result out. Concurrent
     * lookups therefore never queue behind a network operation, and the database mutex is never
     * nested above a device's communication mutex while the network I/O runs.
     */
    std::vector<std::shared_ptr<sokketter::power_strip>> database_snapshot;
    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);
        database_snapshot = m_database.get();
    }

    /**
     * @brief stored network devices answer first at their last known addresses, the regular
     * search below is performed regardless so that new devices are always discovered. The
     * probe runs against the snapshot: it only calls into the shared device objects, without
     * touching the database vector itself.
     */
    std::set<std::string> handled_ids;
    const bool probe_changed = probe_last_known_addresses(database_snapshot, filter, handled_ids);

    if (probe_changed)
    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);
        m_database.save();
    }

    const auto supported_devices = power_strip_factory::supported_devices(filter);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Supported devices: {}.", supported_devices.size());

    auto communications = kommpot::devices(supported_devices);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Connected devices: {}.", communications.size());

    /**
     * @brief the integration of discovered devices (create_and_reattach, appending under the
     * database mutex, persisting, the detach sweep and the sorted copy-out) is identical to the
     * asynchronous path's contract, so this blocking overload delegates to
     * @ref new_devices_received rather than hand-rolling a second copy of that chore that would
     * have to be kept in lockstep. The callback here is not delivered concurrently, so a simple
     * capture of the result vector is enough.
     */
    std::vector<std::shared_ptr<sokketter::power_strip>> result;
    new_devices_received(communications, handled_ids, filter.included_types,
        [&result](std::vector<std::shared_ptr<sokketter::power_strip>> &devices_copy) {
            result = std::move(devices_copy);
        });
    return result;
}

auto sokketter_core::devices(const sokketter::device_filter &filter,
    sokketter::device_callback device_cb, sokketter::status_callback status_cb) -> void
{
    /**
     * @brief the enumeration (probing last known addresses and the kommpot search) performs
     * blocking network I/O with multi-second timeouts, so it runs on a dedicated worker thread;
     * the calling thread (e.g. the Qt GUI thread) returns immediately and results are delivered
     * through the callbacks bound to this request (the run context), so that a new request can
     * never overwrite (or race with) the callbacks of a run that is still delivering results.
     *
     * The thread mutex is the outer lock here: no lock is ever held while acquiring
     * m_search_thread_mutex except m_search_thread_mutex itself, which keeps a consistent lock
     * order with the search thread (which only ever acquires the pending mutex) and
     * deinitialize (which only ever acquires the thread mutex).
     */
    const std::lock_guard<std::mutex> thread_lock(m_search_thread_mutex);

    std::shared_ptr<enumeration_request> request;
    {
        const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);

        request = std::make_shared<enumeration_request>(
            enumeration_request{filter, std::move(device_cb), std::move(status_cb)});

        /**
         * @brief a request arriving while an enumeration is running is not dropped but stored as
         * the pending one: the latest request wins and is executed exactly once when the running
         * enumeration completes, so that a refresh request is never silently swallowed. The
         * search thread checks for a pending request under this same mutex right before clearing
         * m_search_running, so that a request arriving just as an enumeration ends cannot slip
         * through the running check and get lost.
         */
        if (m_search_running)
        {
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "Device enumeration is already running, the request will be executed as soon as "
                "the ongoing enumeration completes.");

            m_pending_request = request;
            m_has_pending_request = true;
            return;
        }

        m_search_running = true;
    }

    /**
     * @brief the previous enumeration has already finished (m_search_running was false), so
     * joining its thread is immediate and only reclaims the thread object.
     */
    if (m_search_thread.joinable())
    {
        m_search_thread.join();
    }

    m_search_thread = std::thread([this, request]() {
        std::shared_ptr<const enumeration_request> current_request = request;

        /**
         * @brief the search thread stays alive for the whole enumeration (run_enumeration
         * returns only once kommpot reported completion) and executes a request that was queued
         * meanwhile next, so that exactly one enumeration runs at a time and no request is ever
         * lost or silently swallowed.
         */
        while (true)
        {
            run_enumeration(current_request);

            const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);

            /**
             * @brief during shutdown the pending request is discarded, since its callbacks must
             * not be called anymore while the core is being torn down.
             */
            if (!m_search_thread_abort && m_has_pending_request)
            {
                current_request = std::move(m_pending_request);
                m_has_pending_request = false;
                continue;
            }

            m_has_pending_request = false;
            m_search_running = false;
            break;
        }
    });
}

auto sokketter_core::run_enumeration(
    const std::shared_ptr<const enumeration_request> &request) -> void
{
    using underlying = std::underlying_type_t<sokketter::power_strip_type>;

    /**
     * @brief identities re-attached via their last known address during this enumeration run;
     * kept per-run and shared with the kommpot callbacks, so that the set of a new run cannot
     * race with the one of a previous run whose kommpot enumeration thread may still be
     * executing.
     */
    const auto handled_ids = std::make_shared<std::set<std::string>>();

    /**
     * @brief stored devices of the types the request does not search for (e.g. a bus whose search
     * was switched off during the session) are detached, so that they show as offline and cannot
     * be used, exactly like after a restart, where they are never attached in the first place.
     * The device list is delivered right away when this changed a device's state, and always
     * when the request searches for nothing at all, since no search follows that would deliver it.
     */
    const auto included_types = static_cast<underlying>(request->filter.included_types);
    const auto excluded_types = static_cast<sokketter::power_strip_type>(
        static_cast<underlying>(sokketter::power_strip_type::ALL_DEVICES) & ~included_types);
    const bool searches_nothing =
        (included_types & static_cast<underlying>(sokketter::power_strip_type::ALL_DEVICES)) == 0;

    {
        bool has_detached_devices = false;
        std::vector<std::shared_ptr<sokketter::power_strip>> devices_copy;
        {
            const std::lock_guard<std::mutex> database_lock(m_database_mutex);

            for (const auto &device : m_database.get())
            {
                if (device &&
                    (static_cast<underlying>(device->configuration().type) &
                        static_cast<underlying>(excluded_types)) != 0 &&
                    device->is_connected())
                {
                    has_detached_devices = true;
                    break;
                }
            }

            detach_unhandled_devices(excluded_types, {});
            devices_copy = m_database.get();
        }

        if ((has_detached_devices || searches_nothing) && request->device_cb)
        {
            request->device_cb(devices_copy);
        }
    }

    if (searches_nothing)
    {
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::COMPLETED);
        }

        return;
    }

    if ((static_cast<underlying>(request->filter.included_types) &
            static_cast<underlying>(sokketter::power_strip_type::USB_DEVICES)) != 0)
    {
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
        }

        sokketter::device_filter usb_filter;
        usb_filter.included_types = sokketter::power_strip_type::USB_DEVICES;

        const auto supported_usb_devices = power_strip_factory::supported_devices(usb_filter);

        const auto usb_devices = kommpot::devices(supported_usb_devices);
        new_devices_received(usb_devices, *handled_ids, usb_filter.included_types,
            request->device_cb);

        /**
         * @brief the blocking kommpot USB search reports no statuses of its own, and the
         * asynchronous ethernet path below is the only place that forwards a COMPLETED status.
         * When the ethernet enumeration is not part of this request, report the completion here,
         * so that the caller stops showing the enumeration feedback instead of staying stuck on
         * the USB lookup status.
         */
        const bool ethernet_enumeration_follows =
            (static_cast<underlying>(request->filter.included_types) &
                static_cast<underlying>(sokketter::power_strip_type::ETHERNET_DEVICES)) != 0;

        if (!ethernet_enumeration_follows && request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::COMPLETED);
        }
    }

    if ((static_cast<underlying>(request->filter.included_types) &
            static_cast<underlying>(sokketter::power_strip_type::ETHERNET_DEVICES)) != 0)
    {
        /**
         * @brief report that the enumeration started before the (potentially slow) last known
         * address probe, so that the caller shows feedback immediately instead of only after
         * the probe times out. This is sokketter's own status (not a kommpot one), emitted
         * directly on the run's status callback.
         */
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES);
        }

        sokketter::device_filter eth_filter;
        eth_filter.included_types = sokketter::power_strip_type::ETHERNET_DEVICES;

        /**
         * @brief stored network devices answer first at their last known addresses, the regular
         * search is performed regardless so that new devices are always discovered.
         *
         * The probe performs blocking network I/O and does not modify the structure of the
         * database, so it runs against a snapshot of the stored device pointers taken under
         * the database mutex, instead of holding that mutex across the (multi-second) probe
         * and stalling concurrent lookups.
         */
        std::vector<std::shared_ptr<sokketter::power_strip>> database_snapshot;
        {
            const std::lock_guard<std::mutex> database_lock(m_database_mutex);
            database_snapshot = m_database.get();
        }

        if (probe_last_known_addresses(database_snapshot, eth_filter, *handled_ids))
        {
            const std::lock_guard<std::mutex> database_lock(m_database_mutex);
            m_database.save();
        }

        /**
         * @brief stored network devices that did not answer at their last known addresses during
         * the (fast) probe are detached right away, so that a device disconnected manually shows
         * as offline immediately instead of only after the (slow) full ethernet search completes.
         * A device that answered the probe - even at a different or normalized address - is
         * already recorded in @ref handled_ids by @ref probe_last_known_addresses and is left
         * connected; a device that did not answer is detached here and, if it comes back online,
         * reattached by the full search below.
         *
         * @attention the callback receives a copy of the device pointers taken under the same lock
         * as the detach sweep, so that the detached state is guaranteed to be visible in the
         * snapshot delivered to the caller.
         */
        std::vector<std::shared_ptr<sokketter::power_strip>> devices_copy;
        {
            const std::lock_guard<std::mutex> database_lock(m_database_mutex);
            detach_unhandled_devices(sokketter::power_strip_type::ETHERNET_DEVICES, *handled_ids);
            devices_copy = m_database.get();
        }

        if (request->device_cb)
        {
            request->device_cb(devices_copy);
        }

        const auto supported_eth_devices = power_strip_factory::supported_devices(eth_filter);

        SPDLOG_LOGGER_DEBUG(
            SOKKETTER_LOGGER, "Supported devices: {}.", supported_eth_devices.size());

        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        }

        /**
         * @brief claim a new completion generation before scheduling the asynchronous kommpot
         * search, so that the wait below observes the completion of this run only, and a late
         * completion from a previous run whose wait was abandoned cannot complete this run early.
         */
        uint64_t generation = 0;
        {
            const std::lock_guard<std::mutex> completion_lock(m_enumeration_completion_mutex);
            generation = ++m_enumeration_generation;
        }

        kommpot::devices(supported_eth_devices,
            [this, request, handled_ids](auto communications) {
                new_devices_received(communications, *handled_ids,
                    sokketter::power_strip_type::ETHERNET_DEVICES, request->device_cb);
            },
            [this, request, generation](kommpot::enumeration_status status) {
                new_status_received(status, request->status_cb);

                if (status == kommpot::enumeration_status::COMPLETED)
                {
                    const std::lock_guard<std::mutex> completion_lock(
                        m_enumeration_completion_mutex);
                    m_completed_generation = generation;
                    m_enumeration_completion_cv.notify_all();
                }
            });

        /**
         * @brief the kommpot enumeration is asynchronous and runs on kommpot's own thread, so
         * the search thread waits here for its completion instead of ending early:
         * m_search_running then covers the whole enumeration from start to finish.
         *
         * This also prevents a rerun of a debounced request from being swallowed by kommpot's
         * overlapping-enumeration guard: kommpot only releases that guard a few instructions
         * after delivering the completion status, while re-entering this point takes orders of
         * magnitude longer (the completion wait wake-up plus the last known address probe, which
         * always runs before the next kommpot search).
         *
         * The wait is cut short when the core is being deinitialized, since the communication
         * layers are about to be torn down and the completion might never arrive. The timeout is
         * a last-resort safety net, so that an enumeration that never reports completion cannot
         * wedge every later one. A wait abandoned by the timeout leaves the kommpot enumeration
         * running as a zombie whose eventual completion carries the abandoned run's generation
         * and is therefore inert for any later run; the zombie's device callback still
         * integrates safely under the database mutex.
         */
        std::unique_lock<std::mutex> completion_lock(m_enumeration_completion_mutex);
        if (!m_enumeration_completion_cv.wait_for(completion_lock,
                std::chrono::milliseconds(ENUMERATION_COMPLETION_TIMEOUT_MSECS),
                [this, generation]() {
                    return m_completed_generation == generation || m_search_thread_abort;
                }))
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "The kommpot enumeration did not report completion within {} ms, abandoning the "
                "wait.",
                ENUMERATION_COMPLETION_TIMEOUT_MSECS);
        }
    }
}

auto sokketter_core::device(const size_t &index) -> std::shared_ptr<sokketter::power_strip>
{
    const std::lock_guard<std::mutex> database_lock(m_database_mutex);

    auto &database = m_database.get();

    if (index >= database.size())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Failed creating the device - requested index {} is greater that the number of the "
            "devices ({})!",
            index, database.size());
        return nullptr;
    }

    return database[index];
}

auto sokketter_core::device(const std::string &serial_number)
    -> std::shared_ptr<sokketter::power_strip>
{
    const std::lock_guard<std::mutex> database_lock(m_database_mutex);

    auto &database = m_database.get();

    for (const auto &device : database)
    {
        if (device && device->configuration().id == serial_number)
        {
            return device;
        }
    }

    SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER, "No device found with serial number {}.", serial_number);

    return nullptr;
}

auto sokketter_core::normalize_version_string(std::string version) -> std::string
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

auto sokketter_core::parse_version_parts(const std::string &version) -> std::vector<uint32_t>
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

auto sokketter_core::is_newer_version(
    const std::string &current_version, const std::string &candidate_version) -> bool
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

auto sokketter_core::release_link() -> std::string
{
    return RELEASE_LINK;
}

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

auto sokketter_core::check_for_update_async() -> void
{
    /**
     * @attention lets tests stub out the real GitHub request.
     */
    if (std::getenv("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK") != nullptr)
    {
        return;
    }

    const std::lock_guard<std::mutex> lock(m_update_check_thread_mutex);

    if (m_update_check_running.load())
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "Skipping update check request because another check is already running.");
        return;
    }

    if (m_update_check_thread.joinable())
    {
        m_update_check_thread.join();
    }

    m_update_check_running.store(true);

    m_update_check_thread = std::thread([this]() {
        struct update_check_running_guard
        {
            std::atomic_bool &running;
            ~update_check_running_guard()
            {
                running.store(false);
            }
        };

        update_check_running_guard running_guard{m_update_check_running};

        std::string latest_version;
        const bool has_update = is_new_release_available(latest_version);
        if (!has_update && latest_version.empty())
        {
            return;
        }

        update_check_storage::cached_status result;
        result.status.checked_at = current_timestamp();
        result.status.new_version = has_update ? latest_version : std::string();
        result.latest_version = latest_version;

        const std::lock_guard<std::mutex> lock(m_update_check_storage_mutex);
        m_update_check_storage.set(result);
        m_update_check_storage.save();
    });
}

auto sokketter_core::last_update_check_status() -> sokketter::update_check_status
{
    const std::lock_guard<std::mutex> lock(m_update_check_storage_mutex);

    m_update_check_storage.load();
    auto result = m_update_check_storage.get();

    if (!result.latest_version.empty())
    {
        const auto current_version = sokketter::version().to_string();
        result.status.new_version =
            is_newer_version(current_version, result.latest_version) ? result.latest_version : "";
    }

    return result.status;
}

auto sokketter_core::is_new_release_available(std::string &latest_version) -> bool
{
    latest_version.clear();
    const auto current_version = sokketter::version().to_string();

    kommpot::http_device_identification identification;
    identification.address = RELEASE_API_HOST;
    identification.port = 443;
    identification.use_tls = true;

    auto communication = kommpot::device(identification);
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_WARN(
            SOKKETTER_LOGGER, "Failed to create the HTTP communication for update check.");
        return false;
    }

    kommpot::http_device_configuration communication_configuration;
    communication_configuration.timeout_ms = UPDATE_CHECK_TIMEOUT_MSECS;
    communication_configuration.user_agent = "sokketter";
    communication->set_configuration(communication_configuration);

    if (!communication->open())
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER, "Failed to open the HTTP session for update check.");
        return false;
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

    if (response.empty())
    {
        return false;
    }

    try
    {
        const auto json_response = nlohmann::json::parse(response);
        if (!json_response.contains("tag_name") || !json_response["tag_name"].is_string())
        {
            return false;
        }

        latest_version = json_response["tag_name"].get<std::string>();
    }
    catch (const nlohmann::json::exception &exception)
    {
        SPDLOG_LOGGER_WARN(
            SOKKETTER_LOGGER, "Failed parsing GitHub release response: {}.", exception.what());
        return false;
    }

    if (latest_version.empty())
    {
        return false;
    }

    return is_newer_version(current_version, latest_version);
}

auto sokketter_core::initialize_logger() -> void
{
    std::vector<spdlog::sink_ptr> new_sinks;

    if (m_settings.logging_callback != nullptr)
    {
        /**
         * @brief initialize only callback functionality.
         */
        auto callback_sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
            [](const spdlog::details::log_msg &msg) {
                const auto &settings = sokketter_core::instance().settings();
                if (settings.logging_callback != nullptr)
                {
                    settings.logging_callback(sokketter::callback_response_structure{
                        sokketter::logging_level(msg.level), msg.source.filename, msg.source.line,
                        msg.source.funcname, std::string(msg.payload.data(), msg.payload.size())});
                }
            });
        new_sinks.push_back(callback_sink);
    }
    else
    {
        /**
         * @brief initialize default functionality.
         */
        auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        new_sinks.push_back(console_sink);

#ifdef _WIN32
        auto msvc_qt_sink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
        new_sinks.push_back(msvc_qt_sink);
#endif

#ifdef __linux__
        auto syslog_sink =
            std::make_shared<spdlog::sinks::syslog_sink_mt>(LOGGER_NAME, 0, LOG_USER, false);
        new_sinks.push_back(syslog_sink);
#endif

#ifdef __APPLE__
        auto syslog_sink =
            std::make_shared<spdlog::sinks::syslog_sink_mt>(LOGGER_NAME, 0, LOG_USER, false);
        new_sinks.push_back(syslog_sink);
#endif
    }

    if (m_logger == nullptr)
    {
        m_logger =
            std::make_shared<spdlog::logger>(LOGGER_NAME, new_sinks.begin(), new_sinks.end());
        spdlog::register_logger(m_logger);
    }
    else
    {
        m_logger->flush();
        spdlog::drop(LOGGER_NAME);

        m_logger =
            std::make_shared<spdlog::logger>(LOGGER_NAME, new_sinks.begin(), new_sinks.end());
        spdlog::register_logger(m_logger);
    }

    SOKKETTER_LOGGER->set_level(spdlog::level::level_enum(m_settings.logging_level));
    SOKKETTER_LOGGER->set_pattern(m_settings.logging_pattern);

    kommpot::settings_structure settings;

    settings.logging_level = kommpot::logging_level(m_settings.logging_level);
    settings.logging_callback =
        std::bind(&sokketter_core::logging_callback, this, std::placeholders::_1);

    kommpot::set_settings(settings);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "A new logging session is started.");
}

auto sokketter_core::deinitialize_logger() -> void
{
    if (SOKKETTER_LOGGER == nullptr)
    {
        return;
    }

    kommpot::settings_structure settings;
    settings.logging_level = kommpot::logging_level::OFF;
    kommpot::set_settings(settings);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "The logging session is finished.");
    SOKKETTER_LOGGER->flush();
    spdlog::drop(LOGGER_NAME);
}

auto sokketter_core::logging_callback(const kommpot::callback_response_structure &response) -> void
{
    if (SOKKETTER_LOGGER == nullptr)
    {
        return;
    }

    SOKKETTER_LOGGER->log(spdlog::source_loc{response.file, response.line, response.function},
        spdlog::level::level_enum(response.level), response.message);
}

auto sokketter_core::new_devices_received(
    std::vector<std::shared_ptr<kommpot::device_communication>> communications,
    std::set<std::string> &handled_ids, sokketter::power_strip_type searched_types,
    const sokketter::device_callback &device_cb) -> void
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Connected devices: {}.", communications.size());

    /**
     * @brief this runs on an enumeration thread and performs the blocking device I/O (creating
     * the fresh devices and reattaching the stored ones) before the database mutex is taken, so
     * that concurrent lookups never queue behind it; the integration under the mutex below only
     * appends the new devices, sorts the database and saves it at most once per run.
     */
    std::vector<std::shared_ptr<sokketter::power_strip>> new_devices;
    bool needs_save = create_and_reattach(communications, handled_ids, new_devices);

    std::vector<std::shared_ptr<sokketter::power_strip>> devices_copy;
    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);

        auto &database = m_database.get();

        for (auto &device : new_devices)
        {
            needs_save |= add_new_device(std::move(device));
        }

        /**
         * Sort the database by device name.
         */
        std::sort(database.begin(), database.end(),
            [](const std::shared_ptr<sokketter::power_strip> &a,
                const std::shared_ptr<sokketter::power_strip> &b) {
                return a->configuration().name < b->configuration().name;
            });

        if (needs_save)
        {
            m_database.save();
        }

        /**
         * @brief stored devices of the searched types that did not answer during this
         * enumeration run (e.g. unplugged or powered off manually) are detached so that they
         * stop reporting themselves as connected. Their identity and last known address are kept,
         * so the next run probes them there again and re-searches for them when they come back.
         */
        detach_unhandled_devices(searched_types, handled_ids);

        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Created devices: {}.", database.size());

        devices_copy = database;
    }

    /**
     * @brief the callback is invoked without the database mutex held, with its own copy of
     * the device pointers, so that a callback that queries the database itself cannot
     * deadlock on it.
     */
    if (device_cb)
    {
        device_cb(devices_copy);
    }
}

auto sokketter_core::create_and_reattach(
    const std::vector<std::shared_ptr<kommpot::device_communication>> &communications,
    std::set<std::string> &handled_ids,
    std::vector<std::shared_ptr<sokketter::power_strip>> &new_devices) -> bool
{
    /**
     * @brief the stored devices are reached through a snapshot taken briefly under the database
     * mutex, so that the blocking device I/O below never runs while that mutex is held; the
     * probe path (probe_last_known_addresses) reattaches stored devices the same way.
     */
    std::vector<std::shared_ptr<sokketter::power_strip>> database_snapshot;
    {
        const std::lock_guard<std::mutex> database_lock(m_database_mutex);
        database_snapshot = m_database.get();
    }

    bool needs_save = false;

    for (const auto &communication : communications)
    {
        auto device = power_strip_factory::create(communication);
        if (!device)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed creating the device!");
            continue;
        }

        /**
         * @brief look for saved configuration of this device.
         */
        auto it = std::find_if(database_snapshot.begin(), database_snapshot.end(),
            [&](const std::shared_ptr<sokketter::power_strip> &item) {
                return item && item->configuration().id == device->configuration().id;
            });

        if (it == database_snapshot.end())
        {
            /**
             * @brief a first-time device: hand it to the caller, which integrates it under the
             * database mutex and persists it at most once per run.
             */
            SPDLOG_LOGGER_DEBUG(
                SOKKETTER_LOGGER, "{}: new device was successfully created!", device->to_string());

            /**
             * @brief the device answered during this run, so it is handled: the detach sweep
             * must not disconnect the freshly added device.
             */
            handled_ids.insert(device->configuration().id);

            new_devices.push_back(std::move(device));
            continue;
        }

        /**
         * @brief the device already answered at its last known address and was reattached there,
         * the communication found by the search is skipped.
         */
        if (handled_ids.count(device->configuration().id) != 0)
        {
            continue;
        }

        /**
         * @brief the check is done right before initialize() so its error message matches the
         * operation it guards; the stored device may be a type that is not a power_strip_base.
         */
        auto *baseIt = dynamic_cast<power_strip_base *>(it->get());
        if (baseIt == nullptr)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "{}: failed casting the stored device to power_strip_base!", device->to_string());
            continue;
        }

        const auto saved_address = (*it)->configuration().address;

        baseIt->initialize(communication);

        /**
         * @brief the stored device answered through this search, so it is handled for the
         * detach sweep of the run.
         */
        handled_ids.insert(device->configuration().id);

        /**
         * @brief the device was found at a different address than the last known one, the caller
         * persists the new address as the new last known address.
         */
        if ((*it)->configuration().address != saved_address)
        {
            needs_save = true;

            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: device moved to a new address '{}', the last known address is updated.",
                (*it)->to_string(), (*it)->configuration().address);
        }
    }

    return needs_save;
}

auto sokketter_core::add_new_device(std::shared_ptr<sokketter::power_strip> device) -> bool
{
    /**
     * @brief expects m_database_mutex to already be held by the caller (the synchronous devices()
     * run or new_devices_received). The identity is checked against the live database rather
     * than against the snapshot create_and_reattach worked with, so that a device integrated in
     * the meantime by another enumeration run is not duplicated.
     */
    auto &database = m_database.get();

    auto it = std::find_if(database.begin(), database.end(),
        [&](const std::shared_ptr<sokketter::power_strip> &item) {
            return item && item->configuration().id == device->configuration().id;
        });
    if (it != database.end())
    {
        return false;
    }

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
        "{}: new device was successfully added to database!", device->to_string());

    database.push_back(std::move(device));
    return true;
}

auto sokketter_core::detach_unhandled_devices(
    sokketter::power_strip_type searched_types, const std::set<std::string> &handled_ids) -> void
{
    using underlying = std::underlying_type_t<sokketter::power_strip_type>;

    auto &database = m_database.get();

    for (auto &device : database)
    {
        if (!device)
        {
            continue;
        }

        const auto configuration = device->configuration();
        if ((static_cast<underlying>(configuration.type) &
                static_cast<underlying>(searched_types)) == 0)
        {
            continue;
        }

        if (handled_ids.count(configuration.id) != 0)
        {
            continue;
        }

        /**
         * @brief the device still reports itself as connected although it did not answer
         * during this enumeration run: it was disconnected manually (unplugged or powered off),
         * so detach it and keep its identity and last known address for the next run.
         */
        if (device->is_connected())
        {
            /**
             * @brief going offline after a manual disconnect is the normal outcome of an
             * enumeration, not an anomaly, so it is logged at debug level to keep the default
             * logs clean.
             */
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: the device did not answer during the enumeration, detaching it; it stays "
                "in the database and will be probed and searched for again.",
                device->to_string());

            device->detach();
        }
    }
}

auto sokketter_core::probe_last_known_addresses(
    const std::vector<std::shared_ptr<sokketter::power_strip>> &database,
    const sokketter::device_filter &filter, std::set<std::string> &handled_ids) -> bool
{
    const auto probes = power_strip_factory::targeted_probes(database, filter);
    if (probes.empty())
    {
        return false;
    }

    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Probing {} last known address(es) of stored devices.", probes.size());

    std::vector<kommpot::device_identification> identifications;
    identifications.reserve(probes.size());
    for (const auto &probe : probes)
    {
        identifications.push_back(probe.identification);
    }

    const auto communications = kommpot::devices(identifications);

    bool needs_save = false;
    /**
     * @brief identities of stored devices whose last known address was answered by a host with
     * an unexpected identity and is already reported.
     */
    std::set<std::string> taken_over_ids;

    for (const auto &communication : communications)
    {
        if (communication == nullptr)
        {
            continue;
        }

        const auto identification_variant = communication->identification();
        const auto *identification =
            std::get_if<kommpot::http_device_identification>(&identification_variant);
        if (identification == nullptr)
        {
            continue;
        }

        /**
         * @brief the host that answered is associated with a stored probe by identity (MAC)
         * rather than by the probed address: kommpot normalizes addresses, so the answering
         * address may differ in form from the stored one, and the device may have moved to an
         * address that belongs to another stored device's probe.
         */
        auto it = std::find_if(
            probes.begin(), probes.end(), [&](const power_strip_factory::targeted_probe &probe) {
                return probe.device && probe.device->configuration().id == identification->mac;
            });
        if (it == probes.end())
        {
            /**
             * @brief a host with an unexpected identity answers at a probed address, so that
             * address has been taken over; the stored device is not reattached here and has to
             * be searched for again by the regular search.
             */
            auto taken_it = std::find_if(probes.begin(), probes.end(),
                [&](const power_strip_factory::targeted_probe &probe) {
                    return probe.identification.address == identification->address;
                });
            if (taken_it != probes.end() && taken_it->device != nullptr)
            {
                SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                    "{}: the host at the last known address '{}' has an unexpected identity '{}', "
                    "searching for the device again.",
                    taken_it->device->to_string(), identification->address, identification->mac);
                taken_over_ids.insert(taken_it->device->configuration().id);
            }
            else
            {
                SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                    "a host with the unexpected identity '{}' answered at the probed address "
                    "'{}', searching for the stored devices again.",
                    identification->mac, identification->address);
            }
            continue;
        }

        const auto &device = it->device;

        auto *base_device = dynamic_cast<power_strip_base *>(device.get());
        if (base_device == nullptr)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "{}: failed casting the device to power_strip_base!", device->to_string());
            continue;
        }

        const auto saved_address = device->configuration().address;
        if (!base_device->initialize(communication))
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "{}: failed reattaching the communication!", device->to_string());
            continue;
        }

        handled_ids.insert(device->configuration().id);

        /**
         * @brief initialize() adopts the address the host answered at, which kommpot may report
         * in a normalized form or which may be a new address the device moved to; persist the
         * changed last known address.
         */
        if (device->configuration().address != saved_address)
        {
            needs_save = true;

            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: the last known address was updated from '{}' to '{}'.", device->to_string(),
                saved_address, device->configuration().address);
        }
        else
        {
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: device answered at its last known address '{}'.", device->to_string(),
                identification->address);
        }
    }

    /**
     * @brief stored devices that were not reattached during the probe are searched for by the
     * regular search that follows it.
     */
    for (const auto &probe : probes)
    {
        if (probe.device == nullptr)
        {
            continue;
        }

        const auto id = probe.device->configuration().id;
        if (handled_ids.count(id) != 0 || taken_over_ids.count(id) != 0)
        {
            continue;
        }

        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
            "{}: device did not answer at its last known address '{}', searching for the device "
            "again.",
            probe.device->to_string(), probe.identification.address);
    }

    return needs_save;
}

auto sokketter_core::new_status_received(
    kommpot::enumeration_status status, const sokketter::status_callback &status_cb) -> void
{
    if (status_cb == nullptr)
    {
        return;
    }

    switch (status)
    {
    case kommpot::enumeration_status::ENUMERATING_USB_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
        break;
    }
    case kommpot::enumeration_status::ENUMERATING_ETHERNET_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        break;
    }
    case kommpot::enumeration_status::ENUMERATING_HTTP_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        break;
    }
    case kommpot::enumeration_status::COMPLETED: {
        status_cb(sokketter::enumeration_status::COMPLETED);
        break;
    }
    case kommpot::enumeration_status::UNKNOWN:
    default: {
        break;
    }
    }
}
