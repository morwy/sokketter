# sokketter Testing Plan

This document defines how to verify **sokketter** before a release.
The scope is the current functionality only. Supported devices, platforms, and the public API are
described in [README.md](README.md) and [AGENTS.md](AGENTS.md).

---

## Components under test

| Component       | Description                          | Key sources                                                                  |
| --------------- | ------------------------------------ | ---------------------------------------------------------------------------- |
| `sokketter-cli` | CLI11 command-line front end.        | [sokketter-cli/sources/cli_parser.cpp](sokketter-cli/sources/cli_parser.cpp) |
| `sokketter`  | Qt6 Widgets GUI.                     | [sokketter-ui/sources/mainwindow.cpp](sokketter-ui/sources/mainwindow.cpp)   |
| Installation packages | Windows installer, `.deb`, AppImage, DMG and zips. | [Build.py](Build.py) (PACKAGE stage)                              |
| Python package  | `sokketter` wheels for CPython 3.8–3.15. | [python/](python), [pyproject.toml](pyproject.toml)                              |

### Supported devices

| Device                | Bus      | VID:PID / identity                | Sockets | Auth     |
| --------------------- | -------- | --------------------------------- | ------- | -------- |
| Gembird MSIS-PM       | USB      | `0x04b4:0xfd10`                   | 1       | none     |
| Gembird MSIS-PM2      | USB      | `0x04b4:0xfd12`                   | 1       | none     |
| Gembird SIS-PM        | USB      | `0x04b4:0xfd11`                   | 4       | none     |
| Energenie EG-PMS      | USB      | `0x04b4:0xfd13`                   | 4       | none     |
| Energenie EG-PMS2     | USB      | `0x04b4:0xfd15`                   | 4       | none     |
| Energenie EG-PMxx-LAN | Ethernet | TCP port `5000`, MAC `88:B6:27:*` | 4       | password |

---

## Test environment setup

### Storage / state locations

Persisted state must be inspected and reset between cases. Delete these files to start clean.

| Platform | Storage path | Files |
| --- | --- | --- |
| Windows | `C:\ProgramData\sokketter` | `devices.json`, `sokketter-ui.json`, `logs\` |
| macOS | `/Users/Shared/sokketter` | `devices.json`, `sokketter-ui.json`, `logs/` |
| Linux | `~/.local/share/sokketter` | `devices.json`, `sokketter-ui.json`, `logs/` |

### Linux USB permissions

USB device access on Linux requires the udev rules in [udev-rules/](udev-rules); install them with
[udev-rules/install-udev-rules.sh](udev-rules/install-udev-rules.sh) and replug the device before
running USB cases.

### AI-driven UI testing (MCP server)

The GUI embeds an [MCP](https://modelcontextprotocol.io) server so that an AI agent can drive the
application like a user. Enable the **MCP server** checkbox in Settings; the status line
below the checkbox shows the endpoint, by default `http://127.0.0.1:48765/mcp` (also served on
the IPv6 loopback, so `http://localhost:48765/mcp` works too). The choice is
persisted as `is_mcp_server_enabled` in `sokketter-ui.json`. The port can be changed in the
**MCP server port** field below it: the value is validated when Enter is pressed (1–65535, an
invalid entry is reported in the status line), a running server then restarts on the new port,
and the port is persisted as `mcp_server_port`.

The server listens on the loopback interface only, has no authentication, accepts only
`Content-Type: application/json` and rejects requests whose `Origin` header is not its own
(`http://127.0.0.1:<port>`, `http://localhost:<port>` or `http://[::1]:<port>`), so that web pages,
also ones served locally, cannot drive it. The actions it performs (clicks, with the device and
socket they switch; text replaced, without the text; dialog answers) and rejected requests are
logged at info level. Leave it disabled outside of test sessions: whoever can
reach it can switch the mains power of connected sockets.

Register it with an MCP client, e.g. Claude Code:

```sh
claude mcp add --transport http sokketter http://127.0.0.1:48765/mcp
```

| Tool            | Purpose                                                                                                   |
| --------------- | --------------------------------------------------------------------------------------------------------- |
| `get_ui_state`  | Current page, rows of the visible lists (devices with connectivity, sockets with power state), `busy` state, dialogs; settings with `include_settings`. |
| `wait_for_idle` | Waits until no device enumeration or device operation runs (default at most 10 s, `timeout_ms`), then returns the state; `ignore_enumeration` waits for device operations only. |
| `list_widgets`  | Readable and interactive widgets of every open window with object names, texts and states; positions and sizes with `include_geometry`.                |
| `click`         | Clicks a widget by object name, a list row (`list` + `row`, or `list` + `id` for a device), or a widget inside a row. Answers once the click ran; a click that a dialog, page change or running action blocks by then is reported as not performed. |
| `set_text`      | Types into a text field, optionally pressing Enter (`submit`).                                            |
| `answer_dialog` | Clicks a button of the open dialog by its text (e.g. `Yes` / `No`).                                       |
| `screenshot`    | PNG of the main window, the open modal dialog or a named widget, at logical size; `max_width` shrinks it, `native_resolution` keeps physical pixels. |

The tools carry MCP annotations: `get_ui_state`, `wait_for_idle`, `list_widgets` and `screenshot`
are marked read-only; `click`, `set_text` and `answer_dialog` are marked destructive and not
idempotent, and `click` and `set_text` as reaching beyond the application (they can switch sockets
or log in to a device). Clients that ask before acting use these hints.

Actions run on the UI event loop and device I/O happens in the background, so call `wait_for_idle`
after an action to get the resulting state. Combine with fake devices to test without hardware: set
`LIBSOKKETTER_TEST_DEVICE_NUMBER` to the device count and, to exercise the login page,
`LIBSOKKETTER_TEST_DEVICE_PASSWORD` to the password the fake devices accept. Set
`LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS` to make every save of a fake device fail, to see how a change
that cannot be saved is reported.

### Result legend

Each execution table has one result column per supported OS: **Result: Windows** (Windows 10/11),
**Result: Linux** (Ubuntu 20.04+), **Result: macOS** (macOS 10.15+ Apple Silicon). 

Fill each cell with one of: ✅ Pass · ❌ Fail · ⚠️ Blocked/NA · ⬜ Not run. 

