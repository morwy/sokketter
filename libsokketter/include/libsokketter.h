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
     * @return true in case of success, false in case of any failure.
     * @attention This function should be called before any other functions of the library.
     */
    auto EXPORTED initialize() -> bool;

    /**
     * @brief deinitializes sokketter library.
     * @return true in case of success, false in case of any failure.
     * @attention This function should be called after all other functions of the library.
     */
    auto EXPORTED deinitialize() -> bool;

    /**
     * @brief path to the folder where all related files are stored.
     * @return std::filesystem::path.
     */
    auto EXPORTED storage_path() -> std::filesystem::path;

    /**
     * @brief states levels of logging.
     */
    enum class logging_level : uint8_t
    {
        TRACE = 0,
        DEBUG = 1,
        INFO = 2,
        WARN = 3,
        ERR = 4,
        CRIT = 5,
        OFF = 6
    };

    /**
     * @brief
     */
    struct EXPORTED callback_response_structure
    {
        sokketter::logging_level level = sokketter::logging_level::ERR;
        const char *file = nullptr;
        int line = 0;
        const char *function = nullptr;
        std::string message = "";
    };

    /**
     * @brief
     */
    struct EXPORTED settings_structure
    {
        sokketter::logging_level logging_level = sokketter::logging_level::ERR;
        std::function<void(callback_response_structure)> logging_callback = nullptr;
        std::string logging_pattern = "%+";
    };

    /**
     * @brief sets the new settings of kommpot library.
     * @param settings structure.
     */
    auto EXPORTED set_settings(const settings_structure &settings) noexcept -> void;

    /**
     * @brief structure containing version of sokketter library.
     */
    struct EXPORTED version_information
    {
    public:
        version_information(const uint8_t major, const uint8_t minor, const uint8_t micro,
            const uint8_t nano, std::string git_hash);

        [[nodiscard]] auto major() const noexcept -> uint8_t;
        [[nodiscard]] auto minor() const noexcept -> uint8_t;
        [[nodiscard]] auto micro() const noexcept -> uint8_t;
        [[nodiscard]] auto nano() const noexcept -> uint8_t;

        /**
         * @brief gets short hash of last Git commit
         * @return string
         */
        [[nodiscard]] auto git_hash() const noexcept -> std::string;

        /**
         * @brief creates string based on structure parameters
         * @return string in format major.minor.micro.nano
         */
        [[nodiscard]] auto to_string() const noexcept -> std::string;

    private:
        uint8_t m_major = 0;
        uint8_t m_minor = 0;
        uint8_t m_micro = 0;
        uint8_t m_nano = 0;

        /**
         * @brief states short hash of last Git commit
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
         * @brief checked_at date and time in format YYYY-MM-DD HH:MM:SS.
         * @return empty string when no update check was performed yet.
         */
        std::string checked_at = "";

        /**
         * @brief latest available version string.
         * @return empty string when no update was found.
         */
        std::string new_version = "";
    };

    /**
     * @brief starts a background check for a newer release and persists the result to disk.
     * @attention the check runs on a background thread; deinitialize() waits for it to finish.
     */
    auto EXPORTED check_for_update_async() -> void;

    /**
     * @brief gets the result of the last background update check performed via
     *        check_for_update_async().
     * @return cached update check status, empty new_version when no update was found.
     */
    auto EXPORTED last_update_check_status() -> update_check_status;

    /**
     * @brief structure containing configuration parameters of the specific socket.
     */
    struct EXPORTED socket_configuration
    {
        std::string name = "Unnamed socket";
        std::string description = "";

        /**
         * @brief configurable reset timeout in milliseconds.
         * @attention 0 means disabled.
         */
        uint32_t configurable_reset_msec = 0;
    };

    /**
     * @brief the outcome of an operation on a power strip.
     */
    enum class [[nodiscard]] operation_result : uint8_t
    {
        OK = 0,
        /** @brief the device is detached. */
        NOT_CONNECTED = 1,
        /** @brief opening the connection failed. */
        UNREACHABLE = 2,
        /** @brief the device was opened, but did not answer or answered nonsense. */
        TRANSFER_FAILED = 3,
        PASSWORD_MISSING = 4,
        PASSWORD_REJECTED = 5,
        INVALID_SOCKET = 6,
        /** @brief log_in or log_out on a device that has no login. */
        NOT_SUPPORTED = 7,
        /** @brief the change took effect, but could not be written to the storage. */
        NOT_SAVED = 8
    };

    /**
     * @brief the outcome of reading a socket's state.
     */
    struct [[nodiscard]] socket_reading
    {
        operation_result result = operation_result::NOT_CONNECTED;
        /** @brief set only if result is OK. */
        std::optional<bool> is_on;
    };

    enum class device_bus : uint8_t
    {
        TEST = 0,
        USB = 1,
        ETHERNET = 2
    };

    /**
     * @brief the enum specifying supported authentication types for the power strip.
     * @attention not all power strips have authentication.
     */
    enum class power_strip_authentication_type
    {
        UNKNOWN = 0,
        NONE = 1,
        PASSWORD_ONLY = 2
    };

    /**
     * @brief converts power_strip_authentication_type to a readable string value.
     * @param type of power strip authentication.
     * @return string.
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

        std::string description = "";

        std::vector<socket_configuration> sockets;
    };

    /**
     * @brief a snapshot of a power strip; the library never accepts one back.
     */
    struct EXPORTED power_strip_info
    {
        std::string id = "";
        /**
         * @brief the last known address, "USB:x" or an IP address. A LAN strip is probed there
         * first in the next session and re-attached only if its MAC address still matches.
         */
        std::string address = "";
        /** @brief the display name of the model, e.g. "Gembird SIS-PM". */
        std::string model = "";
        device_bus bus = device_bus::TEST;
        power_strip_authentication_type authentication = power_strip_authentication_type::UNKNOWN;
        /** @brief true if no login is needed, or a password is stored. */
        bool has_valid_credentials = false;
        bool is_connected = false;
        power_strip_settings settings;
    };

    /**
     * @brief one power strip, as an application uses it.
     * @attention every member may be called from any thread. The operations block on device I/O;
     * info() and is_connected() never do.
     * @attention sockets are counted from 0, as in info().settings.sockets.
     */
    class EXPORTED power_strip
    {
    public:
        virtual ~power_strip() = default;

        power_strip(const power_strip &) = delete;
        auto operator=(const power_strip &) -> power_strip & = delete;

        /**
         * @brief a snapshot of the strip.
         */
        [[nodiscard]] virtual auto info() const -> power_strip_info = 0;

        /**
         * @brief info().is_connected.
         */
        [[nodiscard]] auto is_connected() const -> bool;

        /**
         * @brief "NAME (MODEL, ID, available at ADDRESS)" while connected, otherwise
         * "NAME (MODEL, ID, disconnected)"; also "disconnected" while no address is known.
         */
        [[nodiscard]] auto to_string() const -> std::string;

        /**
         * @brief replaces name, description and socket settings, then saves once.
         * @return INVALID_SOCKET, changing nothing, if the number of sockets differs from the
         * device's; NOT_SAVED if the change took effect but could not be written.
         */
        virtual auto apply(const power_strip_settings &settings) -> operation_result = 0;

        /**
         * @brief tries the password; stores and saves it only if the device accepted it.
         * @return NOT_SUPPORTED for a strip that needs no login.
         */
        virtual auto log_in(const std::string &password) -> operation_result = 0;

        /**
         * @brief forgets the stored password; no device I/O.
         * @return NOT_SUPPORTED for a strip that has no login.
         */
        virtual auto log_out() -> operation_result = 0;

        /**
         * @brief tries the stored password; OK for a strip that needs no login.
         */
        virtual auto verify_login() -> operation_result = 0;

        /**
         * @brief switches a socket on or off.
         * @return INVALID_SOCKET for a socket the strip does not have.
         */
        virtual auto power(size_t socket, bool on) -> operation_result = 0;

        /**
         * @brief reads the socket's state, then switches it to the other one.
         * @return the reading's result if the state could not be read: without it the strip is not
         * switched, as the target state would be unknown.
         */
        virtual auto toggle(size_t socket) -> operation_result = 0;

        /**
         * @brief reads a socket's state.
         * @return is_on is empty unless the result is OK.
         */
        virtual auto power_state(size_t socket) -> socket_reading = 0;

    protected:
        power_strip() = default;
    };

    /**
     * @brief structure containing filtering settings for device gathering.
     */
    struct EXPORTED device_filter
    {
        bool usb = true;
        bool ethernet = true;

        /**
         * @brief true if strips on this bus are searched and listed; fake strips always are.
         */
        [[nodiscard]] auto includes(device_bus bus) const -> bool;
    };

    /**
     * @brief searches, then returns the known power strips the filter includes.
     * @param filter settings stating which devices to search for and list.
     * @return vector of power_strip objects, sorted by name.
     * @attention blocking call.
     * @attention returns a private copy of the device pointers (as start_device_search's device
     * callback does), so the returned vector stays valid
     * regardless of any enumeration that runs concurrently or afterwards.
     */
    auto EXPORTED devices(const device_filter &filter = {})
        -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief the enum specifying the status of device enumeration.
     */
    enum class enumeration_status
    {
        UNKNOWN = 0,
        LOOKING_FOR_NEW_USB_DEVICES = 1,
        LOOKING_FOR_KNOWN_ETHERNET_DEVICES = 2,
        LOOKING_FOR_NEW_ETHERNET_DEVICES = 3,
        COMPLETED = 4,
    };

    /**
     * @brief converts enumeration_status to a readable string value.
     * @param status of enumeration.
     * @return string.
     */
    auto EXPORTED enumeration_status_to_string(const enumeration_status &status) noexcept
        -> std::string;

    /**
     * @brief type alias for the device callback function.
     * @attention invoked on an enumeration thread with a private copy of the current device
     * list, so it is safe to hold or iterate without racing with a concurrent enumeration.
     */
    using device_callback =
        std::function<void(std::vector<std::shared_ptr<sokketter::power_strip>> &)>;

    /**
     * @brief type alias for the status callback function.
     */
    using status_callback = std::function<void(sokketter::enumeration_status)>;

    /**
     * @brief searches in the background and delivers all known power strips, of every bus, each
     * time the list changed.
     * @param filter settings stating which devices to search for.
     * @attention non-blocking call.
     * @attention stored devices of the types the filter leaves out are detached (reported as
     * disconnected). A filter that includes no device type searches nothing, but still delivers
     * the stored devices once and reports enumeration_status::COMPLETED.
     */
    auto EXPORTED start_device_search(
        const device_filter &filter, device_callback device_cb, status_callback status_cb) -> void;

    /**
     * @brief returns the power strip device by its serial number.
     * @param serial_number of the device.
     * @return unique pointer to power_strip object or nullptr in case of any failure.
     */
    auto EXPORTED device(const std::string &serial_number)
        -> std::shared_ptr<sokketter::power_strip>;

    /**
     * @brief removes the power strip from the storage.
     * @return NOT_SAVED if the storage could not be written; the strip is forgotten either way.
     */
    auto EXPORTED forget_device(const std::shared_ptr<sokketter::power_strip> &device)
        -> operation_result;

} // namespace sokketter

#endif // LIBSOKKETTER_H
