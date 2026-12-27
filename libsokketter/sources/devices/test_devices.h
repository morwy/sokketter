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
     * @brief reads LIBSOKKETTER_TEST_DEVICE_NUMBER.
     * @return the number of fake strips requested, or nullopt if fakes are not used.
     */
    auto requested_number() -> std::optional<size_t>;

    /**
     * @brief creates fake strips.
     * @param count the number of strips.
     * @return the strips, numbered from 0.
     */
    auto create(size_t count) -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief creates the fake strip with the given serial number.
     * @param serial_number the serial number of a fake strip.
     * @return a new strip object, or nullptr if the serial number is not a fake strip's.
     */
    auto find(const std::string &serial_number) -> std::shared_ptr<sokketter::power_strip>;
} // namespace test_devices

#endif // TEST_DEVICES_H