Note the build flavor (static/shared) and app version (`--version` / About page) with the run. 
Mark a cell ⚠️ when a case does not apply to that platform (e.g. Windows-only title-bar theming).

---

# Test cases

Run tests case on each supported OS and record the outcome in the matching result column.

## A. Command-line interface (`sokketter-cli`)

Verify both `stdout`/`stderr` content and the process exit code. The cases are split into two groups:
**parsing** (`CLI-PRS-*`) — everything that runs with **no device online** (help/version, option
validation, and errors raised before any device is resolved); and **hardware** (`CLI-HW-*`) — cases
that require at least one real device to be online.

> **Exit-code contract:** the CLI collapses every CLI11 parse-error code (100+) onto the documented
> contract — **`0`** for success (including `--help`/`--version`) and **`1`** for any failure. See
> [cli_parser.cpp](sokketter-cli/sources/cli_parser.cpp) `application.exit()` handling. Do **not**
> expect CLI11's raw `106`/`108`/`109` codes.

### A1. Parsing (no devices required)

| ID         | Command                                                | Expected                                                                                                                                                                     | Result: Windows | Result: Linux | Result: macOS |
| ---------- | ------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------- | ------------- | ------------- |
| CLI-PRS-01 | `sokketter-cli` (no args)                              | Exit `1`; stderr `A subcommand is required`.                                                                                                                                 | ⬜               | ⬜             | ⬜             |
| CLI-PRS-02 | `sokketter-cli --help` / `-h`                          | Exit `0`; prints the descriptive help text.                                                                                                                                  | ⬜               | ⬜             | ⬜             |
| CLI-PRS-03 | `sokketter-cli --version` / `-v`                       | Exit `0`; prints `sokketter-cli version …`.                                                                                                                                  | ⬜               | ⬜             | ⬜             |
| CLI-PRS-04 | `sokketter-cli list` (no devices)                      | Exit `0`; **stdout** `Listing available devices…` then `No devices found.` (empty bus is a valid answer, not a failure — scripts must match the message, not the exit code). | ⬜               | ⬜             | ⬜             |
| CLI-PRS-05 | `sokketter-cli list power` / `power list`              | Exit `1`; `list power` → stderr `The following argument was not expected: …` (list is a leaf); `power list` → stderr `A subcommand is required` (power is a command group needing status/on/off/toggle). | ⬜               | ⬜             | ⬜             |
| CLI-PRS-06 | `power status -i 1 -n <serial>`                        | Exit `1`; stderr `--device-at-index excludes --device-with-serial`.                                                                                                          | ⬜               | ⬜             | ⬜             |
| CLI-PRS-07 | `power status` (no device flag)                        | Exit `1`; stderr `[Option Group: …] is required.`.                                                                                                                           | ⬜               | ⬜             | ⬜             |
| CLI-PRS-08 | `power status -n <missing>`                            | Exit `1`; stderr `No device was found for serial "<missing>".`.                                                                                                              | ⬜               | ⬜             | ⬜             |
| CLI-PRS-09 | `power on --help` (and status/off/toggle)              | Exit `0`; help text shown (help precedence over subcommand).                                                                                                                 | ⬜               | ⬜             | ⬜             |
| CLI-PRS-10 | Windows-style `/help`, mixed case `LIST`, underscores  | Parsed the same as canonical forms (`ignore_case` / `ignore_underscore` / windows options).                                                                                  | ⬜               | ⬜             | ⬜             |
| CLI-PRS-11 | `sokketter-cli list --include-device-types ethernet`   | Exit `0`; Ethernet/LAN include filter is accepted.                                                                                                                           | ⬜               | ⬜             | ⬜             |
| CLI-PRS-12 | `sokketter-cli list --include-device-types lan`        | Exit `0`; LAN alias is accepted and behaves the same as `ethernet`.                                                                                                          | ⬜               | ⬜             | ⬜             |
| CLI-PRS-13 | `power status -i 0`                                    | Exit `1`; stderr `Device index 0 is out of range (valid range starts from 1).`.                                                                                              | ⬜               | ⬜             | ⬜             |
| CLI-PRS-14 | `power status -i 1 -t garbage`                         | Exit `1`; stderr `Unknown device type: garbage. Available types are: USB, ETHERNET, LAN.`; **no** update-notification line (validation runs before the update check).        | ⬜               | ⬜             | ⬜             |
| CLI-PRS-15 | `list --include-device-types ,usb`                     | Exit `1`; stderr `Empty device type in --include-device-types. …` (leading comma → empty token; likewise a trailing comma or an empty value).                                | ⬜               | ⬜             | ⬜             |
| CLI-PRS-16 | `list --include-device-types " "`                      | Exit `1`; stderr `Empty device type in --include-device-types. …` (whitespace-only token).                                                                                   | ⬜               | ⬜             | ⬜             |
| CLI-PRS-17 | `list --include-device-types=usb`                      | Exit `0`; `=`-form accepted (normalization stops at `=`).                                                                                                                    | ⬜               | ⬜             | ⬜             |
| CLI-PRS-18 | `power status -i 1` (no devices)                       | Exit `1`; stderr `Device index 1 is out of range (no devices are available).`.                                                                                               | ⬜               | ⬜             | ⬜             |
| CLI-PRS-19 | `power status -i 18446744073709551615` / `…616`        | `SIZE_MAX` parses and is reported out of range; `SIZE_MAX + 1` exits `1` with an argument-conversion error.                                                                  | ⬜               | ⬜             | ⬜             |
| CLI-PRS-20 | `list list` / `power status status`                    | Exit `1`; stderr `The following argument was not expected: …`.                                                                                                               | ⬜               | ⬜             | ⬜             |
| CLI-PRS-21 | `login` (no device flag) / `logout`                    | Exit `1`; stderr `[Option Group: --device-at-index or --device-with-serial] is required.` (the device group is required on both authentication subcommands).                   | ⬜               | ⬜             | ⬜             |
| CLI-PRS-22 | `login -i 1 --password x` (no `--authentication-type`) | Exit `1`; stderr `The --authentication-type option is required for the login subcommand. Available types are: PASSWORD.`.                                                   | ⬜               | ⬜             | ⬜             |
| CLI-PRS-23 | `login -i 1 --authentication-type certificate --password x` | Exit `1`; stderr `Unknown authentication type: certificate. Available types are: PASSWORD.`.                                                                                | ⬜               | ⬜             | ⬜             |
| CLI-PRS-24 | `login -i 1 --authentication-type PASSWORD` (no `--password`) | Exit `1`; stderr `The --password option is required for the PASSWORD authentication type.`.                                                                                | ⬜               | ⬜             | ⬜             |
| CLI-PRS-25 | `login --help` / `logout --help`                       | Exit `0`; help text shown (help precedence over subcommand).                                                                                                                | ⬜               | ⬜             | ⬜             |
| CLI-PRS-26 | `logout -i 1 --password x`                             | Exit `1`; stderr `The following arguments were not expected: …` (the logout subcommand accepts no authentication options).                                                 | ⬜               | ⬜             | ⬜             |
| CLI-PRS-27 | `LOGIN --device_at_index 1 --authentication_type certificate` | Exit `1`; mixed case and underscore-spelling aliases parse identically to the canonical forms (reach the same validation error).                                          | ⬜               | ⬜             | ⬜             |
| CLI-PRS-28 | `logout -i 1` (fake device with `LIBSOKKETTER_TEST_DEVICE_NUMBER` and `LIBSOKKETTER_TEST_DEVICE_PASSWORD` set, no stored credentials) | Exit `1`; stderr `No credentials are stored for this device.` (logout reports a no-op as a failure). Also asserted by MAN-CLI-41. | ⬜               | ⬜             | ⬜             |

