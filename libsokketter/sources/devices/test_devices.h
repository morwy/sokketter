#ifndef TEST_DEVICES_H
#define TEST_DEVICES_H

#pragma once

#include <libsokketter.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief fake strips for testing without hardware, requested with LIBSOKKETTER_TEST_DEVICE_NUMBER.
 */
namespace test_devices {
    /**
     * @brief the number of fake strips requested, or nullopt if fakes are not used.
     */
    auto requested_number() -> std::optional<size_t>;

    auto create(size_t count) -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief the fake strip with the given serial number, or nullptr.
     */
    auto find(const std::string &serial_number) -> std::shared_ptr<sokketter::power_strip>;
} // namespace test_devices

#endif // TEST_DEVICES_H
