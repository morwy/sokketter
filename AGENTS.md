# AGENTS.md

Guidance for AI coding agents working in the **sokketter** repository. See [README.md](README.md) for the user-facing overview, supported platforms, and supported devices.

## Project layout

Cross-platform C++17 project. Three first-party components plus vendored dependencies:

- [libsokketter/](libsokketter) — core library. Public API is [libsokketter/include/libsokketter.h](libsokketter/include/libsokketter.h); implementation lives in `sources/` (internal headers are **not** shipped).
- [sokketter-cli/](sokketter-cli) — command-line front end built on CLI11 ([cli_parser.cpp](sokketter-cli/sources/cli_parser.cpp)).
- [sokketter-ui/](sokketter-ui) — Qt6 Widgets GUI (AUTOMOC/AUTORCC/AUTOUIC, `.ui` files).
- [third-party/](third-party) — **vendored, do not edit**. `kommpot` is the USB/Ethernet/HTTP communication layer sokketter is built on (it owns the `curl` dependency); `googletest` is fetched by CMake ([ThirdPartyFetch.cmake](ThirdPartyFetch.cmake)).

## Build & test

Build locally by calling Build.py Python script. Build.py allows selecting which actions to perform (configure, build, test, package) by specifying `--stages` (default: all). Always test and build the project by running the following command in a terminal (use `python3` on Linux/macOS):

```powershell
python Build.py --stages CLEAN CONFIGURE BUILD VERIFY TEST
```

NEVER try to build the project by calling CMake directly, as Build.py handles platform-specific quirks and dependencies.

- Tests are opt-in via `-DSOKKETTER_ENABLE_TESTING=true` (GoogleTest, discovered with `gtest_discover_tests`).
- Coverage: [get_coverage.sh](get_coverage.sh) (lcov, non-Windows only). CMake option is `-DSOKKETTER_ENABLE_COVERAGE=true`.
- Fake devices for testing without hardware: set the `LIBSOKKETTER_TEST_DEVICE_NUMBER` env var to the desired count.
- Driving the GUI as an agent: enable the MCP server in the GUI settings (`is_mcp_server_enabled` in `sokketter-ui.json`) and connect to `http://127.0.0.1:48765/mcp` (port configurable in the same settings section, `mcp_server_port`); see the MCP section of [TESTING.md](TESTING.md). Implementation: [http_server.cpp](sokketter-ui/sources/MCP/http_server.cpp) (HTTP connections), [mcp_server.cpp](sokketter-ui/sources/MCP/mcp_server.cpp) (MCP protocol on top of it) and [mcp_ui_tools.cpp](sokketter-ui/sources/MCP/mcp_ui_tools.cpp) (tool registration), with the tools themselves in the `mcp_ui_*` files in the same [MCP/](sokketter-ui/sources/MCP) folder (describing the UI, finding targets, acting, observing).
- Linux requires the udev rules in [udev-rules/](udev-rules) for USB device access.

## Architecture

Power strips use an inheritance chain: public `sokketter::power_strip` → internal `power_strip_base` → `energenie_usb_strip` (every USB model, they share one protocol) or `energenie_lan_strip`, in [libsokketter/sources/devices/](libsokketter/sources/devices). The public class is only an interface (`info`, `apply`, login and socket operations, sockets counted from 0); `power_strip_base` owns a strip's state under one mutex, and its subclasses only talk to the device. The supported models are rows of one table in [power_strip_models.cpp](libsokketter/sources/devices/power_strip_models.cpp), which matches found devices by USB VID/PID or network port.

The library's [sokketter_core](libsokketter/sources/sokketter_core.cpp) only starts and stops its parts, in a fixed order: `logging_session` ([logging.cpp](libsokketter/sources/logging.cpp)), `device_registry` (the known strips and `devices.json`), `device_enumerator` (device searches, one at a time, on its own thread) and `update_checker`. Device searches go through the `device_search` interface ([device_search.h](libsokketter/sources/device_search.h)), so the library tests in [libsokketter/tests/](libsokketter/tests) run them against simulated strips.

Device configuration is persisted as JSON (nlohmann) to `devices.json` under the platform storage path (`C:\ProgramData\sokketter`, `/Users/Shared/sokketter`, `~/.local/share/sokketter`) by [device_registry.cpp](libsokketter/sources/device_registry.cpp), which owns the list of known strips, through [database_storage.cpp](libsokketter/sources/database_storage.cpp). The file is replaced as a whole ([file_replace.cpp](libsokketter/sources/file_replace.cpp)), and it is never written in a session in which it could not be read. LAN devices also persist their last known address (`address` field): on enumeration they are probed there first and only reattached if the answering host's MAC still matches the stored identity, otherwise (no answer, or foreign MAC) the device is searched for again via the regular network search.

**Adding a supported device** is one row in the table in [power_strip_models.cpp](libsokketter/sources/devices/power_strip_models.cpp): storage key, display name, bus, authentication, socket count and identification. A USB model that speaks the same protocol needs nothing else; a new protocol needs a new class under [devices/](libsokketter/sources/devices) and its `create` function in the row. The storage key is what `devices.json` stores, so it must never change once released.

## Conventions

- Follow [.clang-format](.clang-format) (100 cols, 4-space indent, Allman-style braces). Trailing return types (`auto f() -> T`), `snake_case` for classes/functions/files, `#pragma once` + include guards, Doxygen `@brief` comments.
- Logging is spdlog: use the `SOKKETTER_LOGGER` macro in the library and `APP_LOGGER` in the UI, with the `SPDLOG_LOGGER_*` level macros. Never log secrets (e.g. authentication passwords).
- Public library symbols must be annotated with the `EXPORTED` macro (see [export_definitions.h](libsokketter/include/export_definitions.h)).
- Commits follow [Conventional Commits](https://www.conventionalcommits.org); the changelog is generated by git-cliff ([cliff.toml](cliff.toml)).

## Gotchas

- Sources are collected with recursive globs; adding a new `.cpp`/`.h` under an existing component requires re-running CMake configure.
- Qt runtime libraries are only deployed by the PACKAGE stage; to launch a freshly built GUI from `bin/`, put the Qt `bin` folder (e.g. `C:\Qt\6.5.3\msvc2019_64\bin`) on `PATH` first, otherwise it hangs on a missing-DLL error.