### A2. Hardware (devices are required)

| ID        | Command                                                | Expected                                                                                                                                               | Result: Windows | Result: Linux | Result: macOS |
| --------- | ------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------ | --------------- | ------------- | ------------- |
| CLI-HW-01 | `sokketter-cli list` (N devices)                       | Exit `0`; numbered device list printed.                                                                                                                | ⬜               | ⬜             | ⬜             |
| CLI-HW-02 | `power status -i 1 -s 1`                               | Exit `0`; prints device + `Socket 1: … status: off`.                                                                                                   | ⬜               | ⬜             | ⬜             |
| CLI-HW-03 | `power status -n <serial> -s 1`                        | Exit `0`; same output selected by serial.                                                                                                              | ⬜               | ⬜             | ⬜             |
| CLI-HW-04 | `power on -i 1` (no `--sockets`)                       | Exit `0`; **all** sockets report `turned on.`.                                                                                                         | ⬜               | ⬜             | ⬜             |
| CLI-HW-05 | `power on -i 1 -s 1`                                   | Exit `0`; only socket 1 reports `turned on.`.                                                                                                          | ⬜               | ⬜             | ⬜             |
| CLI-HW-06 | `power off -i 1 -s 1 2`                                | Exit `0`; sockets 1 and 2 report `turned off.`.                                                                                                        | ⬜               | ⬜             | ⬜             |
| CLI-HW-07 | `power toggle -i 1 -s 1` twice                         | Exit `0`; socket returns to its original state after two toggles.                                                                                      | ⬜               | ⬜             | ⬜             |
| CLI-HW-08 | `power status -i 1 -s 0` and `-s 99`                   | Exit `1`; stderr `Socket index … is out of range (valid range: 1-N).` (1-based indices).                                                               | ⬜               | ⬜             | ⬜             |
| CLI-HW-09 | `power status -i 1 -t usb`                             | Exit `0`; `--include-device-types` is accepted on the `power` subcommand and resolves index 1 against the USB selection.                               | ⬜               | ⬜             | ⬜             |
| CLI-HW-10 | `power status -i 1 -t ethernet` (Ethernet device online) | Exit `0`; a real Ethernet (EG-PMxx-LAN) device stays addressable by index under an Ethernet-only selection. Requires an actual Ethernet device; mark ⚠️ if none is available. | ⬜               | ⬜             | ⬜             |
| CLI-HW-11 | `power status -n <real Ethernet serial> -t ethernet`   | Exit `0`; a real Ethernet (EG-PMxx-LAN) device stays addressable by serial under an Ethernet-only selection. Requires an actual Ethernet device; mark ⚠️ if none is available. | ⬜               | ⬜             | ⬜             |
| CLI-HW-12 | `power status -n <real USB serial> -t ethernet`        | Exit `1`; stderr `No device was found for serial "<serial>".` (serial outside the selection is reported as not found).                                 | ⬜               | ⬜             | ⬜             |
| CLI-HW-13 | `power status -i 1 -s 4` then `-s 5` (4-socket device) | `-s 4` exits `0`; `-s 5` exits `1` with an out-of-range message naming the valid range. On a 1-socket device the range is printed degenerate as `1-1`. | ⬜               | ⬜             | ⬜             |
| CLI-HW-14 | `power status -i N` then `-i N+1` (N devices present)  | `-i N` exits `0`; `-i N+1` exits `1` with an out-of-range message naming the valid range.                                                              | ⬜               | ⬜             | ⬜             |
| CLI-HW-15 | `power off -i 1 -s 2 1` and `-s 1 1 2 2`               | Exit `0`; sockets are reported in **sorted** order, and repeated indices are applied **once** (one `turned off.` line per socket).                     | ⬜               | ⬜             | ⬜             |
| CLI-HW-16 | Connect a new device, then inspect `devices.json`.     | Device appended with type/id/name/description/auth/address/sockets.                                                                    | ⬜               | ⬜             | ⬜             |
| CLI-HW-17 | Corrupt/partial `devices.json`.                        | The CLI logs an error and starts with a usable (empty) database instead of crashing.                                                   | ⬜               | ⬜             | ⬜             |
| CLI-HW-18 | Gembird SIS-PM: plug in; `list`; toggle each of 4 sockets. | Detected as `Gembird SIS-PM`; 4 sockets switch physically; status reads back.                                                         | ⬜               | ⬜             | ⬜             |
| CLI-HW-19 | Gembird MSIS-PM: plug in; toggle the single socket.    | Detected as `Gembird MSIS-PM`; 1 socket switches.                                                                                      | ⬜               | ⬜             | ⬜             |
| CLI-HW-20 | Gembird MSIS-PM (2): plug in; toggle the single socket. | Detected as `Gembird MSIS-PM (2)`; 1 socket switches.                                                                                  | ⬜               | ⬜             | ⬜             |
| CLI-HW-21 | Energenie EG-PMS: plug in; toggle each of 4 sockets.   | Detected as `Energenie EG-PMS`; serial read from device; 4 sockets switch.                                                             | ⬜               | ⬜             | ⬜             |
| CLI-HW-22 | Energenie EG-PMS2: plug in; toggle each of 4 sockets.  | Detected as `Energenie EG-PMS2`; 4 sockets switch.                                                                                     | ⬜               | ⬜             | ⬜             |
| CLI-HW-23 | EG-PMxx-LAN: discover on LAN; address by serial; toggle each of 4 sockets; read status. | Detected via MAC/port; addressable by serial; 4 sockets switch; status echoed back.                          | ⬜               | ⬜             | ⬜             |
| CLI-HW-24 | Linux, any USB: run without udev rules, then with them. | Without rules: access denied/enumeration fails; with rules: works.                                                                    | ⚠️               | ⬜             | ⚠️             |
| CLI-HW-25 | EG-PMxx-LAN: `login -n <serial> -t ethernet --authentication-type PASSWORD --password <wrong>`. | Exit `1`; stderr `Authentication failed: the device did not accept the password.`; the wrong password is **not** persisted to `devices.json`. | ⬜               | ⬜             | ⬜             |
| CLI-HW-26 | EG-PMxx-LAN: `login -n <serial> -t ethernet --authentication-type PASSWORD --password <correct>`. | Exit `0`; stdout `Authenticated successfully.`; the password is persisted to `devices.json`.                                       | ⬜               | ⬜             | ⬜             |
| CLI-HW-27 | USB device (no auth): `login -n <serial> --authentication-type PASSWORD --password x` and `logout -n <serial>`. | Exit `1` for both; stderr `The device's authentication mechanism (None) does not match --authentication-type PASSWORD.` (login) / `Device does not require authentication.` (logout). | ⬜               | ⬜             | ⬜             |
| CLI-HW-28 | EG-PMxx-LAN: after a successful `login`, a separate `power` invocation succeeds using the stored credentials; after `logout`, authentication is required again. | `Authenticated successfully.`; power operation exits `0` (stored credentials reused); `Stored credentials removed.`; the next power operation fails until re-authenticated. | ⬜               | ⬜             | ⬜             |
| CLI-HW-29 | EG-PMxx-LAN: `login -n <serial> --authentication-type PASSWORD --password x` while the device is powered off / unplugged. | Exit `1`; stderr `Device is not reachable (is it connected?).` (reachability reported instead of a credential rejection).            | ⬜               | ⬜             | ⬜             |
| CLI-HW-30 | EG-PMxx-LAN: after a successful `login`, `logout -n <serial>` twice in a row. | First run exit `0` with `Stored credentials removed.`; second run exit `1` with `No credentials are stored for this device.`; `devices.json` keeps `authentication-password` empty. | ⬜               | ⬜             | ⬜             |

