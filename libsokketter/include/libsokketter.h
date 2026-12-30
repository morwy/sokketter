#ifndef LIBSOKKETTER_H
#define LIBSOKKETTER_H

#pragma once

#include "export_definitions.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sokketter {
    /**
     * @brief initializes sokketter library.
     *
     * Creates the storage folders, starts logging, prepares the device search and loads the
     * stored power strips from devices.json. If devices.json exists but cannot be read, or is
     * not a list of devices, the library still works, but keeps no changes and never overwrites
     * the file. If only some of its entries cannot be read, the file is first copied to
     * devices.json.corrupt-<local time>, the readable strips are used, and the unreadable ones
     * are dropped from devices.json at the next save.
     *
     * @return true in case of success, false if the storage folders or the device search could
     * not be set up.
     * @attention This function should be called before any other functions of the library.
     */
    auto EXPORTED initialize() -> bool;

    /**
     * @brief deinitializes sokketter library.
     *
     * Stops the device search and the update check, releases the power strips and stops logging.
     * Nothing is saved here: every lasting change is saved when it is made, and reports
     * NOT_SAVED at once if it cannot be. A running device search ends at its next step; a
     * kommpot search or last known address probe it is in cannot be cut short and is waited
     * for, which can take as long as one network search.
     *
     * @return true if devices.json was read, or did not exist yet, when the library was
     * initialized. False if it could not be read, so that it was left as it was and no change of
     * the session was kept; also false if its damaged entries could not be copied aside, if
     * initialize() failed or was never called, and for a second call.
     * @attention This function should be called after all other functions of the library, and
     * never from a search callback, which it waits for.
     * @attention strips an application still holds report FORGOTTEN afterwards.
     * @attention initialize() and deinitialize() must not run while other threads call the
     * library; every other function may be called from any thread.
     */
    auto EXPORTED deinitialize() -> bool;

    /**
     * @brief path to the folder where all related files are stored.
     *
     * The folder holds devices.json, the update check cache and the logs.
     *
     * @return the platform storage folder, e.g. C:\\ProgramData\\sokketter on Windows.
     */
    auto EXPORTED storage_path() -> std::filesystem::path;

    /**
     * @brief states levels of logging.
     *
     * A message is passed on if its level is at least the configured one; OFF passes nothing.
     */
    enum class logging_level : uint8_t
    {
        /**
         * @brief the most detailed messages, e.g. every transfer.
         */
        TRACE = 0,

        /**
         * @brief messages that help finding a fault.
         */
        DEBUG = 1,

        /**
         * @brief normal events, e.g. a device that was found.
         */
        INFO = 2,

        /**
         * @brief unexpected events the library recovers from.
         */
        WARN = 3,

        /**
         * @brief failed operations.
         */
        ERR = 4,

        /**
         * @brief failures the library cannot recover from.
         */
        CRIT = 5,

        /**
         * @brief no messages at all.
         */
        OFF = 6
    };

    /**
     * @brief one log message, as handed to the logging callback.
     */
    struct EXPORTED callback_response_structure
    {
        /**
         * @brief the level of the message.
         */
        sokketter::logging_level level = sokketter::logging_level::ERR;

        /**
         * @brief the source file the message comes from, or nullptr if unknown.
         */
        const char *file = nullptr;

        /**
         * @brief the line in the source file, or 0 if unknown.
         */
        int line = 0;

        /**
         * @brief the function the message comes from, or nullptr if unknown.
         */
        const char *function = nullptr;

        /**
         * @brief the message, formatted with the logging pattern.
         */
        std::string message = "";
    };

    /**
     * @brief settings of the library's logging.
     */
    struct EXPORTED settings_structure
    {
        /**
         * @brief the lowest level that is passed to the callback.
         */
        sokketter::logging_level logging_level = sokketter::logging_level::ERR;

        /**
         * @brief receives every message at or above the level; with nullptr they go to the
         * console instead, plus the debugger output on Windows and the system log on Linux and
         * macOS.
         */
        std::function<void(callback_response_structure)> logging_callback = nullptr;

        /**
         * @brief the spdlog pattern messages are formatted with.
         */
        std::string logging_pattern = "%+";
    };

    /**
     * @brief sets the new logging settings of the library.
     *
     * The settings apply at once, also before initialize(), and are kept for later sessions of
     * the same process.
     *
     * @param settings the new settings.
     */
    auto EXPORTED set_settings(const settings_structure &settings) noexcept -> void;

    /**
     * @brief structure containing version of sokketter library.
     */
    struct EXPORTED version_information
    {
    public:
        /**
         * @brief creates a version.
         * @param major the major version.
         * @param minor the minor version.
         * @param micro the micro version.
         * @param nano the nano version.
         * @param git_hash the short hash of the last Git commit.
         */
        version_information(const uint8_t major, const uint8_t minor, const uint8_t micro,
            const uint8_t nano, std::string git_hash);

        /**
         * @brief gets the major version.
         * @return the major version.
         */
        [[nodiscard]] auto major() const noexcept -> uint8_t;

        /**
         * @brief gets the minor version.
         * @return the minor version.
         */
        [[nodiscard]] auto minor() const noexcept -> uint8_t;

        /**
         * @brief gets the micro version.
         * @return the micro version.
         */
        [[nodiscard]] auto micro() const noexcept -> uint8_t;

        /**
         * @brief gets the nano version.
         * @return the nano version.
         */
        [[nodiscard]] auto nano() const noexcept -> uint8_t;

        /**
         * @brief gets short hash of last Git commit.
         * @return the short hash.
         */
        [[nodiscard]] auto git_hash() const noexcept -> std::string;

        /**
         * @brief creates string based on structure parameters.
         * @return string in format major.minor.micro.nano.
         */
        [[nodiscard]] auto to_string() const noexcept -> std::string;

    private:
        /**
         * @brief the major version.
         */
        uint8_t m_major = 0;

        /**
         * @brief the minor version.
         */
        uint8_t m_minor = 0;

        /**
         * @brief the micro version.
         */
        uint8_t m_micro = 0;

        /**
         * @brief the nano version.
         */
        uint8_t m_nano = 0;

        /**
         * @brief states short hash of last Git commit.
         */
        std::string m_git_hash = "";
    };

    /**
     * @brief gets current version of sokketter library.
     * @return version structure.
     */
    auto EXPORTED version() noexcept -> version_information;

    /**
     * @brief gets the URL of the latest sokketter release.
     * @return release URL.
     */
    auto EXPORTED release_link() -> std::string;

    /**
     * @brief cached result of the latest background update check.
     */
    struct EXPORTED update_check_status
    {
        /**
         * @brief date and time of the check, in format YYYY-MM-DD HH:MM:SS.
         *
         * Empty when no update check was performed yet.
         */
        std::string checked_at = "";

        /**
         * @brief latest available version string.
         *
         * Empty when no newer release was found.
         */
        std::string new_version = "";
    };

    /**
     * @brief starts a background check for a newer release and persists the result to disk.
     *
     * Does nothing while a check is already running.
     *
     * @attention the check runs on a background thread; deinitialize() waits for it to finish.
     */
    auto EXPORTED check_for_update_async() -> void;

    /**
     * @brief gets the result of the last background update check performed via
     * check_for_update_async().
     *
     * The cached result is judged against this library's version, so a release that is not newer
     * than the running library is not reported.
     *
     * @return cached update check status, empty new_version when no update was found.
     */
    auto EXPORTED last_update_check_status() -> update_check_status;

    /**
     * @brief structure containing configuration parameters of the specific socket.
     */
    struct EXPORTED socket_configuration
    {
        /**
         * @brief name of the socket, shown to users.
         */
        std::string name = "Unnamed socket";

        /**
         * @brief free text about the socket.
         */
        std::string description = "";

        /**
         * @brief configurable reset timeout in milliseconds.
         * @attention 0 means disabled.
         */
        uint32_t configurable_reset_msec = 0;
    };

    /**
     * @brief the outcome of an operation on a power strip.
     *
     * Every operation tells why it failed, so that an application can show a fitting message.
     */
    enum class [[nodiscard]] operation_result : uint8_t
    {
        /**
         * @brief the operation succeeded.
         */
        OK = 0,

        /**
         * @brief the device is detached.
         */
        NOT_CONNECTED = 1,

        /**
         * @brief opening the connection failed.
         */
        UNREACHABLE = 2,

        /**
         * @brief the device was opened, but did not answer or answered nonsense.
         */
        TRANSFER_FAILED = 3,

        /**
         * @brief the device needs a login, but no password is stored.
         */
        PASSWORD_MISSING = 4,

        /**
         * @brief the device did not accept the password.
         */
        PASSWORD_REJECTED = 5,

        /**
         * @brief the strip has no socket with that index, or the number of sockets does not
         * match.
         */
        INVALID_SOCKET = 6,

        /**
         * @brief log_in or log_out on a device that has no login.
         */
        NOT_SUPPORTED = 7,

        /**
         * @brief the change took effect, but could not be written to the storage.
         *
         * The change stays in memory until the process ends. It is kept only if a later change
         * of any strip is saved, which never happens while devices.json could not be read.
         */
        NOT_SAVED = 8,

        /**
         * @brief the strip was forgotten with forget_device(), or the library was deinitialized,
         * before or during the call: a change it made is not reported as kept. A strip found again
         * by devices() or device() is a new object; compare strips by info().id.
         */
        FORGOTTEN = 9
    };

    /**
     * @brief describes an operation's outcome in words an application can show to its user.
     * @param result the outcome.
     * @return one sentence without a final period, e.g. "the device did not accept the password".
     */
    auto EXPORTED operation_result_to_string(operation_result result) -> std::string;

    /**
     * @brief tells whether an operation took effect on the device.
     * @param result the outcome.
     * @return true for OK and for NOT_SAVED, whose change took effect but was not written to the
     * storage; false otherwise.
     * @attention meant for power() and toggle(), which never return NOT_SAVED. For apply(),
     * log_in() and log_out(), whose only lasting effect is the saved change, check for OK: a
     * NOT_SAVED change is kept only if a later change is saved before the process ends.
     */
    [[nodiscard]] constexpr auto succeeded(operation_result result) noexcept -> bool
    {
        return result == operation_result::OK || result == operation_result::NOT_SAVED;
    }

    /**
     * @brief the outcome of reading a socket's state.
     */
    struct [[nodiscard]] socket_reading
    {
        /**
         * @brief whether the state could be read, and if not, why.
         */
        operation_result result = operation_result::NOT_CONNECTED;

        /**
         * @brief true if the socket is on.
         * @attention set only if result is OK.
         */
        std::optional<bool> is_on;
    };

    /**
     * @brief how a power strip is reached.
     */
    enum class device_bus : uint8_t
    {
        /**
         * @brief a fake strip for testing without hardware.
         * @attention with LIBSOKKETTER_TEST_DEVICE_NUMBER set to a count from 0 to 1000 (any
         * other value is ignored with a warning), devices(), device() and start_device_search()
         * return only fake strips: devices() never waits for a search, device() returns a new
         * fake strip for any TEST_SERIAL_NUMBER_<n>, and start_device_search() reports at once on
         * the calling thread, whatever the filter. Fake strips are stored nowhere, are never
         * forgotten, and do not depend on initialize() or deinitialize().
         */
        TEST = 0,

        /**
         * @brief a strip connected over USB.
         */
        USB = 1,

        /**
         * @brief a strip reached over the network.
         */
        ETHERNET = 2
    };

    /**
     * @brief the enum specifying supported authentication types for the power strip.
     * @attention not all power strips have authentication.
     */
    enum class power_strip_authentication_type
    {
        /**
         * @brief not known yet, e.g. for an entry stored before the field existed.
         */
        UNKNOWN = 0,

        /**
         * @brief the strip needs no login.
         */
        NONE = 1,

        /**
         * @brief the strip needs a password.
         */
        PASSWORD_ONLY = 2
    };

    /**
     * @brief converts power_strip_authentication_type to a readable string value.
     * @param type of power strip authentication.
     * @return the readable name of the type.
     */
    auto EXPORTED power_strip_authentication_type_to_string(
        const power_strip_authentication_type &type) -> std::string;

    /**
     * @brief what the user decides about a power strip: its names and its sockets' settings.
     */
    struct EXPORTED power_strip_settings
    {
        /**
         * @brief name of the power strip; printed and stored for a newly found strip.
         */
        std::string name = "Unnamed power strip";

        /**
         * @brief free text about the power strip.
         */
        std::string description = "";

        /**
         * @brief one entry per socket, counted from 0.
         */
        std::vector<socket_configuration> sockets;
    };

    /**
     * @brief a snapshot of a power strip; the library never accepts one back.
     */
    struct EXPORTED power_strip_info
    {
        /**
         * @brief the identity: serial number of a USB strip, MAC address of a LAN strip.
         */
        std::string id = "";

        /**
         * @brief the last known address, "USB:x" or an IP address.
         *
         * A LAN strip is probed there first in the next session and re-attached only if its MAC
         * address still matches.
         */
        std::string address = "";

        /**
         * @brief the display name of the model, e.g. "Gembird SIS-PM".
         */
        std::string model = "";

        /**
         * @brief how the strip is reached.
         */
        device_bus bus = device_bus::TEST;

        /**
         * @brief whether the strip needs a login.
         */
        power_strip_authentication_type authentication = power_strip_authentication_type::UNKNOWN;

        /**
         * @brief true if no login is needed, or a password is stored.
         * @attention a stored password is not necessarily still accepted; verify_login() checks.
         */
        bool has_valid_credentials = false;

        /**
         * @brief true while the strip has a connection.
         */
        bool is_connected = false;

        /**
         * @brief the names and socket settings.
         */
        power_strip_settings settings;
    };

    /**
     * @brief one power strip, as an application uses it.
     * @attention every member may be called from any thread. The operations block on device I/O;
     * info() and is_connected() never do.
     * @attention sockets are counted from 0, as in info().settings.sockets.
     * @attention once the strip is forgotten, or the library is deinitialized, every operation
     * returns FORGOTTEN and the strip is disconnected; info() still describes it.
     */
    class EXPORTED power_strip
    {
    public:
        /**
         * @brief destroys the strip and closes its connection.
         */
        virtual ~power_strip() = default;

        /**
         * @brief not copyable: a strip stands for one physical device.
         */
        power_strip(const power_strip &) = delete;

        /**
         * @brief not copyable: a strip stands for one physical device.
         */
        auto operator=(const power_strip &) -> power_strip & = delete;

        /**
         * @brief takes a snapshot of the strip.
         * @return the strip's identity, connection state and settings at the time of the call.
         */
        [[nodiscard]] virtual auto info() const -> power_strip_info = 0;

        /**
         * @brief tells whether the strip has a connection.
         * @return info().is_connected.
         */
        [[nodiscard]] auto is_connected() const -> bool;

        /**
         * @brief describes the strip in one line.
         * @return "NAME (MODEL, ID, available at ADDRESS)" while connected, otherwise
         * "NAME (MODEL, ID, disconnected)"; also "disconnected" while no address is known.
         */
        [[nodiscard]] auto to_string() const -> std::string;

        /**
         * @brief replaces name, description and socket settings, then saves once.
         * @param settings the new settings, with one entry per socket of the strip.
         * @return OK; INVALID_SOCKET, changing nothing, if the number of sockets differs from the
         * device's; NOT_SAVED if the change took effect but could not be written; FORGOTTEN
         * if the strip was forgotten before or during the call.
         */
        virtual auto apply(const power_strip_settings &settings) -> operation_result = 0;

        /**
         * @brief tries the password; stores and saves it only if the device accepted it.
         * @param password the password to try.
         * @return OK; PASSWORD_REJECTED, storing nothing, if the device did not accept it;
         * NOT_SAVED if it was accepted and stored but could not be written; FORGOTTEN if the
         * strip was forgotten before or during the call; NOT_SUPPORTED for a strip that needs no
         * login; otherwise why the device could not be reached.
         */
        virtual auto log_in(const std::string &password) -> operation_result = 0;

        /**
         * @brief forgets the stored password; no device I/O.
         * @return OK; NOT_SAVED if the password was forgotten but that could not be written;
         * FORGOTTEN if the strip was forgotten before or during the call; NOT_SUPPORTED for a strip
         * that has no login.
         */
        virtual auto log_out() -> operation_result = 0;

        /**
         * @brief tries the stored password on the device.
         * @return OK, also for a strip that needs no login; PASSWORD_REJECTED if the device did
         * not accept it, also when no password is stored; otherwise why the device could not be
         * reached.
         */
        virtual auto verify_login() -> operation_result = 0;

        /**
         * @brief switches a socket on or off.
         * @param socket the socket, counted from 0.
         * @param on true to switch it on, false to switch it off.
         * @return OK; INVALID_SOCKET for a socket the strip does not have; PASSWORD_MISSING for
         * a strip that needs a login while no password is stored; otherwise why the device could
         * not be switched.
         */
        virtual auto power(size_t socket, bool on) -> operation_result = 0;

        /**
         * @brief reads the socket's state, then switches it to the other one.
         * @param socket the socket, counted from 0.
         * @return OK; INVALID_SOCKET for a socket the strip does not have; the reading's result
         * if the state could not be read: without it the strip is not switched, as the target
         * state would be unknown.
         * @attention no other socket operation on this strip runs between the reading and the
         * switching, so two toggles from different threads always switch the socket twice.
         */
        virtual auto toggle(size_t socket) -> operation_result = 0;

        /**
         * @brief reads a socket's state.
         * @param socket the socket, counted from 0.
         * @return the state; is_on is empty unless the result is OK.
         */
        virtual auto power_state(size_t socket) -> socket_reading = 0;

    protected:
        /**
         * @brief creates the interface part of a strip; only the library creates strips.
         */
        power_strip() = default;
    };

    /**
     * @brief structure containing filtering settings for device gathering.
     */
    struct EXPORTED device_filter
    {
        /**
         * @brief true to search for and list USB strips.
         */
        bool usb = true;

        /**
         * @brief true to search for and list network strips.
         */
        bool ethernet = true;

        /**
         * @brief tells whether strips on a bus are searched and listed.
         * @param bus the bus to check.
         * @return true if strips on this bus are included; fake strips always are.
         */
        [[nodiscard]] auto includes(device_bus bus) const -> bool;
    };

    /**
     * @brief searches, then returns the known power strips the filter includes.
     * @param filter settings stating which devices to search for and list.
     * @return vector of power_strip objects, sorted by name.
     * @attention blocking call.
     * @attention returns a private copy of the device pointers (as start_device_search's device
     * callback does), so the returned vector stays valid regardless of any enumeration that runs
     * concurrently or afterwards.
     * @attention only one search runs at a time: this waits for a running search first. Called
     * from a search callback, it returns the known strips without searching.
     */
    auto EXPORTED devices(const device_filter &filter = {})
        -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief the enum specifying the status of device enumeration.
     */
    enum class enumeration_status
    {
        /**
         * @brief no enumeration has reported yet.
         */
        UNKNOWN = 0,

        /**
         * @brief searching for USB strips.
         */
        LOOKING_FOR_NEW_USB_DEVICES = 1,

        /**
         * @brief probing the last known addresses of stored network strips.
         */
        LOOKING_FOR_KNOWN_ETHERNET_DEVICES = 2,

        /**
         * @brief searching the network for strips.
         */
        LOOKING_FOR_NEW_ETHERNET_DEVICES = 3,

        /**
         * @brief the enumeration is over.
         */
        COMPLETED = 4,
    };

    /**
     * @brief converts enumeration_status to a readable string value.
     * @param status of enumeration.
     * @return the readable name of the status.
     */
    auto EXPORTED enumeration_status_to_string(const enumeration_status &status) noexcept
        -> std::string;

    /**
     * @brief type alias for the device callback function.
     *
     * Receives the whole list of known power strips, of every bus, each time it changed.
     *
     * @attention invoked on an enumeration thread with a private copy of the current device
     * list, so it is safe to hold or iterate without racing with a concurrent enumeration
     * (fake devices: see device_bus::TEST).
     */
    using device_callback =
        std::function<void(std::vector<std::shared_ptr<sokketter::power_strip>> &)>;

    /**
     * @brief type alias for the status callback function.
     *
     * Receives every status an enumeration reports, ending with enumeration_status::COMPLETED,
     * unless a later request replaced it before it started or deinitialize() stopped it. No
     * status is reported after deinitialize() returns.
     *
     * @attention invoked on an enumeration thread (fake devices: see device_bus::TEST).
     */
    using status_callback = std::function<void(sokketter::enumeration_status)>;

    /**
     * @brief searches in the background and delivers all known power strips, of every bus, each
     * time the list changed.
     * @param filter settings stating which devices to search for.
     * @param device_cb receives the list of known power strips.
     * @param status_cb receives the progress of the search.
     * @attention non-blocking call. A request made while another search runs is run after it;
     * of several such requests only the latest one runs.
     * @attention stored devices of the types the filter leaves out are detached (reported as
     * disconnected). A filter that includes no device type searches nothing, but still delivers
     * the stored devices once and reports enumeration_status::COMPLETED (see status_callback for
     * when a search ends without it).
     * @attention with fake devices (see device_bus::TEST) no search runs: the fake strips and the
     * statuses LOOKING_FOR_NEW_USB_DEVICES, LOOKING_FOR_NEW_ETHERNET_DEVICES and COMPLETED are
     * delivered at once on the calling thread.
     */
    auto EXPORTED start_device_search(
        const device_filter &filter, device_callback device_cb, status_callback status_cb) -> void;

    /**
     * @brief returns the power strip device by its serial number.
     * @param serial_number of the device: the serial number of a USB strip, the MAC address of a
     * LAN strip.
     * @return shared pointer to the power_strip object, or nullptr if no known strip has it.
     */
    auto EXPORTED device(const std::string &serial_number)
        -> std::shared_ptr<sokketter::power_strip>;

    /**
     * @brief removes the power strip from the storage.
     * @param device the strip to forget.
     * @return OK; NOT_SAVED if the storage could not be written: the strip leaves the list of
     * this session, but devices.json keeps whatever it last held for it until a later change is
     * saved. Either way, a connected strip is found again by the next search, as a new strip.
     */
    auto EXPORTED forget_device(const std::shared_ptr<sokketter::power_strip> &device)
        -> operation_result;

} // namespace sokketter

#endif // LIBSOKKETTER_H
