#ifndef POWER_STRIP_BASE_H
#define POWER_STRIP_BASE_H

#pragma once

#include <devices/power_strip_model.h>
#include <libsokketter.h>

#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

/**
 * @brief the part every power strip shares: its state, its sockets' settings and the rules of the
 * public operations.
 *
 * Subclasses only talk to the device, through write_power(), read_power() and check_password().
 *
 * @attention the state is guarded by one mutex; see m_state_mutex for the lock order.
 */
class power_strip_base : public sokketter::power_strip
{
public:
    /**
     * @brief creates a detached strip of the given model, with default settings.
     * @param model what is fixed about the strip.
     * @param persist saves the device database the strip belongs to.
     */
    power_strip_base(const power_strip_model &model, persist_function persist);

    /**
     * @brief attaches the strip to a connection.
     *
     * Subclasses also read the strip's identity over it.
     *
     * @param communication the connection a search found.
     * @return true if the strip is attached; false for no connection, or, in a subclass, a strip
     * that does not answer.
     */
    virtual bool initialize(std::shared_ptr<kommpot::device_communication> communication);

    /**
     * @brief takes over a devices.json entry; sockets the entry and the model have in common get
     * the stored settings.
     * @param record the stored entry.
     * @attention only while loading, before other threads can reach the strip.
     * @attention the stored authentication type is ignored: whether a strip needs a login comes
     * from its model only.
     */
    auto restore(const stored_power_strip &record) -> void;

    /**
     * @brief makes the devices.json entry for this strip.
     * @return the entry, including the password.
     */
    [[nodiscard]] auto record() const -> stored_power_strip;

    /**
     * @brief saves the device database this strip belongs to.
     * @return OK if the database was written; NOT_SAVED if it was not; FORGOTTEN if the strip was
     * retired before or during the save, so that its change may not be kept.
     * @attention never call it while holding m_state_mutex: the save reads every strip's state.
     */
    auto persist() const -> sokketter::operation_result;

    /**
     * @brief what is fixed about the strip.
     * @return the strip's model.
     */
    [[nodiscard]] auto model() const -> const power_strip_model &;

    /**
     * @brief the identity: serial number of a USB strip, MAC address of a LAN strip.
     * @return the identity, or an empty text before the strip was first attached.
     */
    [[nodiscard]] auto id() const -> std::string;

    /**
     * @brief the last known address.
     * @return "USB:x" or an IP address, or an empty text if none is known.
     */
    [[nodiscard]] auto address() const -> std::string;

    /**
     * @brief tells whether the strip has a connection.
     * @return true while the strip has a connection.
     */
    [[nodiscard]] virtual auto is_attached() const -> bool;

    /**
     * @brief takes a snapshot of the strip under the state mutex.
     * @return the strip's identity, connection state and settings.
     */
    [[nodiscard]] auto info() const -> sokketter::power_strip_info override;

    /**
     * @brief replaces name, description and socket settings, then saves once.
     * @param settings the new settings, with one entry per socket of the model.
     * @return OK; INVALID_SOCKET, changing nothing, if the number of sockets differs; NOT_SAVED
     * if the change could not be written.
     * @attention saves without holding the state mutex: the save reads every strip's state.
     */
    auto apply(const sokketter::power_strip_settings &settings)
        -> sokketter::operation_result override;

    /**
     * @brief tries the password on the device, then stores and saves it only if it was accepted.
     * @param password the password to try.
     * @return OK; NOT_SUPPORTED for a strip that needs no login; NOT_SAVED if it was stored but
     * could not be written; otherwise the result of check_password().
     */
    auto log_in(const std::string &password) -> sokketter::operation_result override;

    /**
     * @brief forgets the stored password and saves; no device I/O.
     * @return OK; NOT_SUPPORTED for a strip that has no login; NOT_SAVED if it was forgotten but
     * could not be written.
     */
    auto log_out() -> sokketter::operation_result override;

    /**
     * @brief tries the stored password on the device.
     * @return OK, also for a strip that needs no login; otherwise the result of
     * check_password().
     */
    auto verify_login() -> sokketter::operation_result override;

    /**
     * @brief switches a socket on or off.
     * @param socket the socket, counted from 0.
     * @param on true to switch it on, false to switch it off.
     * @return INVALID_SOCKET for a socket the model does not have; otherwise the result of
     * write_power().
     */
    auto power(size_t socket, bool on) -> sokketter::operation_result override;

    /**
     * @brief reads the socket's state, then switches it to the other one.
     * @param socket the socket, counted from 0.
     * @return INVALID_SOCKET for a socket the model does not have; the reading's result if it is
     * not OK; TRANSFER_FAILED if the reading has no state; otherwise the result of write_power().
     * @attention without a known current state the target is unknown, so the strip is then not
     * switched: switching to "on" as if the socket were off could leave a socket that is on as it
     * is, or power one that should stay off.
     * @attention no other socket operation on this strip runs between the reading and the
     * switching.
     */
    auto toggle(size_t socket) -> sokketter::operation_result override;