## B. Graphical interface (`sokketter`)

The cases are split into two groups: **functional** (`UI-FUN-*`) — everything that runs with **no
device present** (window chrome, empty list, Settings, About, theme); and **hardware** (`UI-HW-*`) —
cases that require at least one device real to be present.

### B1. Functional (no device required)

| ID        | Steps                                                        | Expected                                                                     | Result: Windows | Result: Linux | Result: macOS |
| --------- | ------------------------------------------------------------ | ---------------------------------------------------------------------------- | --------------- | ------------- | ------------- |
| UI-FUN-01 | Launch the app.                                              | Main window opens at the persisted geometry.                                 | ⬜               | ⬜             | ⬜             |
| UI-FUN-02 | With no devices present.                                     | The empty-list placeholder item is shown; clicking it does nothing.          | ⬜               | ⬜             | ⬜             |
| UI-FUN-03 | Click the refresh control.                                   | Device list re-enumerates.                                                   | ⬜               | ⬜             | ⬜             |
| UI-FUN-04 | Resize the window.                                           | List items reflow to the available width without clipping.                   | ⬜               | ⬜             | ⬜             |
| UI-FUN-05 | Open Settings; click "open data folder".                     | Storage folder opens in the OS file manager.                                 | ⬜               | ⬜             | ⬜             |
| UI-FUN-06 | Change theme radio (Auto/Light/Dark).                        | Whole app (incl. dialogs, list items) restyles live.                         | ⬜               | ⬜             | ⬜             |
| UI-FUN-07 | With theme = Auto, change the OS light/dark mode.            | App follows the OS theme; Windows title bar switches; macOS detection fires. | ⬜               | ⬜             | ⬜             |
| UI-FUN-08 | Open About.                                                  | Shows version, git hash, build date, license line, and components list.      | ⬜               | ⬜             | ⬜             |
| UI-FUN-09 | Open the License dialog; switch tabs.                        | Dialog opens, tabs render, OK closes it; respects the current theme.         | ⬜               | ⬜             | ⬜             |
| UI-FUN-10 | Change UI settings, move/resize the window, close, relaunch. | Geometry restored from `sokketter-ui.json`.                                  | ⬜               | ⬜             | ⬜             |
| UI-FUN-11 | Enable **MCP server** in Settings; send an MCP `initialize` to the shown endpoint; disable it again. | Status shows `Listening on http://127.0.0.1:48765/mcp` and the request succeeds; after disabling, status shows `Disabled` and connections are refused. | ⬜               | ⬜             | ⬜             |
| UI-FUN-12 | Enable **MCP server**, close and relaunch; then occupy the port with another program and relaunch. | Setting persists and the server starts on launch; with the port taken, the status shows the listen error and the app keeps working. | ⬜               | ⬜             | ⬜             |
| UI-FUN-13 | With **MCP server** enabled, change **MCP server port** to another free port and press Enter; then enter `abc` and `70000` and press Enter; relaunch. | Status shows the new endpoint; invalid entries show an "Invalid port" message and keep the server running on the previous port; the old port refuses connections, the new one answers; the port persists after relaunch. | ⬜               | ⬜             | ⬜             |
| UI-FUN-14 | Windows: in Settings, switch the theme repeatedly between Auto, Light and Dark, including Light → Dark, both slowly and in quick succession. | After each switch settles, the title bar matches the theme (Auto follows the OS); it never stays light while the window is dark. | ⬜               | ⚠️             | ⚠️             |

