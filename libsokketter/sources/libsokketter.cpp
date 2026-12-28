#include "libsokketter.h"

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include <database_storage.h>
#include <devices/power_strip_base.h>
#include <devices/power_strip_models.h>
#include <devices/test_devices.h>
#include <sokketter_core.h>
#include <spdlog/spdlog.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

auto sokketter::initialize() -> bool
{
    return sokketter_core::instance().initialize();
}

auto sokketter::deinitialize() -> bool
{
    return sokketter_core::instance().deinitialize();
}

auto sokketter::set_settings(const settings_structure &settings) noexcept -> void
{
    sokketter_core::instance().logging().configure(settings);
}

auto sokketter::storage_path() -> std::filesystem::path
{
    /**
     * @attention lets tests point the whole storage (device database, logs, update-check cache)
     * at a temporary directory instead of the platform-specific location.
     */
    const char *test_path = std::getenv("LIBSOKKETTER_TEST_STORAGE_PATH");
    if (test_path != nullptr && test_path[0] != '\0')
    {
        return test_path;
    }

#ifdef _WIN32
    return "C:\\ProgramData\\sokketter";
#elif __APPLE__
    return "/Users/Shared/sokketter";
#else
    return std::string(getenv("HOME")) + "/.local/share/sokketter";
#endif
}

auto sokketter::logs_path() -> std::filesystem::path
{
    return storage_path() / "logs";
}

sokketter::version_information::version_information(const uint8_t major, const uint8_t minor,
    const uint8_t micro, const uint8_t nano, std::string git_hash)
    : m_major(major)
    , m_minor(minor)
    , m_micro(micro)
    , m_nano(nano)
    , m_git_hash(std::move(git_hash))
{}

auto sokketter::version_information::major() const noexcept -> uint8_t
{
    return m_major;
}

auto sokketter::version_information::minor() const noexcept -> uint8_t
{
    return m_minor;
}

auto sokketter::version_information::micro() const noexcept -> uint8_t
{
    return m_micro;
}

auto sokketter::version_information::nano() const noexcept -> uint8_t
{
    return m_nano;
}

auto sokketter::version_information::git_hash() const noexcept -> std::string
{
    return m_git_hash;
}

auto sokketter::version_information::to_string() const noexcept -> std::string
{
    return std::to_string(m_major) + "." + std::to_string(m_minor) + "." + std::to_string(m_micro) +
           "." + std::to_string(m_nano);
}

auto sokketter::version() noexcept -> sokketter::version_information
{
    return {SOKKETTER_VERSION_MAJOR, SOKKETTER_VERSION_MINOR, SOKKETTER_VERSION_MICRO,
        SOKKETTER_VERSION_NANO, SOKKETTER_VERSION_SHA};
}

auto sokketter::release_link() -> std::string
{
    return update_checker::RELEASE_LINK;
}

auto sokketter::check_for_update_async() -> void
{
    sokketter_core::instance().updates().check_async();
}

auto sokketter::last_update_check_status() -> update_check_status
{
    return sokketter_core::instance().updates().last_status();
}

auto sokketter::operation_result_to_string(operation_result result) -> std::string
{
    switch (result)
    {
    case operation_result::OK:
        return "done";
    case operation_result::NOT_CONNECTED:
        return "the device is not connected";
    case operation_result::UNREACHABLE:
        return "the device could not be reached";
    case operation_result::TRANSFER_FAILED:
        return "the device did not answer correctly";
    case operation_result::PASSWORD_MISSING:
        return "the device needs a password, but none is stored";
    case operation_result::PASSWORD_REJECTED:
        return "the device did not accept the password";
    case operation_result::INVALID_SOCKET:
        return "the device has no such socket";
    case operation_result::NOT_SUPPORTED:
        return "the device does not support this";
    case operation_result::NOT_SAVED:
        return "done, but the change could not be saved";
    case operation_result::FORGOTTEN:
        return "the device was removed from the device list";
    }

    return "unknown result";
}

auto sokketter::power_strip_authentication_type_to_string(
    const power_strip_authentication_type &type) -> std::string
{
    switch (type)
    {
    case power_strip_authentication_type::NONE: {
        return "None";
    }
    case power_strip_authentication_type::PASSWORD_ONLY: {
        return "Password only";
    }
    default: {
        return "Unknown";
    }
    }
}

auto sokketter::power_strip::is_connected() const -> bool
{
    return info().is_connected;
}

auto sokketter::power_strip::to_string() const -> std::string
{
    const auto info = this->info();

    std::string text = info.settings.name + " (" + info.model + ", " + info.id;

    /**
     * @brief report the live connection state rather than the mere presence of an address: a
     * device that went offline keeps its last known address (so the next enumeration probes it
     * there first and searches again) but must not read as "available at ...".
     */
    if (!info.is_connected || info.address.empty())
    {
        text += ", disconnected)";
    }
    else
    {
        text += ", available at " + info.address + ")";
    }

    return text;
}

auto sokketter::device_filter::includes(device_bus bus) const -> bool
{
    switch (bus)
    {
    case device_bus::USB:
        return usb;
    case device_bus::ETHERNET:
        return ethernet;
    case device_bus::TEST:
    default:
        return true;
    }
}

auto sokketter::devices(const device_filter &filter)
    -> std::vector<std::shared_ptr<sokketter::power_strip>>
{
    if (const auto requested_number = test_devices::requested_number();
        requested_number.has_value())
    {
        return test_devices::create(*requested_number);
    }

    return sokketter_core::instance().enumerator().run(filter);
}

auto sokketter::start_device_search(
    const device_filter &filter, device_callback device_cb, status_callback status_cb) -> void
{
    if (const auto requested_number = test_devices::requested_number();
        requested_number.has_value())
    {
        auto devices = test_devices::create(*requested_number);

        /**
         * @brief either callback may be empty, as on the real search.
         */
        if (status_cb)
        {
            status_cb(enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
            status_cb(enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        }

        if (device_cb)
        {
            device_cb(devices);
        }

        if (status_cb)
        {
            status_cb(enumeration_status::COMPLETED);
        }

        return;
    }

    sokketter_core::instance().enumerator().start(filter, device_cb, status_cb);
}

auto sokketter::device(const std::string &serial_number) -> std::shared_ptr<sokketter::power_strip>
{
    if (test_devices::requested_number().has_value())
    {
        return test_devices::find(serial_number);
    }

    auto device = sokketter_core::instance().registry().find(serial_number);
    if (device == nullptr)
    {
        SPDLOG_LOGGER_WARN(
            SOKKETTER_LOGGER, "No device found with serial number {}.", serial_number);
    }

    return device;
}

auto sokketter::enumeration_status_to_string(const enumeration_status &status) noexcept
    -> std::string
{
    switch (status)
    {
    case enumeration_status::UNKNOWN: {
        return "Unknown";
    }
    case enumeration_status::LOOKING_FOR_NEW_USB_DEVICES: {
        return "Looking for the new USB devices";
    }
    case enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES: {
        return "Looking for the known Ethernet devices";
    }
    case enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES: {
        return "Looking for the new Ethernet devices";
    }
    case enumeration_status::COMPLETED: {
        return "Completed";
    }
    default:
        return "";
    }
}

auto sokketter::forget_device(const std::shared_ptr<power_strip> &device) -> operation_result
{
    return sokketter_core::instance().registry().forget(device) ? operation_result::OK
                                                                : operation_result::NOT_SAVED;
}
