#ifndef POWER_STRIP_BASE_H
#define POWER_STRIP_BASE_H

#pragma once

#include <devices/power_strip_model.h>
#include <libsokketter.h>

#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <functional>
#include <mutex>
#include <optional>
#include <vector>

class power_strip_base : public sokketter::power_strip
{
public:
    power_strip_base(const power_strip_model &model, persist_function persist);

    virtual bool initialize(std::shared_ptr<kommpot::device_communication> communication);

    /**
     * @brief takes over a devices.json entry; sockets the entry and the model have in common get
     * the stored settings.
     * @attention only while loading, before other threads can reach the strip.
     */
    auto restore(const stored_power_strip &record) -> void;

    /**
     * @brief the devices.json entry for this strip, including the password.
     */
    [[nodiscard]] auto record() const -> stored_power_strip;

    /**
     * @brief saves the device database this strip belongs to.
     */
    auto persist() const -> bool;

    [[nodiscard]] auto model() const -> const power_strip_model &;

    /**
     * @brief the identity: serial number of a USB strip, MAC address of a LAN strip.
     */
    [[nodiscard]] auto id() const -> std::string;

    /**
     * @brief the last known address.
     */
    [[nodiscard]] auto address() const -> std::string;

    /**
     * @brief true while the strip has a connection.
     */
    [[nodiscard]] virtual auto is_attached() const -> bool;

    [[nodiscard]] auto info() const -> sokketter::power_strip_info override;

    /**
     * @attention saves without holding the state mutex: the save reads every strip's state.
     */
    auto apply(const sokketter::power_strip_settings &settings)
        -> sokketter::operation_result override;

    /**
     * @brief tries the password on the device, then stores and saves it only if it was accepted.
     */
    auto log_in(const std::string &password) -> sokketter::operation_result override;

    /**
     * @brief forgets the stored password and saves; no device I/O.
     */
    auto log_out() -> sokketter::operation_result override;

    /**
     * @brief tries the stored password; OK for a strip that needs no login.
     */
    auto verify_login() -> sokketter::operation_result override;

    auto power(size_t socket, bool on) -> sokketter::operation_result override;

    /**
     * @attention without a known current state the target is unknown, so the strip is then not
     * switched: switching to "on" as if the socket were off could leave a socket that is on as it
     * is, or power one that should stay off.
     */
    auto toggle(size_t socket) -> sokketter::operation_result override;

    auto power_state(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief drops the connection, marking the strip as disconnected.
     * @attention the identity and the last known address are kept, so that a later search probes
     * the strip there first and searches for it again.
     */
    auto detach() -> void;

protected:
    /**
     * @brief what a strip knows about itself, apart from its sockets.
     */
    struct strip_state
    {
        std::string id = "";
        std::string address = "";
        sokketter::power_strip_authentication_type authentication =
            sokketter::power_strip_authentication_type::UNKNOWN;
        std::string password = "";
        std::string name = "Unnamed power strip";
        std::string description = "";
    };

    /**
     * @brief the connection to use for one whole operation, or nullptr while detached.
     * @attention an operation takes it once and keeps its own reference, so that a detach() during
     * the operation cannot pull the connection away from under it.
     */
    [[nodiscard]] auto communication() const -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief the stored password.
     */
    [[nodiscard]] auto password() const -> std::string;

    /**
     * @brief switches a socket.
     * @param socket zero-based and in range: the public operations check it.
     */
    virtual auto write_power(size_t socket, bool on) -> sokketter::operation_result = 0;

    /**
     * @brief reads a socket's state.
     * @param socket zero-based and in range: the public operations check it.
     */
    virtual auto read_power(size_t socket) -> sokketter::socket_reading = 0;

    /**
     * @brief tries a password on the device without storing it.
     */
    virtual auto check_password(const std::string &password) -> sokketter::operation_result = 0;

    /**
     * @brief serializes the mutable device state, which the enumeration thread mutates while the
     * GUI and worker threads read it.
     * @attention guarded members: the communication (@ref m_communication), the state
     * (@ref m_state) and the socket settings (@ref m_sockets).
     * @attention lock order: the device-specific communication mutexes are taken before this
     * mutex, never the other way around.
     */
    mutable std::mutex m_state_mutex;

    /**
     * @brief changes the state under the state mutex.
     */
    auto update_state(const std::function<void(strip_state &)> &update) -> void;

private:
    power_strip_model m_model;
    persist_function m_persist;

    strip_state m_state;

    /**
     * @brief one entry per socket of the model; the number never changes.
     */
    std::vector<sokketter::socket_configuration> m_sockets;

    std::shared_ptr<kommpot::device_communication> m_communication = nullptr;
};

#endif // POWER_STRIP_BASE_H
