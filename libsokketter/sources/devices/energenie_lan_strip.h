#ifndef ENERGENIE_LAN_STRIP_H
#define ENERGENIE_LAN_STRIP_H

#pragma once

#include <devices/power_strip_base.h>
#include <devices/power_strip_model.h>
#include <logging.h>

#include <spdlog/spdlog.h>

#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

/**
 * @brief an Energenie EG-PMxx-LAN power strip, reached over its web interface.
 */
class energenie_lan_strip : public power_strip_base
{
public:
    energenie_lan_strip(const power_strip_model &model, persist_function persist);
    ~energenie_lan_strip() override;

    auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool override;

protected:
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;
    auto read_power(size_t socket) -> sokketter::socket_reading override;
    auto check_password(const std::string &password) -> sokketter::operation_result override;

private:
    /**
     * @brief runs inside a logged-in session and gets the login page's response.
     */
    using session_action = std::function<sokketter::operation_result(std::string &response)>;

    /**
     * @brief maximum time in milliseconds allowed for connecting to and communicating with the
     * device.
     */
    static constexpr uint32_t HTTP_TIMEOUT_MSECS = 5000;

    /**
     * @brief size of the buffer used for draining a response out of the communication.
     */
    static constexpr size_t RESPONSE_CHUNK_SIZE_BYTES = 4096;

    /**
     * @brief how long cached socket states stay valid before another status query is issued.
     *
     * A single status query returns the states of every socket, so a short cache collapses the
     * burst of per-socket reads done when a device page is opened into one network round-trip.
     */
    static constexpr std::chrono::milliseconds SOCKET_STATES_CACHE_TTL{1000};

    std::vector<bool> m_socket_states;
    std::chrono::steady_clock::time_point m_socket_states_time{};
    bool m_socket_states_valid = false;

    /**
     * @brief serializes the session, the device keeps a single authenticated session at a time and
     * both the UI and the enumeration thread reach the device.
     */
    std::mutex m_communication_mutex;

    /**
     * @brief performs a single status query and refreshes the cached socket states.
     *
     * Caller must hold @ref m_communication_mutex.
     */
    auto refresh_socket_states(const std::shared_ptr<kommpot::device_communication> &communication)
        -> sokketter::operation_result;

    /**
     * @brief opens the connection, logs in, runs the action, logs out and closes, whatever the
     * outcome.
     * @param action may be empty, to only check the password.
     * @attention caller must hold @ref m_communication_mutex.
     */
    auto with_session(const std::shared_ptr<kommpot::device_communication> &communication,
        const std::string &password, const session_action &action) -> sokketter::operation_result;

    /**
     * @brief refreshes the cached socket states from a page containing the "sockstates" list.
     * @return true if states were found and cached, false otherwise.
     */
    auto update_states_from_response(const std::string &body) -> bool;

    /**
     * @brief performs a request and drains its response body.
     */
    auto request(const std::shared_ptr<kommpot::device_communication> &communication,
        const kommpot::http_transfer_type &type, const std::string &resource_path,
        const std::string &body, std::string &response) -> bool;

    auto login(const std::shared_ptr<kommpot::device_communication> &communication,
        const std::string &password, std::string &response) -> sokketter::operation_result;
    auto logout(const std::shared_ptr<kommpot::device_communication> &communication) -> void;

    /**
     * @brief extracts the socket states from the "sockstates = [x,x,x,x]" declaration of the status
     * page.
     */
    static auto parse_socket_states(const std::string &body) -> std::vector<bool>;
};

#endif // ENERGENIE_LAN_STRIP_H