### B2. Hardware (device required)

Rows are listed in **recommended execution order**: consecutive cases deliberately share
hardware, app state, and navigation so that replugs, restarts, and page switches are
minimized. The order assumes the environment that is currently on hand — **one Energenie
EG-PMS2 (USB, 4 sockets, no auth)** and **one EG-PMxx-LAN (Ethernet, 4 sockets, password
auth)** — and no other device:

- `UI-HW-01`–`UI-HW-07`: **nothing plugged in**; a legacy `devices.json` supplies the
  saved-but-offline entries. `UI-HW-06` is the only app restart, verifying those edits
  survived it; `UI-HW-07` exercises the bus filters against the saved-but-offline list.
- `UI-HW-08`–`UI-HW-20`: the EG-PMS2 is plugged in once (`UI-HW-08` sets up Linux udev
  rules while doing it) and stays connected through detection, socket interaction, the
  Configure forms, and the single-device reset case.
- `UI-HW-21`–`UI-HW-27`: the LAN device is plugged in and authenticated; both devices are
  now online, so the two-device reset case `UI-HW-28` needs no extra replugging (set the
  10 s reset on a LAN socket via its Configure page first). `UI-HW-29` clears the reset
  back to 0 ms.
- `UI-HW-30`–`UI-HW-34`: unplug the LAN device, then the USB one, reusing the resulting
  disconnected entries for the delete cases.
- `UI-HW-35`–`UI-HW-38`: per-device detection cases for hardware that is **not available**
  right now — parked at the end and marked ⚠️ until those devices are on hand.

| ID        | Steps                                                                                                          | Expected                                                                                              | Result: Windows | Result: Linux | Result: macOS |
| --------- | -------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------- | --------------- | ------------- | ------------- |
| UI-HW-01  | Load an old `devices.json` with no `authentication-type`.                                                      | Loads without error; auth type defaults from the device class (backwards compatible).                 | ⬜               | ⬜             | ⬜             |
| UI-HW-02  | Observe a disconnected saved device.                                                                           | Item shows disconnected state and is not interactive for switching.                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-03  | Click a saved but **offline/disconnected** device (no auth or valid saved credentials).                        | Skips authentication and proceeds straight to the socket list; no connection attempt is forced.       | ⬜               | ⬜             | ⬜             |
| UI-HW-04  | Click a saved but **offline/disconnected** device (with auth but without valid saved credentials).             | Sockets are disabled (cannot toggle while offline), but configuration is still editable and persists. | ⬜               | ⬜             | ⬜             |
| UI-HW-05  | On an **offline** device's socket list, open the edit → Configure page, change device/socket fields, and Save. | Sockets are disabled (cannot toggle while offline), but configuration is still editable and persists. | ⬜               | ⬜             | ⬜             |
| UI-HW-06  | Edit any config in application, restart the app.                                                               | Edited values survive the restart.                                                                    | ⬜               | ⬜             | ⬜             |
| UI-HW-07  | Toggle **USB devices** / **Ethernet devices** filters in Settings.                                             | Disallowed bus types are not searched; their saved devices stay listed, shown as offline.             | ⬜               | ⬜             | ⬜             |
| UI-HW-08  | Linux, any USB: run without udev rules, then with them.                                                        | Without rules: access denied/enumeration fails; with rules: works.                                    | ⚠️               | ⬜             | ⚠️             |
| UI-HW-09  | Energenie EG-PMS2: plug in; toggle each of 4 sockets.                                                          | Detected as `Energenie EG-PMS2`; 4 sockets switch.                                                    | ⬜               | ⬜             | ⬜             |
| UI-HW-10  | Click a device with **no** auth (USB).                                                                         | Goes straight to the socket list.                                                                     | ⬜               | ⬜             | ⬜             |
| UI-HW-11  | Click a **connected** device with no auth or valid saved credentials.                                          | `verify_login()` runs on the worker thread; on success the socket list opens.                         | ⬜               | ⬜             | ⬜             |
| UI-HW-12  | In **single-click** mode, click a socket.                                                                      | Socket toggles; status LED updates after the async operation.                                         | ⬜               | ⬜             | ⬜             |
| UI-HW-13  | Rapidly toggle multiple sockets.                                                                               | UI stays responsive (I/O on worker thread); no stuck/disabled sockets.                                | ⬜               | ⬜             | ⬜             |
| UI-HW-14  | Switch to **double-click** mode in Settings, single-click a socket.                                            | Single click does nothing; double click toggles.                                                      | ⬜               | ⬜             | ⬜             |
| UI-HW-15  | Open the socket list edit → Configure page.                                                                    | Device edit form + one form per socket are shown.                                                     | ⬜               | ⬜             | ⬜             |
| UI-HW-16  | Use Configure/back controls.                                                                                   | Navigation returns without saving.                                                                    | ⬜               | ⬜             | ⬜             |
| UI-HW-17  | Change device name/description and Save.                                                                       | New values persist and appear in the device/socket lists after restart.                               | ⬜               | ⬜             | ⬜             |
| UI-HW-18  | Change socket name/description and Save.                                                                       | New values persist.                                                                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-19  | Set a socket configurable-reset value (validated integer).                                                     | Only non-negative integers accepted; reset button appears when > 0.                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-20  | Configure a socket reset to a known interval, press reset, and watch the socket.                               | Socket powers OFF, then automatically powers back ON after exactly the configured interval.           | ⬜               | ⬜             | ⬜             |
| UI-HW-21  | Click an EG-PMxx-LAN device (password auth).                                                                   | Redirected to the password page.                                                                      | ⬜               | ⬜             | ⬜             |
| UI-HW-22  | Use the back control on the auth page.                                                                         | Returns to the device list.                                                                           | ⬜               | ⬜             | ⬜             |
| UI-HW-23  | Enter a wrong password.                                                                                        | `Authentication failed: the device did not accept the password. Please try again.`; stays on the page. | ⬜               | ⬜             | ⬜             |
| UI-HW-24  | Enter the correct password and log in (button or Enter).                                                       | `Authentication succeed!`; socket list opens; password saved.                                         | ⬜               | ⬜             | ⬜             |
| UI-HW-25  | EG-PMxx-LAN: discover on LAN; authenticate; toggle each of 4 sockets; read status.                             | Detected via MAC/port; password login works; 4 sockets switch; status echoed back.                    | ⬜               | ⬜             | ⬜             |
| UI-HW-26  | After authenticating for the first time, visit the device page, go back and open the same device               | Entering password once again is not required                                                          | ⬜               | ⬜             | ⬜             |
| UI-HW-27  | Proceed to LAN device settings, change anything, save and go back to socket list.                              | Socket are having the same status as before (ON or OFF) and not UNKNOWN                               | ⬜               | ⬜             | ⬜             |
| UI-HW-28  | Requires ≥2 devices: set a 10 s reset on a socket of each; start the reset on the first device, then without waiting open the second device and start its reset. | Both resets run concurrently and both complete successfully (each socket back ON after its interval). | ⬜               | ⬜             | ⬜             |
| UI-HW-29  | Socket with reset = 0 ms.                                                                                      | Reset button is hidden.                                                                               | ⬜               | ⬜             | ⬜             |
| UI-HW-30  | Any LAN: unplug the device mid-session.                                                                        | Device shown as disconnected; operations fail gracefully; no crash.                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-31  | Reconnect a device whose saved password no longer works.                                                       | Auto-redirect back to the authentication page.                                                        | ⬜               | ⬜             | ⬜             |
| UI-HW-32  | Any USB: unplug the device mid-session.                                                                        | Device shown as disconnected; operations fail gracefully; no crash.                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-33  | Delete/forget the device, choose **No**.                                                                       | Nothing is deleted.                                                                                   | ⬜               | ⬜             | ⬜             |
| UI-HW-34  | Delete/forget the device, confirm the warning dialog with **Yes**.                                             | Device removed from list and `devices.json`; returns to device list.                                  | ⬜               | ⬜             | ⬜             |
| UI-HW-35  | Gembird SIS-PM: plug in; open the device; toggle each of 4 sockets.                                           | Detected as `Gembird SIS-PM`; 4 sockets switch physically; status reads back.                         | ⚠️               | ⚠️             | ⚠️             |
| UI-HW-36  | Energenie EG-PMS: plug in; toggle each of 4 sockets.                                                           | Detected as `Energenie EG-PMS`; serial read from device; 4 sockets switch.                            | ⚠️               | ⚠️             | ⚠️             |
| UI-HW-37  | Gembird MSIS-PM: plug in; toggle the single socket.                                                            | Detected as `Gembird MSIS-PM`; 1 socket switches.                                                     | ⚠️               | ⚠️             | ⚠️             |
| UI-HW-38  | Gembird MSIS-PM (2): plug in; toggle the single socket.                                                        | Detected as `Gembird MSIS-PM (2)`; 1 socket switches.                                                 | ⚠️               | ⚠️             | ⚠️             |

