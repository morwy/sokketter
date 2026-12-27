# libsokketter: the proposed public API by example

Companion to [the refactoring plan](20261226-233328-libsokketter-api.md), revision 2. **None of this exists in
the library yet.** It shows the API as it would look after step 13.

- [The idea in five rules](#the-idea-in-five-rules)
- [Example 1: list the strips and switch a socket](#example-1-list-the-strips-and-switch-a-socket)
- [Example 2: say why something failed](#example-2-say-why-something-failed)
- [Example 3: log in and out](#example-3-log-in-and-out)
- [Example 4: rename a strip and its sockets](#example-4-rename-a-strip-and-its-sockets)
- [Example 5: search in the background](#example-5-search-in-the-background)
- [Example 6: test an application without hardware](#example-6-test-an-application-without-hardware)
- [Before and after](#before-and-after)
- [The complete header](#the-complete-header)

## The idea in five rules
1. **Read with `info()`.** It returns a copy and never talks to the device.
2. **Change with a named operation:** `apply`, `log_in`, `log_out`, `power`, `toggle`. You cannot hand back a
   whole record, so you cannot overwrite an address or id by accident.
3. **Every operation says how it went.** `operation_result` is a scoped enum, so `if (strip->power(0, true))`
   does not compile. You compare with `operation_result::OK`.
4. **Saving is automatic.** `apply`, `log_in` and `log_out` save. `NOT_SAVED` means the change took effect but
   could not be written to disk.
5. **Passwords go in, never out.** `info()` only tells you whether usable credentials are stored.

Socket numbers start at 0, in the order of `info().settings.sockets`.

## Example 1: list the strips and switch a socket
```cpp
#include <libsokketter.h>

#include <cstdlib>
#include <iostream>

auto main() -> int
{
    if (!sokketter::initialize())
    {
        std::cerr << "Failed to initialize the library.\n";
        return EXIT_FAILURE;
    }

    // Blocks until the search is done, and returns only strips of the requested kind.
    sokketter::device_filter only_usb;
    only_usb.ethernet = false;

    for (const auto &strip : sokketter::devices(only_usb))
    {
        const auto info = strip->info();
        std::cout << info.settings.name << " (" << info.model << ")\n";

        for (size_t socket = 0; socket < info.settings.sockets.size(); ++socket)
        {
            const auto reading = strip->power_state(socket);

            std::cout << "  " << info.settings.sockets[socket].name << ": ";
            if (reading.result != sokketter::operation_result::OK)
            {
                std::cout << "unknown\n"; // never mistaken for "off"
                continue;
            }
            std::cout << (*reading.is_on ? "on" : "off") << "\n";
        }

        if (strip->power(0, true) != sokketter::operation_result::OK)
        {
            std::cerr << "  Failed to turn on the first socket.\n";
        }
    }

    return sokketter::deinitialize() ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

## Example 2: say why something failed
Today `power()` returns only `false`. With a reason, the application can suggest the right remedy. The library
does not provide user-facing texts; those belong to the application.
```cpp
#include <libsokketter.h>

#include <cstdlib>
#include <iostream>
#include <string>

auto explain(const sokketter::operation_result result) -> std::string
{
    using sokketter::operation_result;

    switch (result)
    {
    case operation_result::OK:
        return "Done.";
    case operation_result::NOT_CONNECTED:
        return "The device is offline. Plug it in and search again.";
    case operation_result::UNREACHABLE:
        return "The connection to the device could not be opened.";
    case operation_result::TRANSFER_FAILED:
        return "The device did not answer as expected. Try again.";
    case operation_result::PASSWORD_MISSING:
        return "The device needs a password. Log in first.";
    case operation_result::PASSWORD_REJECTED:
        return "The device rejected the password. Log in again.";
    case operation_result::INVALID_SOCKET:
        return "The device has no such socket.";
    case operation_result::NOT_SUPPORTED:
        return "The device has no login.";
    case operation_result::NOT_SAVED:
        return "Done, but the change could not be saved and will be lost on exit.";
    }

    return "Unknown result.";
}

auto main() -> int
{
    if (!sokketter::initialize())
    {
        return EXIT_FAILURE;
    }

    for (const auto &strip : sokketter::devices())
    {
        std::cout << strip->to_string() << ": " << explain(strip->toggle(0)) << "\n";
    }

    return sokketter::deinitialize() ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

## Example 3: log in and out
```cpp
#include <libsokketter.h>

#include <cstdlib>
#include <iostream>
#include <string>

auto log_in(sokketter::power_strip &strip, const std::string &password) -> bool
{
    using sokketter::operation_result;

    if (strip.info().authentication == sokketter::power_strip_authentication_type::NONE)
    {
        std::cout << "This device needs no password.\n";
        return true;
    }

    // The password is stored only if the device accepted it. If it was rejected, the previously
    // stored one stays: there is nothing to roll back.
    switch (strip.log_in(password))
    {
    case operation_result::OK:
        std::cout << "Logged in.\n";
        return true;
    case operation_result::NOT_SAVED:
        std::cout << "Logged in, but the password could not be saved.\n";
        return true;
    case operation_result::PASSWORD_REJECTED:
        std::cerr << "Wrong password.\n";
        return false;
    default:
        std::cerr << "The device could not be reached, so the password was not checked.\n";
        return false;
    }
}

auto main(int argc, char *argv[]) -> int
{
    if (argc != 3)
    {
        std::cerr << "Usage: login SERIAL PASSWORD\n";
        return EXIT_FAILURE;
    }

    if (!sokketter::initialize())
    {
        return EXIT_FAILURE;
    }

    const auto strips = sokketter::devices(); // connects the strips that are already known
    const auto strip = sokketter::device(argv[1]);
    const bool is_logged_in = strip != nullptr && log_in(*strip, argv[2]);

    if (is_logged_in && strip->info().has_valid_credentials)
    {
        // Checks the stored password against the device again.
        if (strip->verify_login() != sokketter::operation_result::OK)
        {
            std::cerr << "The stored password no longer works.\n";
        }

        // Forgets the password. Needs no connection.
        if (strip->log_out() != sokketter::operation_result::OK)
        {
            std::cerr << "The password could not be removed from the storage.\n";
        }
    }

    const bool is_deinitialized = sokketter::deinitialize();
    return is_logged_in && is_deinitialized ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

## Example 4: rename a strip and its sockets
Take the settings out of the snapshot, edit them, and apply them. `power_strip_settings` holds only what the user
owns, so a background search can store a new address in the meantime without either change being lost.
```cpp
#include <libsokketter.h>

#include <cstdlib>
#include <iostream>

auto main() -> int
{
    if (!sokketter::initialize())
    {
        return EXIT_FAILURE;
    }

    for (const auto &strip : sokketter::devices())
    {
        auto settings = strip->info().settings;

        settings.name = "Desk";
        settings.description = "Under the table, left side";
        settings.sockets.at(0).name = "Monitor";
        settings.sockets.at(0).configurable_reset_msec = 5000;

        // One call, one write to disk. The number of sockets must stay the same.
        const auto result = strip->apply(settings);
        if (result == sokketter::operation_result::NOT_SAVED)
        {
            std::cerr << "Renamed, but the new names could not be saved.\n";
        }
    }

    return sokketter::deinitialize() ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

## Example 5: search in the background
Both callbacks run on a library thread, so a GUI has to pass the results on to its own thread. Unlike
`devices()`, the search delivers **all** stored strips, including offline ones, and may deliver them several times.
```cpp
#include <libsokketter.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <vector>

auto main() -> int
{
    if (!sokketter::initialize())
    {
        return EXIT_FAILURE;
    }

    std::mutex mutex;
    std::condition_variable finished;
    bool is_finished = false;

    sokketter::start_device_search(
        {},
        [](std::vector<std::shared_ptr<sokketter::power_strip>> &strips) {
            for (const auto &strip : strips)
            {
                const auto info = strip->info();
                std::cout << (info.is_connected ? "[online]  " : "[offline] ") << info.settings.name
                          << "\n";
            }
        },
        [&](const sokketter::enumeration_status status) {
            std::cout << sokketter::enumeration_status_to_string(status) << "\n";

            if (status == sokketter::enumeration_status::COMPLETED)
            {
                const std::lock_guard<std::mutex> lock(mutex);
                is_finished = true;
                finished.notify_all();
            }
        });

    {
        std::unique_lock<std::mutex> lock(mutex);
        finished.wait_for(lock, std::chrono::minutes(5), [&] { return is_finished; });
    }

    // Waits for a search that is still running, so the callbacks never outlive the variables above.
    return sokketter::deinitialize() ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

## Example 6: test an application without hardware
`power_strip` is abstract and holds no data, so an application can replace it in its own tests.
```cpp
#include <libsokketter.h>

#include <cassert>
#include <string>

class fake_strip : public sokketter::power_strip
{
public:
    sokketter::operation_result next_result = sokketter::operation_result::OK;
    bool is_on = false;

    auto info() const -> sokketter::power_strip_info override
    {
        sokketter::power_strip_info info;
        info.id = "FAKE";
        info.model = "Fake strip";
        info.is_connected = true;
        info.settings.sockets.resize(1);
        return info;
    }

    auto apply(const sokketter::power_strip_settings &) -> sokketter::operation_result override
    {
        return next_result;
    }

    auto log_in(const std::string &) -> sokketter::operation_result override { return next_result; }
    auto log_out() -> sokketter::operation_result override { return next_result; }
    auto verify_login() -> sokketter::operation_result override { return next_result; }

    auto power(size_t, bool on) -> sokketter::operation_result override
    {
        if (next_result == sokketter::operation_result::OK)
        {
            is_on = on;
        }
        return next_result;
    }

    auto toggle(size_t socket) -> sokketter::operation_result override
    {
        return power(socket, !is_on);
    }

    auto power_state(size_t) -> sokketter::socket_reading override
    {
        sokketter::socket_reading reading;
        reading.result = next_result;
        if (next_result == sokketter::operation_result::OK)
        {
            reading.is_on = is_on;
        }
        return reading;
    }
};

/** @brief the application code under test. */
auto turn_everything_off(sokketter::power_strip &strip) -> bool
{
    bool is_successful = true;
    for (size_t socket = 0; socket < strip.info().settings.sockets.size(); ++socket)
    {
        is_successful &= strip.power(socket, false) == sokketter::operation_result::OK;
    }
    return is_successful;
}

auto main() -> int
{
    fake_strip strip;
    strip.is_on = true;

    strip.next_result = sokketter::operation_result::UNREACHABLE;
    const bool is_failure_reported = !turn_everything_off(strip) && strip.is_on;
    assert(is_failure_reported);

    strip.next_result = sokketter::operation_result::OK;
    const bool is_success_reported = turn_everything_off(strip) && !strip.is_on;
    assert(is_success_reported);

    return is_failure_reported && is_success_reported ? 0 : 1;
}
```

## Before and after
| Task | Today | Proposed |
| --- | --- | --- |
| Read the name | `strip->configuration().name` | `strip->info().settings.name` |
| Read the type as text | `power_strip_type_to_string(strip->configuration().type)` | `strip->info().model` |
| Rename a strip | `configuration()`, edit, `configure()`, `save()` | `info().settings`, edit, `apply()` |
| Rename a socket | `strip->sockets()[i].configure(...)`, `save()` | the same `apply()` |
| Switch a socket | `strip->socket(i)->get().power(true)` returns `bool` | `strip->power(i, true)` returns a reason |
| Read a socket | `socket.power_state()` returns `optional<bool>` | `strip->power_state(i)` returns the state or a reason |
| Log in | `configure()` with the password, `try_authenticate()`, `save()`, or undo by hand | `strip->log_in(password)` |
| Log out | clear the password, `configure()`, `save()` | `strip->log_out()` |
| Only USB strips | mask `power_strip_type::USB_DEVICES`, then filter the result again | `device_filter` with `ethernet = false` |
| Search in the background | `devices(filter, device_cb, status_cb)` | `start_device_search(filter, device_cb, status_cb)` |

## The complete header
`libsokketter/include/libsokketter.h`. Comments are shortened where nothing changes.
```cpp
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
    // ---------------------------------------------------------------------------------------------
    // Library: unchanged
    // ---------------------------------------------------------------------------------------------

    /** @brief call before any other function, except set_settings(). */
    auto EXPORTED initialize() -> bool;

    /** @brief waits for running searches and update checks, then saves the known devices. */
    auto EXPORTED deinitialize() -> bool;

    /** @brief folder where devices, settings and logs are stored. */
    auto EXPORTED storage_path() -> std::filesystem::path;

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

    struct EXPORTED callback_response_structure
    {
        sokketter::logging_level level = sokketter::logging_level::ERR;
        const char *file = nullptr;
        int line = 0;
        const char *function = nullptr;
        std::string message = "";
    };

    struct EXPORTED settings_structure
    {
        sokketter::logging_level logging_level = sokketter::logging_level::ERR;
        std::function<void(callback_response_structure)> logging_callback = nullptr;
        std::string logging_pattern = "%+";
    };

    auto EXPORTED set_settings(const settings_structure &settings) noexcept -> void;

    struct EXPORTED version_information
    {
    public:
        version_information(const uint8_t major, const uint8_t minor, const uint8_t micro,
            const uint8_t nano, std::string git_hash);

        [[nodiscard]] auto major() const noexcept -> uint8_t;
        [[nodiscard]] auto minor() const noexcept -> uint8_t;
        [[nodiscard]] auto micro() const noexcept -> uint8_t;
        [[nodiscard]] auto nano() const noexcept -> uint8_t;
        [[nodiscard]] auto git_hash() const noexcept -> std::string;
        [[nodiscard]] auto to_string() const noexcept -> std::string;

    private:
        uint8_t m_major = 0;
        uint8_t m_minor = 0;
        uint8_t m_micro = 0;
        uint8_t m_nano = 0;
        std::string m_git_hash = "";
    };

    auto EXPORTED version() noexcept -> version_information;
    auto EXPORTED release_link() -> std::string;

    struct EXPORTED update_check_status
    {
        std::string checked_at = "";
        std::string new_version = "";
    };

    auto EXPORTED check_for_update_async() -> void;
    auto EXPORTED last_update_check_status() -> update_check_status;

    // ---------------------------------------------------------------------------------------------
    // Outcomes: new
    // ---------------------------------------------------------------------------------------------

    /** @brief outcome of an operation on a power strip. */
    enum class [[nodiscard]] operation_result : uint8_t
    {
        OK,
        NOT_CONNECTED,     // the device is detached
        UNREACHABLE,       // opening the connection failed
        TRANSFER_FAILED,   // the device was opened, but did not answer or answered nonsense
        PASSWORD_MISSING,
        PASSWORD_REJECTED,
        INVALID_SOCKET,
        NOT_SUPPORTED,     // log_in or log_out on a device that has no login
        NOT_SAVED          // the change took effect, but could not be written to the storage
    };

    /** @brief state of a socket, or the reason why it could not be read. */
    struct [[nodiscard]] socket_reading
    {
        operation_result result = operation_result::NOT_CONNECTED;
        std::optional<bool> is_on; // set only if result is OK
    };

    // ---------------------------------------------------------------------------------------------
    // Description of a power strip: new, except socket_configuration and the authentication type
    // ---------------------------------------------------------------------------------------------

    enum class device_bus : uint8_t
    {
        TEST,
        USB,
        ETHERNET
    };

    enum class power_strip_authentication_type
    {
        UNKNOWN = 0,
        NONE = 1,
        PASSWORD_ONLY = 2
    };

    auto EXPORTED power_strip_authentication_type_to_string(
        const power_strip_authentication_type &type) -> std::string;

    struct EXPORTED socket_configuration
    {
        std::string name = "Unnamed socket";
        std::string description = "";

        /** @brief reset time in milliseconds; 0 means disabled. */
        uint32_t configurable_reset_msec = 0;
    };

    /** @brief everything about a strip that belongs to the user. */
    struct EXPORTED power_strip_settings
    {
        std::string name = "Unnamed power strip";
        std::string description = "";
        std::vector<socket_configuration> sockets;
    };

    /** @brief snapshot of a power strip; the library never accepts one back. */
    struct EXPORTED power_strip_info
    {
        std::string id;
        std::string address; // last known address, also while disconnected
        std::string model;   // display name, e.g. "Gembird SIS-PM"
        device_bus bus = device_bus::TEST;
        power_strip_authentication_type authentication = power_strip_authentication_type::UNKNOWN;

        /** @brief no login is needed, or a password is stored; not whether it is correct. */
        bool has_valid_credentials = false;

        bool is_connected = false;
        power_strip_settings settings;
    };

    // ---------------------------------------------------------------------------------------------
    // Power strip: replaces the former power_strip and socket classes
    // ---------------------------------------------------------------------------------------------

    /**
     * @brief lets an application use one power strip.
     * @attention all members may be called from any thread. Everything that talks to the device
     * blocks; info(), is_connected() and to_string() never do.
     */
    class EXPORTED power_strip
    {
    public:
        virtual ~power_strip() = default;

        power_strip(const power_strip &) = delete;
        auto operator=(const power_strip &) -> power_strip & = delete;

        [[nodiscard]] virtual auto info() const -> power_strip_info = 0;

        /** @brief shorthand for info().is_connected. */
        [[nodiscard]] auto is_connected() const -> bool;

        /** @brief "NAME (MODEL, ID, available at ADDRESS)" or "NAME (MODEL, ID, disconnected)". */
        [[nodiscard]] auto to_string() const -> std::string;

        /**
         * @brief replaces name, description and socket settings, then saves once.
         * @return INVALID_SOCKET, changing nothing, if the number of sockets differs from the
         * device's.
         */
        virtual auto apply(const power_strip_settings &settings) -> operation_result = 0;

        /** @brief tries the password; stores and saves it only if the device accepted it. */
        virtual auto log_in(const std::string &password) -> operation_result = 0;

        /** @brief forgets the stored password; no device I/O. */
        virtual auto log_out() -> operation_result = 0;

        /** @brief tries the stored password; OK for a device whose authentication is NONE. */
        virtual auto verify_login() -> operation_result = 0;

        /** @param socket zero-based, as in info().settings.sockets. */
        virtual auto power(size_t socket, bool on) -> operation_result = 0;

        /** @brief reads the state and switches to the opposite; fails if it cannot be read. */
        virtual auto toggle(size_t socket) -> operation_result = 0;

        virtual auto power_state(size_t socket) -> socket_reading = 0;

    protected:
        power_strip() = default;
    };

    // ---------------------------------------------------------------------------------------------
    // Finding devices
    // ---------------------------------------------------------------------------------------------

    struct EXPORTED device_filter
    {
        bool usb = true;
        bool ethernet = true;

        /** @brief fake test devices are always included. */
        [[nodiscard]] auto includes(device_bus bus) const -> bool;
    };

    /** @brief searches and returns the matching strips; blocks. */
    auto EXPORTED devices(const device_filter &filter = {})
        -> std::vector<std::shared_ptr<power_strip>>;

    enum class enumeration_status
    {
        UNKNOWN = 0,
        LOOKING_FOR_NEW_USB_DEVICES = 1,
        LOOKING_FOR_KNOWN_ETHERNET_DEVICES = 2,
        LOOKING_FOR_NEW_ETHERNET_DEVICES = 3,
        COMPLETED = 4,
    };

    auto EXPORTED enumeration_status_to_string(const enumeration_status &status) noexcept
        -> std::string;

    using device_callback = std::function<void(std::vector<std::shared_ptr<power_strip>> &)>;
    using status_callback = std::function<void(enumeration_status)>;

    /**
     * @brief starts a search and returns immediately.
     * @attention the callbacks run on a library thread. They receive all stored strips; those the
     * filter leaves out are shown as disconnected. If a search is already running, the latest
     * request runs after it.
     */
    auto EXPORTED start_device_search(const device_filter &filter, device_callback device_cb,
        status_callback status_cb) -> void;

    /** @return a known strip, connected or not, or nullptr. Does not search. */
    auto EXPORTED device(const std::string &serial_number) -> std::shared_ptr<power_strip>;

    /** @brief removes the strip from the storage. */
    auto EXPORTED forget_device(const std::shared_ptr<power_strip> &device) -> operation_result;
} // namespace sokketter

#endif // LIBSOKKETTER_H
```
