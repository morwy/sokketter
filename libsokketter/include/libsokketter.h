#ifndef LIBSOKKETTER_H
#define LIBSOKKETTER_H

#pragma once

#include "export_definitions.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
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
     * @brief path to the folder where all logs are stored.
     * @return std::filesystem::path.
     */
    auto EXPORTED logs_path() -> std::filesystem::path;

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
     * @brief gets current settings of kommpot library.
     * @return settings structure.
     */
    auto EXPORTED settings() noexcept -> settings_structure;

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
     * @brief checks whether a newer release is available.
     * @param latest_version receives the latest version string from the GitHub release feed.
     * @return true when a newer release is available, false otherwise.
     */
    auto EXPORTED is_new_release_available(std::string &latest_version) -> bool;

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
     * @brief the class for controlling and configuring the socket.
     */
    class EXPORTED socket
    {
    public:
        socket(const socket_configuration &configuration);
        socket(const size_t index, std::function<bool(size_t, bool)> power_cb,
            std::function<std::optional<bool>(size_t)> status_cb);

        /**
         * @brief gets current configuration of the socket.
         * @return socket configuration structure.
         */
        [[nodiscard]] auto configuration() const noexcept -> const socket_configuration &;

        /**
         * @brief sets a new configuration of the socket.
         * @param configuration of the socket.
         */
        auto configure(const socket_configuration &configuration) -> void;

        /**
         * @brief powers on or off the socket based on the provided parameter.
         * @param on specifies to which state socket should be switched.
         * @return true in case of success, false in case of any failure.
         */
        auto power(const bool &on) const noexcept -> bool;

        /**
         * @brief toggles the socket state.
         * @return true in case of success, false in case of any failure, including a failure to
         * read the current state.
         */
        auto toggle() const noexcept -> bool;

        /**
         * @brief gets current socket state.
         * @return true if powered on, false if powered off or if the state could not be read.
         * @attention use power_state() to tell a socket that is off from a failed read.
         */
        [[nodiscard]] auto is_powered_on() const noexcept -> bool;

        /**
         * @brief reads current socket state.
         * @return true if powered on, false if powered off, std::nullopt if the state could not be
         * read (e.g. the device is disconnected, cannot be opened or rejects the credentials).
         */
        [[nodiscard]] auto power_state() const noexcept -> std::optional<bool>;

        /**
         * @brief creates string based on socket status and its parameters.
         * @return string in format "SOCKET_NAME, status: STATUS", where STATUS is "on", "off" or
         * "unknown" if the state could not be read.
         */
        [[nodiscard]] auto to_string() const noexcept -> std::string;

    private:
        socket_configuration m_configuration;

        size_t m_index = 0;
        std::function<bool(size_t, bool)> m_power_cb = nullptr;
        std::function<std::optional<bool>(size_t)> m_status_cb = nullptr;
    };

    /**
     * @brief the enum specifying supported devices.
     */
    enum class power_strip_type
    {
        UNKNOWN = 0,

        TEST_DEVICE = 1,

        GEMBIRD_MSIS_PM = 2,
        GEMBIRD_SIS_PM = 4,
        GEMBIRD_MSIS_PM_2 = 8,
        ENERGENIE_EG_PMS = 16,
        ENERGENIE_EG_PMS2 = 32,

        ENERGENIE_EG_PMXX_LAN = 64,

        USB_DEVICES = GEMBIRD_MSIS_PM | GEMBIRD_SIS_PM | GEMBIRD_MSIS_PM_2 | ENERGENIE_EG_PMS |
                      ENERGENIE_EG_PMS2,
        ETHERNET_DEVICES = ENERGENIE_EG_PMXX_LAN,

        ALL_DEVICES = USB_DEVICES | ETHERNET_DEVICES
    };

    /**
     * @brief converts power_strip_type to a readable string value.
     * @param type of power strip.
     * @return string.
     */
    auto EXPORTED power_strip_type_to_string(const power_strip_type &type) -> std::string;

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
     * @brief structure containing authentication parameters for the power strip.
     */
    struct EXPORTED power_strip_authentication
    {
        /**
         * @brief type of the authentication.
         * @attention Read-only, populated internally by the library, not to be set by the user.
         */
        power_strip_authentication_type type = power_strip_authentication_type::UNKNOWN;

        /**
         * @brief password for the authentication.
         */
        std::string password = "";

        /**
         * @brief checks if the authentication parameters are valid.
         * @return true if valid, false otherwise.
         */
        [[nodiscard]] auto is_valid() const -> bool;
    };

    /**
     * @brief structure containing configuration parameters of the specific power strip.
     */
    struct EXPORTED power_strip_configuration
    {
        /**
         * @brief type of the power strip.
         * @attention Read-only, populated internally by the library, not to be set by the user.
         */
        power_strip_type type = power_strip_type::UNKNOWN;

        /**
         * @brief unique identifier of the power strip.
         * @attention Read-only, populated internally by the library, not to be set by the user.
         */
        std::string id = "";

        /**
         * @brief name of the power strip.
         */
        std::string name = "Unnamed power strip";

        /**
         * @brief description of the power strip.
         */
        std::string description = "";

        /**
         * @brief authentication parameters of the power strip.
         */
        power_strip_authentication authentication = {};

        /**
         * @brief Address of the power strip in format "USB:x" or "IP:IP_ADDRESS".
         * @attention Read-only, populated internally by the library, not to be set by the user.
         * @attention For LAN devices this is also persisted and reused between sessions as the
         * last known address: the device is probed there first and only re-attached if its
         * identity (MAC) still matches, otherwise the device is searched for again.
         */
        std::string address = "";
    };

    /**
     * @brief the class for controlling and configuring the power strip.
     * @attention thread-safety contract: every built-in device class shipped by the library
     * (both the factory-detected devices returned by sokketter::devices()/sokketter::device()
     * and the test devices) guards its configuration and connection state internally, so
     * configuration()/configure()/is_connected() may be called concurrently with a background
     * enumeration on such devices. Custom device classes implemented outside the library do not
     * inherit this guarantee and must document their own thread-safety behavior.
     * @attention sockets() returns by reference instead of by copy and that reference is never
     * synchronized; see its own documentation for the conditions under which it stays valid.
     */
    class EXPORTED power_strip
    {
    public:
        power_strip() = default;
        virtual ~power_strip() = default;

        power_strip(const power_strip &obj) = default;
        auto operator=(const power_strip &obj) -> power_strip & = default;

        power_strip(power_strip &&obj) = default;
        auto operator=(power_strip &&obj) -> power_strip & = default;

        /**
         * @brief gets current configuration of the power strip.
         * @return power strip configuration structure as a copy.
         * @attention returns a copy so that the returned structure stays valid and stable even
         * when the device is concurrently (re)initialized by a background enumeration.
         */
        [[nodiscard]] virtual auto configuration() const -> power_strip_configuration;

        /**
         * @brief sets a new configuration of the power strip.
         * @param configuration of the power strip.
         * @attention safe to call concurrently with a background enumeration on the built-in
         * device classes, which guard their state internally.
         */
        virtual auto configure(const power_strip_configuration &configuration) -> void;

        /**
         * @brief saves current configuration of the power strip to the storage.
         *
         * @attention best-effort: a storage write failure is not reported to the caller, so
         * callers that promise persistence cannot verify the write.
         * @todo change the signature to @c [[nodiscard]] @c auto @c save() @c const @c -> @c bool
         * so callers such as the CLI's login/logout can report a failed write instead of
         * printing an unconditional success message (review finding N8).
         */
        auto save() const -> void;

        /**
         * @brief tries to authenticate the power strip based on the provided authentication
         * parameters.
         * @return true in case of success, false in case of any failure.
         */
        [[nodiscard]] virtual auto try_authenticate() -> bool;

        /**
         * @brief gets connection state of the power strip.
         * @return bool if device is connected, false if device is not connected.
         */
        [[nodiscard]] virtual auto is_connected() const -> bool;

        /**
         * @brief detaches the device from its communication, marking it as disconnected.
         * @attention the identity and the last known address are kept, so that a later
         * enumeration probes the device there first and searches for it again.
         * @attention safe to call concurrently with a background enumeration on the built-in
         * device classes, which guard their connection state internally.
         */
        virtual auto detach() -> void;

        /**
         * @brief gets list of sockets controlled by the power strip.
         * @return vector of socket objects.
         * @attention the socket vector is only mutated while the device is constructed or
         * restored from the storage; a background enumeration never adds or removes sockets, so
         * the returned reference stays valid across enumeration.
         * @attention the reference itself is not synchronized: socket configuration changes made
         * while iterating it from another thread must be externally synchronized by the caller.
         */
        [[nodiscard]] virtual auto sockets() -> std::vector<socket> &;

        /**
         * @brief gets list of sockets controlled by the power strip.
         * @return vector of socket objects.
         * @attention see the non-const overload regarding the lifetime of the returned reference.
         */
        [[nodiscard]] virtual auto sockets() const -> const std::vector<socket> &;

        /**
         * @brief gets a specific socket controlled by the power strip.
         * @param index of the socket.
         * @return socket object as std::optional in case of success, std::nullopt in case of
         * failure.
         */
        [[nodiscard]] virtual auto socket(const size_t &index)
            -> const std::optional<std::reference_wrapper<socket>>;

        /**
         * @brief creates string based on power strip parameters and the live connection state.
         * @return string in format "POWER_STRIP_NAME (TYPE, ID, available at ADDRESS)" while
         * connected, or "POWER_STRIP_NAME (TYPE, ID, disconnected)" when not connected or when
         * no address is known.
         */
        [[nodiscard]] auto to_string() const -> std::string;

    protected:
        power_strip_configuration m_configuration;
        std::vector<sokketter::socket> m_sockets;
    };

    /**
     * @brief structure containing filtering settings for device gathering.
     */
    struct EXPORTED device_filter
    {
        power_strip_type included_types = power_strip_type::ALL_DEVICES;
    };

    /**
     * @brief returns the list of power strip devices built upon provided filtering settings.
     * @param filter settings stating which devices to list.
     * @return vector of power_strip objects.
     * @attention blocking call.
     * @attention returns a private copy of the device pointers (the same snapshot discipline as
     * the asynchronous overload's device callback), so the returned vector stays valid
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
     * @brief returns the list of power strip devices built upon provided filtering settings.
     * @param filter settings stating which devices to list.
     * @return vector of power_strip objects.
     * @attention non-blocking call.
     * @attention stored devices of the types the filter leaves out are detached (reported as
     * disconnected). A filter that includes no device type searches nothing, but still delivers
     * the stored devices once and reports enumeration_status::COMPLETED.
     */
    auto EXPORTED devices(
        const device_filter &filter, device_callback device_cb, status_callback status_cb) -> void;

    /**
     * @brief returns the power strip device by its index.
     * @param index of the device.
     * @return unique pointer to power_strip object or nullptr in case of any failure.
     */
    auto EXPORTED device(const size_t &index) -> std::shared_ptr<sokketter::power_strip>;

    /**
     * @brief returns the power strip device by its serial number.
     * @param serial_number of the device.
     * @return unique pointer to power_strip object or nullptr in case of any failure.
     */
    auto EXPORTED device(const std::string &serial_number)
        -> std::shared_ptr<sokketter::power_strip>;

    /**
     * @brief removes current power strip from the storage.
     * @param device shared pointer to the power strip to be removed.
     */
    auto EXPORTED forget_device(std::shared_ptr<sokketter::power_strip> &device) -> void;

} // namespace sokketter

#endif // LIBSOKKETTER_H
