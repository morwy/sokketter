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
    /**
     * @brief creates a detached strip.
     * @param model the row of the model table the strip belongs to.
     * @param persist saves the device database the strip belongs to.
     */
    energenie_lan_strip(const power_strip_model &model, persist_function persist);

    /**
     * @brief destroys the strip and closes its connection.
     */
    ~energenie_lan_strip() override;

    /**
     * @brief attaches the strip to a connection and reads its identity.
     * @param communication the connection a search found.
     * @return true if the strip answered with its identity; false leaves it detached.
     */
    auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool override;

protected:
    /**
     * @brief switches a socket on the device.
     * @param socket zero-based and in range.
     * @param on true to switch it on, false to switch it off.
     * @return OK, or why the device could not be switched.
     */
    auto write_power(size_t socket, bool on) -> sokketter::operation_result override;

    /**
     * @brief reads a socket's state from the device.
     * @param socket zero-based and in range.
     * @return the state, or why it could not be read.
     */
    auto read_power(size_t socket) -> sokketter::socket_reading override;
    /**
     * @brief logs in with the password and out again.
     * @param password the password to try.
     * @return OK if the device accepted it; PASSWORD_REJECTED if it did not; otherwise why the
     * device could not be reached.
     */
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

    /**
     * @brief the cached socket states, one per socket.
     */
    std::vector<bool> m_socket_states;

    /**
     * @brief when the cached socket states were read.
     */
    std::chrono::steady_clock::time_point m_socket_states_time{};

    /**
     * @brief true if the cached socket states can be used.
     */
    bool m_socket_states_valid = false;

    /**
     * @brief serializes the session, the device keeps a single authenticated session at a time and
     * both the UI and the enumeration thread reach the device.
     */
    std::mutex m_communication_mutex;

    /**
     * @brief performs a single status query and refreshes the cached socket states.
     *
     * @param communication the connection to use.
     * @return OK, or why the states could not be read.
     * @attention caller must hold @ref m_communication_mutex.
     */
    auto refresh_socket_states(const std::shared_ptr<kommpot::device_communication> &communication)
        -> sokketter::operation_result;

    /**
     * @brief opens the connection, logs in, runs the action, logs out and closes, whatever the
     * outcome.
     * @param communication the connection to use.
     * @param password the password to log in with.
     * @param action may be empty, to only check the password.
     * @return the action's result if the login succeeded, otherwise why it failed.
     * @attention caller must hold @ref m_communication_mutex.
     */
    auto with_session(const std::shared_ptr<kommpot::device_communication> &communication,
        const std::string &password, const session_action &action) -> sokketter::operation_result;

    /**
     * @brief refreshes the cached socket states from a page containing the "sockstates" list.
     * @param body the page.
     * @return true if states were found and cached, false otherwise.
     */
    auto update_states_from_response(const std::string &body) -> bool;

    /**
     * @brief performs a request and drains its response body.
     * @param communication the connection to use.
     * @param type GET or POST.
     * @param resource_path the path on the device, e.g. "/login.html".
     * @param body the request body; empty for none.
     * @param response receives the response body.
     * @return true if the request was answered.
     */
    auto request(const std::shared_ptr<kommpot::device_communication> &communication,
        const kommpot::http_transfer_type &type, const std::string &resource_path,
        const std::string &body, std::string &response) -> bool;

    /**
     * @brief logs in to the web interface.
     * @param communication the connection to use.
     * @param password the password to log in with.
     * @param response receives the page the device answers with after the login.
     * @return OK; PASSWORD_REJECTED if the device answered with the login form again;
     * TRANSFER_FAILED if it did not answer.
     */
    auto login(const std::shared_ptr<kommpot::device_communication> &communication,
        const std::string &password, std::string &response) -> sokketter::operation_result;

    /**
     * @brief logs out of the web interface; a failure is ignored, as the session ends anyway.
     * @param communication the connection to use.
     */
    auto logout(const std::shared_ptr<kommpot::device_communication> &communication) -> void;

    /**
     * @brief extracts the socket states from the "sockstates = [x,x,x,x]" declaration of the status
     * page.
     * @param body the status page.
     * @return one state per socket, true for on; empty if the declaration was not found.
     */
    static auto parse_socket_states(const std::string &body) -> std::vector<bool>;
};

#endif // ENERGENIE_LAN_STRIP_H
