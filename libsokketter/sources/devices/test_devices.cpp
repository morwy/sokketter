#include "test_devices.h"

#include <devices/test_device.h>
#include <logging.h>

#include <charconv>
#include <cstdlib>
#include <cstring>

namespace {
    // The upper bound on the number of fake test devices that may be requested through the
    // LIBSOKKETTER_TEST_DEVICE_NUMBER environment variable. Keeps the reserve() call in
    // sokketter::devices() provably bounded.
    static constexpr size_t LIBSOKKETTER_MAX_TEST_DEVICE_NUMBER = 1000;

} // namespace

auto test_devices::requested_number() -> std::optional<size_t>
{
    const char *value = std::getenv("LIBSOKKETTER_TEST_DEVICE_NUMBER");
    if (value == nullptr)
    {
        return std::nullopt;
    }

    size_t number = 0;
    const auto *end = value + std::strlen(value);
    const auto [ptr, ec] = std::from_chars(value, end, number);
    if (ec != std::errc{} || ptr != end || number > LIBSOKKETTER_MAX_TEST_DEVICE_NUMBER)
    {
        SPDLOG_LOGGER_WARN(
            SOKKETTER_LOGGER, "Ignoring invalid LIBSOKKETTER_TEST_DEVICE_NUMBER value: {}.", value);
        return std::nullopt;
    }

    return number;
}

auto test_devices::create(size_t count) -> std::vector<std::shared_ptr<sokketter::power_strip>>
{
    std::vector<std::shared_ptr<sokketter::power_strip>> devices;
    devices.reserve(count);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Requested debug devices: {}.", count);

    for (size_t device_index = 0; device_index < count; ++device_index)
    {
        devices.push_back(std::make_shared<test_device>(device_index));
    }

    return devices;
}

auto test_devices::find(const std::string &serial_number) -> std::shared_ptr<sokketter::power_strip>
{
    const std::string test_device_prefix = "TEST_SERIAL_NUMBER_";
    if (serial_number.rfind(test_device_prefix, 0) == 0)
    {
        try
        {
            size_t index = std::stoul(serial_number.substr(test_device_prefix.length()));
            return std::make_shared<test_device>(index);
        }
        catch (const std::invalid_argument &)
        {
            SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                "Failed reading test device index from the provided serial number {}!",
                serial_number);
            return nullptr;
        }
        catch (const std::out_of_range &)
        {
            SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                "Failed reading test device index from the provided serial number {}!",
                serial_number);
            return nullptr;
        }
    }

    SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "No device was created.");

    return nullptr;
}