    /**
     * @brief reads a socket's state.
     * @param socket the socket, counted from 0.
     * @return INVALID_SOCKET for a socket the model does not have; otherwise the result of
     * read_power().
     */
    auto power_state(size_t socket) -> sokketter::socket_reading override;

    /**
     * @brief drops the connection, marking the strip as disconnected.
     *
     * @return the dropped connection: it closes when the last reference to it goes, which must
     * happen outside any lock, so that readers of the strip never wait for the close.
     * @attention the identity and the last known address are kept, so that a later search probes
     * the strip there first and searches for it again.
     */
    [[nodiscard]] auto detach() -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief takes the strip out of service for good: every later operation returns FORGOTTEN, it
     * is never attached again, and nothing is saved for it.
     * @return the connection, detached as by detach(); release it outside any lock.
     * @attention called by the registry when the strip is forgotten or the registry is closed,
     * since an application may still hold the strip.
     */
    [[nodiscard]] auto retire() -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief whether retire() was called.
     * @return true once the strip is out of service.
     */
    [[nodiscard]] auto is_retired() const -> bool;

protected:
    /**
     * @brief what a strip knows about itself, apart from its sockets.
     */
    struct strip_state
    {
        /**
         * @brief the identity: serial number of a USB strip, MAC address of a LAN strip.
         */
        std::string id = "";

        /**
         * @brief the last known address.
         */
        std::string address = "";

        /**
         * @brief whether the strip needs a login.
         */
        sokketter::power_strip_authentication_type authentication =
            sokketter::power_strip_authentication_type::UNKNOWN;

        /**
         * @brief the stored password; only ever one the device accepted.
         */
        std::string password = "";

        /**
         * @brief name of the strip, shown to users.
         */
        std::string name = "Unnamed power strip";

        /**
         * @brief free text about the strip.
         */
        std::string description = "";
    };

    /**
     * @brief the connection to use for one whole operation, or nullptr while detached.
     * @attention an operation takes it once and keeps its own reference, so that a detach() during
     * the operation cannot pull the connection away from under it.
     * @return the connection, or nullptr while detached.
     */
    [[nodiscard]] auto communication() const -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief reads the stored password.
     * @return the stored password, or an empty text if none is stored.
     */
    [[nodiscard]] auto password() const -> std::string;

    /**
     * @brief switches a socket on the device.
     * @param socket zero-based and in range: the public operations check it.
     * @param on true to switch it on, false to switch it off.
     * @return OK, or why the device could not be switched.
     */
    virtual auto write_power(size_t socket, bool on) -> sokketter::operation_result = 0;

    /**
     * @brief reads a socket's state from the device.
     * @param socket zero-based and in range: the public operations check it.
     * @return the state, or why it could not be read.
     */
    virtual auto read_power(size_t socket) -> sokketter::socket_reading = 0;

    /**
     * @brief tries a password on the device without storing it.
     * @param password the password to try.
     * @return OK if the device accepted it, otherwise why not.
     */
    virtual auto check_password(const std::string &password) -> sokketter::operation_result = 0;

    /**
     * @brief serializes the mutable device state, which the enumeration thread mutates while the
     * GUI and worker threads read it.
     * @attention guarded members: the communication (@ref m_communication), the state
     * (@ref m_state) and the socket settings (@ref m_sockets).
     * @attention lock order: m_operation_mutex, then the device-specific communication mutexes,
     * then this mutex; never the other way around.
     */
    mutable std::mutex m_state_mutex;

    /**
     * @brief changes the state under the state mutex.
     * @param update changes the state it is given; it must not call back into the strip.
     */
    auto update_state(const std::function<void(strip_state &)> &update) -> void;

private:
    /**
     * @brief serializes the socket operations of this strip, so that toggle() reads and switches
     * without another operation in between.
     * @attention lock order: taken before the communication mutexes and m_state_mutex.
     */
    std::mutex m_operation_mutex;

    /**
     * @brief set by retire(); never cleared.
     */
    std::atomic_bool m_retired = false;

    /**
     * @brief checks a socket index against the model, and logs if it is out of range.
     * @param socket the socket, counted from 0.
     * @return true if the model has that socket.
     */
    [[nodiscard]] auto is_valid_socket(size_t socket) const -> bool;

    /**
     * @brief what is fixed about the strip.
     */
    power_strip_model m_model;

    /**
     * @brief saves the device database the strip belongs to.
     */
    persist_function m_persist;

    /**
     * @brief what the strip knows about itself, apart from its sockets.
     */
    strip_state m_state;

    /**
     * @brief one entry per socket of the model; the number never changes.
     */
    std::vector<sokketter::socket_configuration> m_sockets;

    /**
     * @brief the connection, or nullptr while detached.
     */
    std::shared_ptr<kommpot::device_communication> m_communication = nullptr;
};

#endif // POWER_STRIP_BASE_H