## C. Installation packages

Verify the packages produced by the PACKAGE stage of [Build.py](Build.py), installed the way a user
installs them. Use a clean machine or VM: no Qt on `PATH`, no build folder and no earlier
installation, otherwise missing runtime libraries go unnoticed. Cases run on every OS are listed as
**common** (`INST-*`); the rest are **platform-specific** (`INST-WIN-*`, `INST-LNX-*`, `INST-MAC-*`).

| Platform | Package                                    | Contents                                                                                                                                                                                                                                                       |
| -------- | ------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Windows  | `sokketter-<version>-…-setup.exe`          | Inno Setup installer: `sokketter.exe`, `sokketter-cli.exe`, Qt runtime, uninstaller, Start-menu shortcut, optional desktop icon. Per-user install by default (`%LOCALAPPDATA%\Programs\sokketter`), all users (`C:\Program Files\sokketter`) on request. Does not add the CLI to `PATH`. |
| Windows  | `sokketter-<version>-….zip`                | The same files as the installer, for unpacking anywhere.                                                                                                                                                                                                       |
| Linux    | `sokketter-<version>-….deb`                | `/usr/bin/sokketter`, `/usr/bin/sokketter-cli`, `/usr/share/applications/sokketter.desktop`, the icon and `/lib/udev/rules.d/60-sokketter.rules`; `postinst`/`postrm` reload the udev rules and the desktop database. Qt comes from the distribution's packages. |
| Linux    | `sokketter-<version>-….zip`                | `sokketter.AppImage` and `sokketter-cli`.                                                                                                                                                                                                                      |
| macOS    | `sokketter-<version>-….dmg`                | `sokketter.app`, `sokketter-cli` and an `Applications` link. Ad-hoc signed, not notarized.                                                                                                                                                                     |
| macOS    | `sokketter-<version>-….zip`                | The same app and CLI.                                                                                                                                                                                                                                          |
| All      | `sokketter-cli-<version>-….zip`            | The CLI alone.                                                                                                                                                                                                                                                 |

Build.py already checks part of this on every package build: the Windows installer is installed
silently into a temporary folder, checked for the UI, CLI, Qt runtime and uninstaller, and
uninstalled again; the `.deb` is inspected with `dpkg-deb` (not installed). These checks do not
replace the cases below.

### Method

The **Method** column says how a case is executed:

- **Shell**: commands, exit codes and files; an AI agent with terminal access can run these.
- **Manual**: installer wizards, OS security prompts, launchers and file managers. Needs a person or
  desktop-control tooling.

Silent installation and removal:

| Package     | Install                                                                                                                                                               | Remove                                                                                    |
| ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Windows     | `sokketter-…-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=install.log` (`/CURRENTUSER` or `/ALLUSERS` to choose the install mode; `/ALLUSERS` needs elevation) | `"<install folder>\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART`                |
| Linux .deb  | `sudo apt install ./sokketter-….deb`                                                                                                                                  | `sudo apt remove sokketter` / `sudo apt purge sokketter`                                  |
| AppImage    | Unzip, `chmod +x sokketter.AppImage`                                                                                                                                  | Delete the file                                                                           |
| macOS       | `hdiutil attach sokketter-….dmg`, `cp -R /Volumes/sokketter/sokketter.app /Applications/`, `hdiutil detach /Volumes/sokketter`                                       | `rm -rf /Applications/sokketter.app`                                                      |

### C1. Common

