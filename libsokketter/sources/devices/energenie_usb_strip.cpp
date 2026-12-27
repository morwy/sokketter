#include "energenie_usb_strip.h"

#include <array>
#include <iomanip>
#include <logging.h>
#include <spdlog/spdlog.h>
#include <sstream>

std::mutex energenie_usb_strip::m_usb_communication_mutex;

/**
 * @attention interaction with device is based on the protocol described in pysispm project.
 * @link https://github.com/xypron/pysispm/blob/master/sispm/__init__.py
 */
energenie_usb_strip::energenie_usb_strip(const power_strip_model &model, persist_function persist)
    : power_strip_base(model, std::move(persist))
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "{}: constructed object {}.", __FUNCTION__, static_cast<void *>(this));
}

energenie_usb_strip::~energenie_usb_strip()
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: destructed object {}.", this->to_string(),
        static_cast<void *>(this));
}

auto energenie_usb_strip::initialize(std::shared_ptr<kommpot::device_communication> communication)
    -> bool
{
    std::lock_guard<std::mutex> lock(m_usb_communication_mutex);

    if (!power_strip_base::initialize(communication))
    {
        return false;
    }

    /**
     * Read device serial number from device since it is not available in USB descriptor.
     */
    if (!communication->open())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed opening the device communication!", this->to_string());
        return false;
    }

    kommpot::control_transfer_configuration configuration;
    configuration.request_type = 0xa1;
    configuration.request = 0x01;
    configuration.value = 0x0301;
    configuration.index = 0;

    std::array<uint8_t, 5> serial_number_raw = {0};

    const bool is_read_succeed =
        communication->read(configuration, serial_number_raw.data(), serial_number_raw.size());

    communication->close();

    if (!is_read_succeed)
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed reading the device serial number!", this->to_string());
        return false;
    }

    std::ostringstream serial_number;
    for (auto it = serial_number_raw.begin(); it != serial_number_raw.end(); ++it)
    {
        serial_number << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(*it);
        if (it != serial_number_raw.end() - 1)
        {
            serial_number << ":";
        }
    }

    const auto &identification_variant = communication->identification();
    const auto *identification =
        std::get_if<kommpot::usb_device_identification>(&identification_variant);
    if (identification == nullptr)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Provided identification is not USB.");
        return false;
    }

    update_state([&serial_number, identification](strip_state &state) {
        state.id = serial_number.str();
        state.address = std::string("USB:") + identification->port;
    });

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: initialization.", this->to_string());

    return true;
}

auto energenie_usb_strip::check_password(const std::string & /*password*/)
    -> sokketter::operation_result
{
    /**
     * @attention authentication is not required for USB-based Energenie devices.
     */
    return sokketter::operation_result::OK;
}

auto energenie_usb_strip::write_power(size_t socket, bool on) -> sokketter::operation_result
{
    const size_t index = socket + 1;
    const bool is_toggled = on;

    std::lock_guard<std::mutex> lock(m_usb_communication_mutex);

    const auto communication = this->communication();
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "{}: skipping powering socket due to disconnected status.", this->to_string(), index);
        return sokketter::operation_result::NOT_CONNECTED;
    }

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: powering socket {} {}.", this->to_string(), index,
        is_toggled ? "on" : "off");

    kommpot::control_transfer_configuration configuration;
    configuration.request_type = 0x21;
    configuration.request = 0x09;
    configuration.value = 0x0300 + 3 * index;
    configuration.index = 0;

    std::array<uint8_t, 5> buffer = {uint8_t(3 * index), 0x00, 0x00, 0x00, 0x00};
    if (is_toggled)
    {
        buffer = {uint8_t(3 * index), 0x03, 0x00, 0x00, 0x00};
    }

    if (!communication->open())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed opening the device communication!", this->to_string());
        return sokketter::operation_result::UNREACHABLE;
    }

    const bool is_operation_succeed =
        communication->write(configuration, buffer.data(), buffer.size());

    communication->close();

    if (!is_operation_succeed)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: failed writing the command!", this->to_string());
        return sokketter::operation_result::TRANSFER_FAILED;
    }

    return sokketter::operation_result::OK;
}

auto energenie_usb_strip::read_power(size_t socket) -> sokketter::socket_reading
{
    const size_t index = socket + 1;

    std::lock_guard<std::mutex> lock(m_usb_communication_mutex);

    const auto communication = this->communication();
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "{}: skipping checking socket status due to disconnected status.", this->to_string(),
            index);
        return {sokketter::operation_result::NOT_CONNECTED, std::nullopt};
    }

    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "{}: checking socket {} status.", this->to_string(), index);

    kommpot::control_transfer_configuration configuration;
    configuration.request_type = 0xa1;
    configuration.request = 0x01;
    configuration.value = 0x0300 + 3 * index;
    configuration.index = 0;

    std::array<uint8_t, 5> buffer = {uint8_t(3 * index), 0x03, 0x00, 0x00, 0x00};

    if (!communication->open())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed opening the device communication!", this->to_string());
        return {sokketter::operation_result::UNREACHABLE, std::nullopt};
    }

    const bool is_operation_succeed =
        communication->read(configuration, buffer.data(), buffer.size());

    communication->close();

    if (!is_operation_succeed)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: failed reading the status!", this->to_string());
        return {sokketter::operation_result::TRANSFER_FAILED, std::nullopt};
    }

    return {sokketter::operation_result::OK, bool(1 & buffer[1])};
}
