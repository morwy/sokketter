# Changelog

## [1.4.0] - 2026-12-26

### 🚀 Features

- Support for Energenie EG-PMxx-LAN devices (#28) by @morwy
- Native macOS drag-and-drop installation (#32) by @morwy
- Automatic check for the newer versions (#33) by @morwy
- Check for update in the background and notify from cache (#40) by @morwy
- Debian software installation package for Debian, Ubuntu, and other Debian-based Linux (#44) by @morwy
- Installation package for Windows (#45) by @morwy
- Linux ARM64 build by @morwy
- Windows ARM64 build (#49) by @morwy
- *(sokketter-cli)* Extended the test list to increase the code coverage by @morwy
- Re-thought the CLI and UI tests and automated execution of CLI tests (#52) by @morwy
- Persisting IP address and using it as the last known one for device searching (#53) by @morwy
- *(sokketter-cli)* Remote socket log in and out functionality on CLI level (#55) by @morwy
- *(sokketter-ui)* MCP server for AI-driven UI testing (#59) by @morwy

### 🐛 Bug Fixes

- Silent crash on startup due to the invalid or empty configuration and device description files (#29) by @morwy
- Crash after applying new socket configuration several times (#30) by @morwy
- Socket configurable reset is not populated properly (#31) by @morwy
- Power strip description is not being used anywhere (#34) by @morwy
- Empty power strip list is hoverable (#37) by @morwy
- MacOS build periodic failure on disk image ejection (#38) by @morwy
- Switched supplementary labels to Sublabel style (#39) by @morwy
- Build script issues on Windows (#42) by @morwy
- Empty power strip list does not resize properly (#43) by @morwy
- Excessive log spam in sokketter-cli (#47) by @morwy
- Partial power changes on invalid socket index (no pre-validation) by @morwy
- *(sokketter-cli)* Power command return values are ignored and always reported as success by @morwy
- *(sokketter-cli)* Sokketter library initialization return value ignored by @morwy
- *(sokketter-cli)* [**breaking**] Made --device-at-index option be 1-based to correspond to the list command output by @morwy
- *(sokketter-cli)* --include-device-types silently accepts garbage and is additive, not selective by @morwy
- Running ctest tests when the corresponding command is set by @morwy
- *(sokketter-cli)* "No device was found." doesn't say which device by @morwy
- *(sokketter-cli)* Normalize_cli_argument mutates values, not just option names by @morwy
- *(sokketter-cli)* --opt=value form silently corrupts option values by @morwy
- *(sokketter-cli)* Help formatter's own example is invalid by @morwy
- *(sokketter-cli)* Power with no action subcommand is a silent no-op that exits 0 by @morwy
- *(sokketter-cli)* Empty tokens in --include-device-types produce a confusing error by @morwy
- *(sokketter-cli)* Deinitialize() return value ignored by @morwy
- *(sokketter-cli)* Redundant excludes() between list and power by @morwy
- *(sokketter-cli)* Repeated device->sockets() calls by @morwy
- *(libsokketter)* Test device reports 0 sockets by @morwy
- *(sokketter-cli)* The power path never enumerates devices by @morwy
- *(sokketter-cli)* Power on a device with zero sockets silently succeeds by @morwy
- *(sokketter-cli)* Main discards the command's exit code when deinitialization fails by @morwy
- *(sokketter-cli)* Uncaught exceptions bypass deinitialize() and crash the process by @morwy
- *(sokketter-cli)* Help text misattributes --include-device-types to the power subcommand by @morwy
- *(sokketter-cli)* Windows-style options bypass underscore normalization by @morwy
- *(soketter-cli)* --device-at-index and list numbering address different collections by @morwy
- *(sokketter-cli)* --include-device-types skips ignore_underscore() by @morwy
- *(sokketter-cli)* List with zero devices exits EXIT_FAILURE by @morwy
- *(sokketter-cli)* Argc == 0 edge in parse(argc, normalized_argv.data()) by @morwy
- *(sokketter-cli)* Restrict return codes to 0 and 1 for clarity by @morwy
- *(sokketter-cli)* Power path enumerates devices twice by @morwy
- *(sokketter-cli)* Argv[0] is normalized as if it were an option token by @morwy
- *(sokketter-cli)* "No devices found" is written to stderr although it is a successful result by @morwy
- *(sokketter-cli)* Empty tokens in --include-device-types are silently accepted, contradicting the "rejected, not ignored" comment by @morwy
- *(sokketter-cli)* Power_action fallback silently maps any future power subcommand to toggle by @morwy
- *(sokketter-cli)* Update-check side effects run before subcommand input validation by @morwy
- *(sokketter-cli)* String(TIMESTAMP BUILD_YEAR) makes builds non-reproducible by @morwy
- *(sokketter-cli)* --include-device-types support for the power command by @morwy
- *(sokketter-cli)* USB device enumeration for power commands takes too long by @morwy
- *(sokketter-ui)* UI freeze on application start and device refresh (#54) by @morwy
- Devices are shown online even if they went offline (#56) by @morwy
- *(sokketter-ui)* Title bar stays light after switching to the dark theme on Windows (#60) by @morwy
- *(sokketter-ui)* Window moves up by its title bar height on every relaunch (#62) by @morwy
- *(build)* Uninstall entry is named "sokketter version <version>" instead of "sokketter" (#63) by @morwy
- *(sokketter-ui)* Long names are cut off or need a horizontal scrollbar in a narrow window (#65) by @morwy
- *(sokketter-ui)* Socket shows off after a failed switch and the unreachable device stays connected (#66) by @morwy
- *(sokketter-ui)* About page says BCD instead of BSD license and has spelling mistakes (#68) by @morwy
- *(sokketter-ui)* App does not follow the OS light/dark switch on Linux until relaunched (#69) by @morwy
- *(sokketter-ui)* Devices of a disabled bus stay connected and vanish with both buses off (#70) by @morwy
- *(udev-rules)* USB strips stay inaccessible after installing the udev rule (#71) by @morwy
- *(libsokketter)* Power status reports "off" with exit 0 when the socket state cannot be read (#72) by @morwy
- *(sokketter-ui)* Sockets whose state cannot be read are shown as off (#73) by @morwy
- *(sokketter-ui)* MacOS app bundle uses the placeholder identifier com.example.sokketter-ui (#74) by @morwy
- *(third-party)* Released binaries load curl's optional libraries from Homebrew (#75) by @morwy
- *(sokketter-ui)* MacOS app bundle ships without Qt frameworks and does not start (#76) by @morwy
- *(build)* MacOS DMG ships the app with a broken code signature (#78) by @morwy
- *(sokketter-cli)* An empty --include-device-types value reports a different error than other empty tokens (#79) by @morwy
- *(sokketter-cli)* The CLI cannot reach LAN power strips on macOS 27 (#80) by @morwy

### 💼 Other

- Fixes for Linux ARM64 (#48) by @morwy

### 🚜 Refactor

- Moved PowerStripListItem to Qt folder (#35) by @morwy
- Moved EmptyPowerStripListItem to Qt folder (#36) by @morwy
- Moved libcurl functionality to the kommpot library (#46) by @morwy
- *(sokketter-cli)* Socket-action logic duplicated verbatim in two branches by @morwy
- *(sokketter-cli)* Small nits (#51) by @morwy
- *(sokketter-cli)* Dead --help workaround with a misleading comment by @morwy
- *(sokketter-cli)* Duplicated "all sockets" vs "explicit sockets" traversal by @morwy
- *(sokketter-cli)* Apply_action re-dispatches the subcommand per socket by @morwy
- *(sokketter-cli)* Missing direct includes; relies on transitive ones by @morwy
- *(sokketter-cli)* Redundant initializations and minor naming friction by @morwy
- *(sokketter-cli)* Version.rc is generated into the source tree by @morwy
- *(sokketter-cli)* Include_directories instead of target_include_directories by @morwy
- *(sokketter-cli)* 0x3fL C-style suffix inside a CMake string by @morwy
- *(sokketter-cli)* List section re-implements the default filter instead of calling default_display_filter() by @morwy
- *(sokketter-cli)* Cli_parser.cpp uses std::istringstream without including <sstream> by @morwy
- *(sokketter-cli)* Bit-mask membership logic duplicated in two places by @morwy
- *(sokketter-cli)* Sockets_argument local is used once and never again by @morwy
- [**breaking**] Changed sokketter-ui application name to sokketter (#57) by @morwy
- [**breaking**] CLI is packaged together with UI in addition to the independent package (#58) by @morwy

### 📚 Documentation

- Corrected author name (#41) by @morwy
- *(sokketter-cli)* SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE compiles in all trace logging by @morwy
- *(sokketter-cli)* Modified help phrasing "Empty option means that subcommand will apply to all available sockets" by @morwy
- *(sokketter-cli)* "serial number" is really the library's configuration().id by @morwy
- *(sokketter-cli)* --include-device-types does not exclude TEST_DEVICE entries, contradicting the help's "replacing the default USB-only selection" by @morwy
- Added installation package test cases to the testing plan (#61) by @morwy
- Corrected LAN login commands and UI bus filter expectation in the testing plan (#67) by @morwy

### 🧪 Testing

- Added test-release-package agent skill for running the testing plan on packages (#64) by @morwy

### ⚙️ Miscellaneous Tasks

- Drop unused lcov install on macOS (#77) by @morwy

## [1.3.2] - 2025-10-30

### 🚀 Features

- Added device name on the socket list page (#23) by @morwy
- Added the ability to delete saved devices (#27) by @morwy

### 🐛 Bug Fixes

- Resolved UI lag during page transitions by eliminating the smooth transition effect and removing the SlidingStackedWidget class (#22) by @morwy
- Scrolling device configuration by pixel (#24) by @morwy
- Getting back to socket list on configuration save (#25) by @morwy
- Make configuration page fully scrollable (#26) by @morwy
- Increased minimum CMake version to 3.5 for libftdi in kommpot submodule by @morwy

## [1.3.1] - 2025-07-13

### 🚀 Features

- Sorting power strips by name (#14) by @morwy
- Added possibility to open disconnected power strip for editing (#15) by @morwy
- Using radio buttons for selecting socket toggling action (#18) by @morwy
- Added possibility to manually select theme of the application (#19) by @morwy
- Added a configurable restart button for the socket (#20) by @morwy

### 🐛 Bug Fixes

- Corrected mentions of used libraries and their licenses by @morwy
- Made socket list item to have more detailed information (#16) by @morwy
- Fixed crash during initialization of libsokketter in sokketter-cli application by @morwy

### 🚜 Refactor

- Sped up device enumeration and opening procedures (#21) by @morwy

### 📚 Documentation

- Added mention of used nlohmann/json library by @morwy

### ⚙️ Miscellaneous Tasks

- Simplified and unified build scripts (#17) by @morwy
- Improved logging in several classes by @morwy

## [1.3.0] - 2025-06-22

### 🚀 Features

- Added more detailed and descriptive logging (#9) by @morwy
- Added saving and restoring of windows geometry between launches (#10) by @morwy
- Added possibility to select how to activate a socket - via single or double click (#11) by @morwy
- Added possibility to rename power strips and sockets (#13) by @morwy

### 🐛 Bug Fixes

- Corrected displayed file name on shortcut on Windows (#6) by @morwy
- Fixed issue with incorrect version used during release (#7) by @morwy
- Fixed incorrect theme used on license information dialog on Windows (#8) by @morwy
- Fixed a sokketter data storage path mistake on Ubuntu (#12) by @morwy

## [1.2.0] - 2025-05-18

### 🚀 Features

- Added an application that provides UI access to libsokketter. (#5) by @morwy

### 📚 Documentation

- Added initial README file. by @morwy

## [1.1.1] - 2025-04-12

### 🚀 Features

- Added script for faster installation of udev rules. by @morwy

### 🐛 Bug Fixes

- Corrected paragraph alignment in help output. by @morwy
- Corrected issue when indices provided via --socket were handled improperly. by @morwy

## [1.1.0] - 2025-03-15

### 🚀 Features

- Added an application that provides CLI access to libsokketter. (#2) by @morwy
- Added tests for sokketter-cli application. (#3) by @morwy

### 🐛 Bug Fixes

- Returning EXIT_SUCCESS in case when no devices were found. by @morwy

### ⚙️ Miscellaneous Tasks

- Renamed IncrementProjectVersion to ProjectVersion. by @morwy
- Added an action for building artifacts only. by @morwy
- Renamed the action. by @morwy
- Corrected build artifacts action. by @morwy
- Excluded libsokketter-test-app from compilation. by @morwy
- Proper independent packaging for libsokketter and sokketter-cli. (#4) by @morwy
- Small fixed for release action. by @morwy

## [1.0.0] - 2025-01-19

### 🚀 Features

- Added libsokketter library that supports most of energenie / gembird devices. (#1) by @morwy

### ⚙️ Miscellaneous Tasks

- Bumped version to 1.0.0. by @morwy
- Added git-cliff settings. by @morwy
- Fixed checkout of submodules in release workflow. by @morwy
- Committing version file only when version was actually incremented. by @morwy
- Fixed artifact name format. by @morwy

<!-- generated by git-cliff -->