| ID      | Method | Steps                                                                                                                                                           | Expected                                                                                                                                         | Result: Windows | Result: Linux | Result: macOS |
| ------- | ------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ | --------------- | ------------- | ------------- |
| INST-01 | Shell  | Install the UI package silently on a clean machine (Windows installer, `.deb`, DMG → `/Applications`).                                                          | Exit `0`; the files listed for the package are in place; no errors in the install log.                                                          | ⬜               | ⬜             | ⬜             |
| INST-02 | Manual | Launch the installed app.                                                                                                                                       | The main window appears without a missing-library or Qt-plugin error.                                                                           | ⬜               | ⬜             | ⬜             |
| INST-03 | Shell  | Run the installed CLI: `sokketter-cli --version` (Windows: from the install folder; Linux: from `PATH`; macOS: from the DMG copy).                             | Exit `0`; the version equals the version in the package file name.                                                                             | ⬜               | ⬜             | ⬜             |
| INST-04 | Shell  | Install the same version again over the existing installation.                                                                                                  | Succeeds; INST-02 still passes.                                                                                                                  | ⬜               | ⬜             | ⬜             |
| INST-05 | Shell  | Install the previous release, save a device and settings, then install the new version over it without uninstalling.                                           | Upgrade succeeds; only one installation is registered; `devices.json` and `sokketter-ui.json` are kept; `sokketter-cli --version` shows the new version. | ⬜               | ⬜             | ⬜             |
| INST-06 | Shell  | Remove the package (see the table above).                                                                                                                       | Binaries, shortcuts or desktop entry are removed; the storage folder (`devices.json`, `sokketter-ui.json`, `logs/`) is left in place as user data. | ⬜               | ⬜             | ⬜             |
| INST-07 | Manual | Start the app from the OS launcher (Start menu, application grid, Launchpad).                                                                                   | The app opens; the sokketter icon is shown in the launcher, taskbar/dock and window.                                                            | ⬜               | ⬜             | ⬜             |
| INST-08 | Shell  | Unpack the `sokketter-cli-<version>-….zip` on a clean machine without Qt or the UI package; run `--version`.                                                    | Runs without missing-library errors; exit `0`.                                                                                                   | ⬜               | ⬜             | ⬜             |

### C2. Platform-specific

| ID          | Method | Steps                                                                                                                                                 | Expected                                                                                                                                                                                    | Result: Windows | Result: Linux | Result: macOS |
| ----------- | ------ | ----------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------- | ------------- | ------------- |
| INST-WIN-01 | Manual | Download the installer from the GitHub release and run it interactively; keep the defaults.                                                          | SmartScreen warns about the unsigned installer and **Run anyway** proceeds; license page shown; no UAC prompt; installs to `%LOCALAPPDATA%\Programs\sokketter`; Start-menu entry created, no desktop icon; **Launch sokketter** on the last page starts the app. | ⬜               | ⚠️             | ⚠️             |
| INST-WIN-02 | Manual | Run the installer and choose to install for all users; tick the desktop-icon task.                                                                   | UAC prompt; installs to `C:\Program Files\sokketter`; Start-menu entry and desktop icon for all users.                                                                                     | ⬜               | ⚠️             | ⚠️             |
| INST-WIN-03 | Shell  | Check the uninstall entry (`HKCU`/`HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{9E2D4F0C-9E5B-4C6A-9F0C-1E2A3B4C5D6E}_is1`), then uninstall from **Settings → Apps**. | Entry shows name `sokketter`, the package version, the publisher and the app icon; uninstalling from Settings removes the installation.                                                    | ⬜               | ⚠️             | ⚠️             |
| INST-WIN-04 | Manual | Unpack the Windows `.zip` to a folder on a clean machine and run `sokketter.exe`.                                                                    | Starts without Qt installed.                                                                                                                                                                | ⬜               | ⚠️             | ⚠️             |
| INST-LNX-01 | Shell  | `sudo apt install ./sokketter-….deb` on a clean installation of the Ubuntu version named in the file name.                                           | apt resolves every dependency (including Qt 6) from the distribution's repositories.                                                                                                       | ⚠️               | ⬜             | ⚠️             |
| INST-LNX-02 | Shell  | `desktop-file-validate /usr/share/applications/sokketter.desktop`; check `/usr/share/icons/hicolor/256x256/apps/sokketter-icon.png`.                  | No validation errors; the icon exists.                                                                                                                                                      | ⚠️               | ⬜             | ⚠️             |
| INST-LNX-03 | Shell  | After installing the `.deb`, check `/lib/udev/rules.d/60-sokketter.rules` and the install output.                                                   | The rule file exists; `postinst` reloaded the udev rules without errors.                                                                                                                    | ⚠️               | ⬜             | ⚠️             |
| INST-LNX-04 | Shell  | `sudo apt purge sokketter`.                                                                                                                           | Binaries, desktop entry, icon and udev rule are removed; `postrm` runs without errors; `dpkg -l sokketter` shows it not installed.                                                         | ⚠️               | ⬜             | ⚠️             |
| INST-LNX-05 | Manual | Unzip the AppImage package, `chmod +x sokketter.AppImage` and run it on a clean machine.                                                             | Starts; where FUSE 2 is missing, the error names `libfuse2` and `--appimage-extract-and-run` works.                                                                                        | ⚠️               | ⬜             | ⚠️             |
| INST-MAC-01 | Manual | Open the DMG in Finder.                                                                                                                               | The window shows the app, the CLI, the `Applications` link and the background image; dragging the app to `Applications` works.                                                             | ⚠️               | ⚠️             | ⬜             |
| INST-MAC-02 | Manual | Download the DMG through a browser (quarantined), install the app and launch it.                                                                     | Gatekeeper blocks the first launch (not notarized); **Open Anyway** in **System Settings → Privacy & Security** allows it; later launches start normally.                                  | ⚠️               | ⚠️             | ⬜             |
| INST-MAC-03 | Shell  | `hdiutil verify sokketter-….dmg`; `codesign --verify --deep --strict /Applications/sokketter.app`; `codesign --verify` on the CLI.                    | Checksum valid; both signatures valid.                                                                                                                                                      | ⚠️               | ⚠️             | ⬜             |
| INST-MAC-04 | Shell  | Copy `sokketter-cli` from the quarantined DMG to `/usr/local/bin` and run it from a terminal.                                                        | Runs, or is blocked by Gatekeeper until `xattr -d com.apple.quarantine` is applied; record which.                                                                                          | ⚠️               | ⚠️             | ⬜             |

