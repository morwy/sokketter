#include "test_device.h"

#include <cstdlib>
#include <logging.h>
#include <map>
#include <spdlog/spdlog.h>

/**
 * @brief socket on/off states keyed by serial number, so that separate test_device instances
 * created for the same device share the last recorded states within a single process.
 * @attention guarded by gs_socket_states_mutex: the GUI thread toggles sockets while the UI
 * worker pool reads the states through socket_status().
 */
static std::map<std::string, std::vector<bool>> gs_socket_states;
static std::mutex gs_socket_states_mutex;

auto test_device::fake_model() -> const power_strip_model &
{
    static const power_strip_model model{"TEST-DEVICE", "TEST DEVICE", sokketter::device_bus::TEST,
        sokketter::power_strip_authentication_type::UNKNOWN, 4};

    return model;
}

/**
 * @attention fake strips are never stored, so saving one writes nothing. With
 * LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS set, every save reports a failure instead, so that the
 * handling of a change that could not be saved can be exercised without a broken storage.
 */
test_device::test_device(const size_t &index)
    : power_strip_base(fake_model(),
          []() { return std::getenv("LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS") == nullptr; })
    , m_index(index)
{
    m_serial_number = "TEST_SERIAL_NUMBER_" + std::to_string(m_index);

    strip_state basic_state;
    basic_state.id = m_serial_number;
    basic_state.name = "Test Device " + std::to_string(m_index);
    basic_state.address = "TEST_ADDRESS_" + std::to_string(m_index);
    basic_state.authentication = fake_model().authentication;

    /**
     * @attention opt-in fake authentication: when LIBSOKKETTER_TEST_DEVICE_PASSWORD is set, the
     * device advertises PASSWORD_ONLY authentication and check_password() validates against the
     * variable's value, so authentication flows (login/logout) can be exercised without real
     * hardware. The variable is re-read on every construction, letting tests change the behavior
     * between enumerations within one process.
     */
    const char *authentication_password = std::getenv("LIBSOKKETTER_TEST_DEVICE_PASSWORD");
    if (authentication_password != nullptr)
    {
        m_authentication_password = authentication_password;
        basic_state.authentication = sokketter::power_strip_authentication_type::PASSWORD_ONLY;
    }

    update_state([&basic_state](strip_state &state) { state = basic_state; });

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: construction.", this->to_string());

    {
        const std::lock_guard<std::mutex> states_lock(gs_socket_states_mutex);

        if (gs_socket_states[m_serial_number].size() != fake_model().socket_count)
        {
            gs_socket_states[m_serial_number].resize(fake_model().socket_count, false);
        }
    }
}

test_device::~test_device()
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: destruction.", this->to_string());
}

auto test_device::is_attached() const -> bool
{
    return true;
}

auto test_device::check_password(const std::string &password) -> sokketter::operation_result
{
    /**
     * @attention without an opt-in password the fake device refuses authentication; with one, the
     * password must match the value the environment variable provided at construction.
     */
    if (!m_authentication_password)
    {
        return sokketter::operation_result::NOT_SUPPORTED;
    }

    return password == *m_authentication_password ? sokketter::operation_result::OK
                                                  : sokketter::operation_result::PASSWORD_REJECTED;
}

auto test_device::write_power(size_t socket, bool on) -> sokketter::operation_result
{
    const size_t index = socket + 1;
    const bool is_toggled = on;

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: powering socket {} {}.", this->to_string(), index,
        is_toggled ? "on" : "off");

    {
        const std::lock_guard<std::mutex> states_lock(gs_socket_states_mutex);

        gs_socket_states[m_serial_number][index - 1] = is_toggled;
    }

    return sokketter::operation_result::OK;
}

auto test_device::read_power(size_t socket) -> sokketter::socket_reading
{
    const size_t index = socket + 1;

    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "{}: checking socket {} status.", this->to_string(), index);

    /**
     * @attention with the opt-in fake authentication the device behaves like a LAN strip, which
     * logs in for every status query: without the matching stored password the read fails.
     */
    if (m_authentication_password)
    {
        const auto result = check_password(password());
        if (result != sokketter::operation_result::OK)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "{}: no valid password provided for reading socket states.", this->to_string());
            return {result, std::nullopt};
        }
    }

    const std::lock_guard<std::mutex> states_lock(gs_socket_states_mutex);

    return {sokketter::operation_result::OK,
        static_cast<bool>(gs_socket_states[m_serial_number][index - 1])};
}