## D. Python package (`sokketter` wheels)

The pytest suite in [python/tests/](python/tests) runs against fake strips in the TEST stage of
Build.py and, in CI, against every built wheel. The cases below are the ones it cannot cover:
installing from PyPI on a clean machine, and real strips. Use a fresh virtual environment
(`python -m venv`) with nothing but the wheel installed.

| ID        | Steps                                                                                  | Expected                                                                                                  | Result: Windows | Result: Linux | Result: macOS |
| --------- | -------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------- | --------------- | ------------- | ------------- |
| PY-01     | `pip install sokketter`, then `python -c "import sokketter; print(sokketter.version())"` | Installs without a compiler or Qt; prints the release version.                                           | ⬜               | ⬜             | ⬜             |
| PY-02     | With a USB strip connected: `sokketter.devices()` inside `sokketter.session()`          | The strip is listed; `info.bus` is `DeviceBus.USB`; on Linux only with the udev rules installed.          | ⬜               | ⬜             | ⬜             |
| PY-03     | `strip.power(0, True)`, `strip.power_state(0)`, `strip.toggle(0)`                       | The socket switches; `power_state` matches the strip's LED.                                               | ⬜               | ⬜             | ⬜             |
| PY-04     | With a LAN strip: `strip.log_in(<password>)`, then `strip.power(0, True)`               | Works; a wrong password raises `OperationError` with `PASSWORD_REJECTED`; the password is in no log line. | ⬜               | ⬜             | ⬜             |
| PY-05     | `start_device_search(DeviceFilter(), print, print)`, then leave the interpreter at once | The interpreter exits within a few seconds, without an error.                                             | ⬜               | ⬜             | ⬜             |
| PY-06     | `sokketter.check_for_update_async()`, wait, then `last_update_check_status()`          | `checked_at` is set (HTTPS works with the system's certificates).                                        | ⬜               | ⬜             | ⬜             |

---

# Future development

Test-case IDs are prefixed `AUTO-`.

## Current state

| Suite            | Location                                               | Status                                                                                                                                                                                                                                                     |
| ---------------- | ------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| CLI parser tests | [sokketter-cli/tests](sokketter-cli/tests)             | Present — options, subcommands, general parsing, plus full `CLI-PRS-01`…`CLI-PRS-28` / `CLI-HW-01`…`CLI-HW-30` and authentication (login/logout) coverage (short flags, mixed case, windows-style, underscore aliasing, dedup, validate-before-hardware, actions via serial, multi-socket toggle, conversion errors). |
| UI tests         | [sokketter-ui/tests](sokketter-ui/tests)               | MCP server — HTTP handling (origin and content checks, limits, keep-alive, pipelining), JSON-RPC, tool results, asynchronous tools, restart and stop — and the MCP UI tools against a test window built from the real list row widgets, on Qt's offscreen platform (state, clicks and their re-checks, dialogs, text fields, waiting, screenshots). The application's own pages are still only tested manually / through the MCP server. |
| kommpot tests    | [third-party/kommpot/tests](third-party/kommpot/tests) | Vendored; do not edit.                                                                                                                                                                                                                                     |

## Recommended tooling

| Layer                     | Tool                                                       | Rationale                                                                                       |
| ------------------------- | ---------------------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| CLI unit + integration    | **GoogleTest + GMock**                                     | Already fetched (v1.16.0) and wired via `gtest_discover_tests`; matches existing CLI tests.     |
| GUI (widget-level)        | **Qt Test (`QtTest`)**                                     | Free, ships with Qt6; `QTest::mouseClick`, `QSignalSpy`, and event injection cover the widgets. |
| GUI (optional end-to-end) | **Squish for Qt**                                          | Commercial; only if scripted full-app E2E is required beyond Qt Test.                           |
| Coverage                  | **lcov/gcov** (Linux/macOS), **OpenCppCoverage** (Windows) | `get_coverage.sh` already uses lcov; OpenCppCoverage fills the Windows gap.                     |
| Memory / UB               | **ASan + UBSan** (Clang/GCC)                               | Catch leaks and UB in device/serialization code on Linux/macOS.                                 |
| Static analysis           | **clang-tidy + cppcheck**                                  | Enforce the project C++ conventions and catch defects pre-merge.                                |
| CI orchestration          | **GitHub Actions** via [Build.py](Build.py)                | Existing pipeline; extend with a test matrix across the three platforms.                        |

## L1 — UI automation (new Qt Test target)

Widget-level tests with `QtTest`.

| ID | Under test | Derived from | Notes                                                                                                                                                    |
| ---------- | ---------------------------------------------- | --------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| AUTO-UI-01 | Device list population + empty placeholder | UI-FUN-01/02 | Assert item widgets after enumeration.                                                                                                                   |
| AUTO-UI-02 | Bus filter behavior | UI-HW-07 | Toggle checkboxes → `repopulate_device_list`.                                                                                                            |
| AUTO-UI-03 | Socket toggle single vs double click | UI-HW-12/14 | `QTest::mouseClick` / `mouseDClick`; `QSignalSpy` on state change.                                                                                       |
| AUTO-UI-04 | Configurable-reset flow | UI-HW-20/29 | `toggleResetButton` signal; button hidden at 0 ms.                                                                                                       |
| AUTO-UI-05 | `DeviceEditForm` / `SocketEditForm` round-trip | UI-HW-15/17/19 | Set fields → `configuration()` returns them; integer validator enforced.                                                                                 |
| AUTO-UI-06 | Settings persistence | UI-FUN-10 | `app_settings_storage` round-trip for toggle/theme/geometry/filters.                                                                                     |
| AUTO-UI-07 | Theme switch | UI-FUN-06 | Stylesheet changes on `ThemeChange`.                                                                                                                     |
| AUTO-UI-08 | Auth page routing | UI-HW-10/21 | No-auth → socket list; password device → auth page.                                                                                                      |
| AUTO-UI-09 | Offline-device click routing | UI-HW-03/04 | Offline saved device → socket list without `verify_login()`; connected device with failing auth → auth page. Needs a saved-but-disconnected fixture.     |
