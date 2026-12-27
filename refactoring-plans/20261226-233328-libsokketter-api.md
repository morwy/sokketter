# Refactoring plan: libsokketter, public API and all internal classes

| Field | Value |
| --- | --- |
| Date (local) | 2026-12-26 23:33:28 |
| Branch / head | `main` @ `e8358d1` |
| Target | every class in `libsokketter/include` and `libsokketter/sources`, and their callers in the CLI and GUI |
| Goal | An API that offers only what callers may do and reports why something failed, on top of library classes that each have one job and can be tested without devices |
| Approach | architect panel (3 proposals, 1 challenge round); revision 2 extends its result, no second panel was run |
| Resolves | the `@todo` on `power_strip::save()` ("review finding N8") |
| Revision | 2 (scope extended by the user from the public API to every class of the library) |
| Status | in progress |

Short names: *header* = `libsokketter/include/libsokketter.h`, *core* = `libsokketter/sources/sokketter_core.cpp`,
*storage* = `database_storage.cpp`, *CLI* = `sokketter-cli/sources/cli_parser.cpp`, *GUI* =
`sokketter-ui/sources/mainwindow.cpp`.

## Summary
Today `power_strip` is at once the live device, its stored record and the application's edit form, and
most failures are reduced to `false`. Behind it, `sokketter_core` (1,690 lines with its header) does four
unrelated jobs, and every device class includes it only to be able to log. The new API gives applications a
read-only snapshot (`info()`) and a few operations (`apply`, `log_in`, `power`, ...) that return a reason.
Inside, one table of models replaces five nearly identical USB classes, and the core is split into logging,
update check, device registry and device enumerator; what remains of it creates those parts and starts and
stops them in the right order.

The work takes 13 steps. The public C++ API breaks, as you allowed. The format of `devices.json`, CLI output
and exit codes, GUI texts and MCP output stay the same. Steps 1-8 rework the inside of the library, barely
touch the applications, and are a sensible stopping point. Steps 9-13 replace the public API.

**New in revision 2:** steps 4, 5 and 8, the registry in step 7, the class inventory, and defects D5 and D6.
The public API is the same as in revision 1.

## Class inventory
Every type in the library, and what happens to it.

| Type today | Lines (.h + .cpp) | Verdict | Step |
| --- | --- | --- | --- |
| `sokketter_core` | 319 + 1,371 | split: `logging_session`, `update_checker`, `device_registry`, `device_enumerator`; a small core remains | 1, 4, 5, 7, 8 |
| `sokketter_core::enumeration_request` | in the core | moves into `device_enumerator` | 8 |
| `update_check_storage`, `cached_status` | 37 + 193 | becomes two stateless functions; its safe file writing is shared with `devices.json` | 5 |
| `database_storage` | 31 + 221 | becomes two stateless functions on plain records; its device list moves to `device_registry` | 7 |
| `power_strip_base` | 58 + 112 | kept, owns all state of a strip | 3, 7, 9-13 |
| `energenie_eg_base` | 31 + 177 | merged into `energenie_usb_strip` | 6 |
| `gembird_sis_pm`, `gembird_msis_pm`, `gembird_msis_pm_2`, `energenie_eg_pms`, `energenie_eg_pms2` | 5 x (19 + 74) | deleted, become rows of the model table | 6 |
| `energenie_eg_pmxx_lan` | 90 + 374 | renamed to `energenie_lan_strip`, its login session is written once instead of three times | 6, 9 |
| `test_device` | 53 + 159 | moves onto `power_strip_base` | 7 |
| `power_strip_factory`, `targeted_probe` | 42 + 261 | replaced by `power_strip_models` | 6 |
| `power_strip`, `socket`, `socket_configuration`, `power_strip_configuration`, `power_strip_authentication`, `power_strip_type`, `device_filter` | header | see the public types below | 10-13 |
| `logging_level`, `callback_response_structure`, `settings_structure`, `version_information`, `update_check_status`, `power_strip_authentication_type`, `enumeration_status` | header | reviewed, unchanged: plain data that callers use as it is | - |
| free functions in `libsokketter.cpp` | 508 | the fake-device code moves to `test_devices.{h,cpp}`, the rest stays as the entry point | 7, 13 |

## Diagnosis (current code)
| Dimension | Verdict | Concrete cost |
| --- | --- | --- |
| Complexity | concern | Five USB classes differ only in name, type, product id and socket count (1 or 4). A new USB strip needs 2 new files and edits in 4 (header, factory, storage, `libsokketter.cpp`). Type-mask casts are written out on more than 20 lines. The LAN strip spells out open, log in, act, log out, close three times (77-111, 125-191, 238-271); returning reasons would triple too. |
| Responsibilities | concern | `power_strip_configuration` mixes library-owned fields with user-owned ones, and `configure()` replaces them all. A read-modify-write can restore an old address over one the enumeration just stored. The CLI re-reads before writing because of it (CLI 968, 1054); the GUI login does not (GUI 999-1023). `sokketter_core` handles logging, the update check, the device list and the search; they share nothing but the class, yet 5 of its 20 data members serve the update check and 2 the logger. |
| Coupling & dependencies | concern | Copying, protected data, mutable `sockets()`, `socket(const socket_configuration &)` and `detach()` are public only for the library's own needs. Device classes bind `this` into their sockets, so a copied strip would operate the original. 12 files besides the core and `libsokketter.cpp` include `sokketter_core.h`, mostly for the logging macro, while the core includes the devices: a cycle that compiles every device class against threads, storage and the update check. |
| Robustness | concern | `save()` cannot report a failed write, so the CLI prints success it cannot know (CLI 978-988). `try_authenticate()` merges a wrong password with a connection failure. The GUI therefore has to guess a cause (GUI 735-752). Socket names have no common lock: written at GUI 952, read while saving (storage 57-60). "The caller must hold the database mutex" is a comment on two functions and a rule at 14 places in the core, not something the code enforces. The logger is null after logging is switched off, and every log call dereferences it (D6). A failed start followed by a normal exit empties `devices.json` (D5). |
| Performance by design | ok | |
| Changeability & testability | concern | There is no library test target, and fake devices return before the core is reached (`libsokketter.cpp`, `devices()` and `device()`). #53, #54, #56 and #70 changed enumeration without a library test. The version comparison behind the update notice is private and needs GitHub to run, so it has no test either. |

## Current structure
```mermaid
flowchart TD
    APP[CLI / GUI] --> PS["power_strip: device + record + form"]
    APP --> SOCK[socket with bound callbacks]
    PS --> CORE["sokketter_core (singleton): logging, update check, device list, search"]
    CORE --> FAC[power_strip_factory]
    CORE --> DB[database_storage]
    CORE --> UPD[update_check_storage]
    CORE --> KOM["kommpot::devices()"]
    FAC --> USB[5 USB classes]
    FAC --> LAN[energenie_eg_pmxx_lan]
    USB --> EGB[energenie_eg_base]
    LAN --> EGB
    DB --> FAC
    DB -.->|logging macro| CORE
    UPD -.->|logging macro| CORE
    USB -.->|logging macro| CORE
    LAN -.->|logging macro| CORE
```

## Alternatives considered
F1: support another USB strip, then a LAN one (#28). F2: tell the user why something failed (N8, #66,
#72). F3: change an enumeration or persistence rule and prove it with a test (#53, #54, #56, #70).
F4: change the update check or logging (#33, #40, #46) without touching device code.

| Design | F1 touches | F2 touches | F3 touches | F4 touches | Cost / benefit | Verdict |
| --- | --- | --- | --- | --- | --- | --- |
| A. Change almost nothing: `save()` returns `bool`, delete unused functions | 2 new files + 4 | library and every caller, again | core, no test | core | Hours of work; every other cost stays | rejected |
| B. Minimal: keeps `socket`, the configuration as a snapshot, and the type enum | table row + enum | solved for login and save only | core + test | core | Fewest caller changes. Keeps the unlocked socket names, and F2 would break the `socket` API a second time; its author conceded both | rejected |
| C. Extensible: snapshot + operations, one result type, model table | one table row | place that detects it + caller text | registry or enumerator + test | `update_checker` or `logging_session` + test | Rewrites most library calls in both applications | **chosen**, extended in revision 2 by the last two units |
| D. Robust: C + record/link/protocol composition instead of inheritance, registry and worker classes | one table row | as C | registry, worker or store + test | core | Most units. Its own author found no diagnosed cost behind replacing the inheritance | rejected |

### Panel disagreement
- **How far to change the public API.** B is the better choice if you never want to show *why* a switch
  failed. Then most of steps 9-13 is not worth it.
- **Whether to split the core.** C and D wanted a separate device list and enumerator; B did not, and revision 1
  followed B. **Revision 2 reverses that.** With every class in scope, the mutex rule kept only by comments and
  the include cycle are costs of their own. B's objection was that a split spreads the delicate shutdown order
  over several objects. It is met by keeping that order in one function of the core, see below. If you do not
  want the split, drop step 8 and leave the list in the core in step 7; every other step still works.
- **How far to split it.** D also separated the search thread from the search rules. I kept them together: the
  waiting, the completion number and the rules of one run only make sense together.
- All three agreed on the model table, the search interface, and copying the connection pointer per operation.

## Target design

### Core classes

#### Public types — `libsokketter.h`
**Responsibility:** describe a power strip and the outcome of operating it.
```cpp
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

struct [[nodiscard]] socket_reading
{
    operation_result result = operation_result::NOT_CONNECTED;
    std::optional<bool> is_on; // set only if result is OK
};

enum class device_bus : uint8_t { TEST, USB, ETHERNET };

struct EXPORTED device_filter
{
    bool usb = true;
    bool ethernet = true;
    [[nodiscard]] auto includes(device_bus bus) const -> bool; // TEST is always included
};

// user-owned; socket_configuration stays as it is today
struct EXPORTED power_strip_settings
{
    std::string name = "Unnamed power strip"; // printed and stored for a newly found strip
    std::string description;
    std::vector<socket_configuration> sockets;
};

/** @brief snapshot of a strip; the library never accepts one back. */
struct EXPORTED power_strip_info
{
    std::string id;
    std::string address;
    std::string model; // display name, e.g. "Gembird SIS-PM"
    device_bus bus = device_bus::TEST;
    power_strip_authentication_type authentication = power_strip_authentication_type::UNKNOWN;
    bool has_valid_credentials = false; // today's authentication.is_valid()
    bool is_connected = false;
    power_strip_settings settings;
};
```

#### `power_strip` — public, abstract
**Responsibility:** lets an application use one power strip.
**Owns:** nothing; no data members, not copyable, protected constructor.
**Lifetime & threading:** shared pointers, as today. All members may be called from any thread. Operations
block on device I/O; `info()` never does.
**Replaces:** `power_strip`, `socket`, `power_strip_configuration`, `power_strip_authentication`.
```cpp
class EXPORTED power_strip
{
public:
    virtual ~power_strip() = default;
    power_strip(const power_strip &) = delete;
    auto operator=(const power_strip &) -> power_strip & = delete;

    [[nodiscard]] virtual auto info() const -> power_strip_info = 0;
    [[nodiscard]] auto is_connected() const -> bool; // info().is_connected
    [[nodiscard]] auto to_string() const -> std::string;

    /**
     * @brief replaces name, description and socket settings, then saves once.
     * @return INVALID_SOCKET, changing nothing, if the number of sockets differs from the device's.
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
    virtual auto toggle(size_t socket) -> operation_result = 0;
    virtual auto power_state(size_t socket) -> socket_reading = 0;

protected:
    power_strip() = default;
};

// free functions that change
auto EXPORTED devices(const device_filter &filter = {}) -> std::vector<std::shared_ptr<power_strip>>;
auto EXPORTED start_device_search(
    const device_filter &filter, device_callback device_cb, status_callback status_cb) -> void;
auto EXPORTED forget_device(const std::shared_ptr<power_strip> &device) -> operation_result;
```

#### `power_strip_base` — internal (`devices/power_strip_base.{h,cpp}`)
**Responsibility:** keeps the state of one strip consistent.
**Owns:** id, address, password, settings, connection; the state mutex; a required `persist` function.
**Depends on:** the plain structs `power_strip_model` and `stored_power_strip`, kommpot's `device_communication`.
**Threading:** the state mutex guards all of its state, now including the socket settings. It is never held
during device I/O or while calling `persist`. Lock order: communication mutex or database mutex first, state
mutex last. The communication mutex and the database mutex are never held together.
**Replaces:** itself, the configuration half of `test_device`.
```cpp
class power_strip_base : public sokketter::power_strip
{
public:
    power_strip_base(const power_strip_model &model, persist_function persist);

    virtual auto initialize(std::shared_ptr<kommpot::device_communication> communication) -> bool;
    auto detach() -> void;
    auto restore(const stored_power_strip &record) -> void; // from devices.json
    [[nodiscard]] auto record() const -> stored_power_strip; // to devices.json, includes the password

protected:
    /** @brief the connection to use for one whole operation; nullptr if detached. */
    [[nodiscard]] auto communication() const -> std::shared_ptr<kommpot::device_communication>;

    virtual auto write_power(size_t socket, bool on) -> sokketter::operation_result = 0;
    virtual auto read_power(size_t socket) -> sokketter::socket_reading = 0;
    virtual auto check_password(const std::string &password) -> sokketter::operation_result = 0;
};
```
`restore()` copies the common part if a record has more or fewer sockets than the model, as `copyFrom` does
today. `log_in` calls `check_password`, which takes and releases the communication mutex, before it stores the
password and calls `persist`.

Concrete devices: `energenie_usb_strip` (one class for all USB models, keeps the USB mutex shared by all
strips), `energenie_lan_strip` (today's `energenie_eg_pmxx_lan`, now directly on the base) and `test_device`. A fake strip has no connection, so it overrides `info()` to report
itself as connected, and its `verify_login()` still fails when no test password is set (`test_device.cpp` 105-108).
Its model is a constant next to the class, not a row in the table, so `TEST-DEVICE` still cannot be loaded from
`devices.json`.

#### `power_strip_model.h` — internal, plain data
**Responsibility:** defines the data that devices, table and storage share. It includes no device class, which
keeps the dependencies free of cycles.
```cpp
/** @brief saves the database; a required argument, so that it cannot be forgotten. */
using persist_function = std::function<bool()>;

struct power_strip_model
{
    std::string storage_key;  // "GEMBIRD-MSIS-PM2": copied verbatim from storage 25-35
    std::string display_name; // "Gembird MSIS-PM (2)": verbatim from power_strip_type_to_string
    sokketter::device_bus bus;
    sokketter::power_strip_authentication_type authentication;
    size_t socket_count;
};

struct stored_power_strip
{
    std::string storage_key;
    std::string id;
    std::string address;
    sokketter::power_strip_authentication_type authentication;
    std::string password;
    sokketter::power_strip_settings settings;
};
```

#### `power_strip_models` — internal (`devices/power_strip_models.{h,cpp}`)
**Responsibility:** lists the supported models.
**Owns:** an immutable table.  **Depends on:** `power_strip_model.h`, kommpot identification types, the concrete
devices (only in the `.cpp`).
**Replaces:** `power_strip_factory`, `power_strip_type`, its JSON enum and its string conversion.
```cpp
struct supported_model
{
    power_strip_model model;
    kommpot::device_identification identification; // what to search for and to match
    std::shared_ptr<power_strip_base> (*create)(const power_strip_model &, persist_function); // the second one from step 7
};
```
Free functions on it: search identifications for a filter, last-address probes for stored strips, match a
connection to a model, find by storage key. LAN strips are still matched by port alone, as today.

#### `device_search` — internal interface (`device_search.h`, `kommpot_device_search.{h,cpp}`)
**Responsibility:** finds connections to devices.
**Depends on:** kommpot. Two implementations: kommpot, and a fake in the tests.
**Lifetime & threading:** passed to the core's constructor by reference and outlives it. The threading of
kommpot is passed through unchanged, including callbacks that arrive after an abandoned wait.
```cpp
class device_search
{
public:
    using communications = std::vector<std::shared_ptr<kommpot::device_communication>>;
    virtual ~device_search() = default;
    virtual auto start() -> bool = 0; // kommpot::initialize
    virtual auto stop() -> void = 0;  // kommpot::deinitialize
    virtual auto find(const std::vector<kommpot::device_identification> &ids) -> communications = 0;
    virtual auto find_async(const std::vector<kommpot::device_identification> &ids,
        kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void = 0;
};
```

#### `device_registry` — internal (`device_registry.{h,cpp}`)
**Responsibility:** keeps the list of known strips consistent with `devices.json`.
**Owns:** the strips and the database mutex, which no other class can see any more.
**Depends on:** `database_storage`, `power_strip_models`, `power_strip_base`.
**Lifetime & threading:** member of the core; every function may be called from any thread. No device I/O, and
no callback is called, while the mutex is held. It is held while the file is written, as today.
**Replaces:** the list in `database_storage`; `save_database`, `remove_device`, `device(serial)`,
`add_new_device` and `detach_unhandled_devices` of the core, and its 14 hand-written lock blocks.
```cpp
class device_registry
{
public:
    using strips = std::vector<std::shared_ptr<power_strip_base>>;
    struct detach_result
    {
        bool has_detached = false;
        strips devices; // the whole list, copied under the same lock
    };

    auto open() -> bool;  // load; stays closed if the file exists but cannot be opened
    auto close() -> bool; // save, then forget all strips
    auto save() -> bool;  // false, writing nothing, while closed
    [[nodiscard]] auto persist() -> persist_function; // calls save(); given to every strip

    [[nodiscard]] auto snapshot() const -> strips;
    [[nodiscard]] auto find(const std::string &id) const -> std::shared_ptr<power_strip_base>;
    auto forget(const std::shared_ptr<sokketter::power_strip> &device) -> bool;

    /** @brief adds new strips, sorts, saves if needed, detaches the ones that did not answer. */
    auto integrate(strips found, const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids, bool has_new_addresses) -> strips;
    auto detach_missing(const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids) -> detach_result;
};
```
Closed means "no file is written", nothing else: strips can still be added, found and switched, because the GUI goes
on after a failed start. `initialize()` still returns `true` if only the file could not be opened, as today. A strip's
`persist` must not be called after its registry is gone; that cannot happen with `instance()`, and tests destroy
their strips first. Until step 11 the `searched` parameter is today's type mask.

#### `device_enumerator` — internal (`device_enumerator.{h,cpp}`)
**Responsibility:** runs device searches one at a time.
**Owns:** the search thread, the pending request, the completion number and its condition variable.
**Depends on:** `device_search`, `device_registry`, `power_strip_models`.
**Lifetime & threading:** member of the core, declared after the registry. Callbacks arrive on the search
thread or on kommpot's thread, as today, never under a lock. It must outlive `device_search::stop()`, because an
abandoned search may still report.
**Replaces:** both `devices(...)` overloads, `run_enumeration`, `probe_last_known_addresses`,
`create_and_reattach`, `new_devices_received` and `new_status_received` of the core.
```cpp
class device_enumerator
{
public:
    device_enumerator(device_search &search, device_registry &registry,
        std::chrono::milliseconds completion_timeout = std::chrono::minutes(5)); // today's value

    auto run(const sokketter::device_filter &filter) -> device_registry::strips; // blocks
    auto start(const sokketter::device_filter &filter, sokketter::device_callback device_cb,
        sokketter::status_callback status_cb) -> void; // the latest waiting request wins
    auto stop() -> void; // drops a waiting request, ends the wait, joins; start() works again after it
};
```

#### `update_checker` — internal (`update_checker.{h,cpp}`)
**Responsibility:** finds out whether a newer release exists.
**Owns:** the update thread, the running flag, the cache mutex.  **Depends on:** `update_check_storage`.
**Replaces:** `check_for_update_async`, `last_update_check_status`, `is_new_release_available`, the three version
functions of the core and `current_timestamp`.
```cpp
class update_checker
{
public:
    /** @brief returns GitHub's answer for the latest release, or an empty text on failure. */
    using fetch_function = std::function<std::string()>;
    explicit update_checker(fetch_function fetch); // the core passes the real request, tests a fixed text

    auto check_async() -> void;
    [[nodiscard]] auto last_status() const -> sokketter::update_check_status;
    auto stop() -> void; // joins
};
/** @brief the real request to GitHub, moved from the core. */
auto fetch_latest_release() -> std::string;
```
`LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK` stays the first thing `check_async()` looks at.

#### `logging_session` and `logging.h` — internal (`logging.{h,cpp}`)
**Responsibility:** routes the library's and kommpot's log messages to the application.
**Owns:** the settings and the spdlog logger.  **Depends on:** spdlog, kommpot's settings; nothing of ours
except the public settings type.
**Replaces:** `initialize_logger`, `deinitialize_logger`, `logging_callback`, `settings` and `m_logger` of the core,
and the macro in `sokketter_core.h`.
```cpp
/** @brief never null: a silent logger stands in while none is registered. */
[[nodiscard]] auto library_logger() -> std::shared_ptr<spdlog::logger>;
#define SOKKETTER_LOGGER library_logger()

class logging_session
{
public:
    auto configure(const sokketter::settings_structure &settings) -> void; // takes effect at once
    auto start() -> void; // with the settings configured last
    auto stop() -> void;
};
```
The log sink keeps its own copy of the callback instead of asking the core for the settings on every message.
`library_logger()` reads one holder (a mutex, the current logger, the silent logger) that is created on first use
and never destroyed; it does not ask spdlog's registry, which may already be gone when strips are destroyed at
program exit. `logging_session` only sets the current logger in that holder.

kommpot has the same flaw and cannot be edited: level `OFF` drops its logger, and ordinary code of its search then
dereferences null. So for `OFF`, and in `stop()`, `logging_session` gives kommpot its highest real level (`CRIT`) and a
callback that discards every message. Its logger then stays registered.

#### Storage functions — internal
**Responsibility:** `database_storage` converts `stored_power_strip` records to and from `devices.json`;
`update_check_storage` does the same for the update cache; `replace_file` writes a file completely or not at all.
All three keep no state.
```cpp
namespace database_storage {
    /** @brief empty if there is no file or it is corrupt, as today; nullopt if it cannot be opened. */
    auto load() -> std::optional<std::vector<stored_power_strip>>;
    auto save(const std::vector<stored_power_strip> &records) -> bool;
}
namespace update_check_storage {
    auto load() -> cached_status;
    auto save(const cached_status &status) -> bool;
}
/** @brief writes a temporary file next to the target, then renames it; moved from update_check_storage. */
auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool;
```
The code moved from `update_check_storage` is good enough for a cache, not for `devices.json`, which holds
passwords. Before the device list uses it, `replace_file` must:
- flush and close the temporary file, check both, and only then rename. Today it checks before the flush (114-123),
  so a full disk would replace a good file with a cut-off one and report success;
- create the temporary file with the permissions of the target *before* writing to it, and delete it on any failure;
- follow a symbolic link instead of replacing it;
- write in place, as today, if the target belongs to another user, so that a run with `sudo` does not take the file
  away from its owner;
- on Windows, retry for a short time if another process has the file open.

`database_storage::save()` catches a failed conversion (invalid UTF-8), logs it and returns `false`. Today that
exception leaves `deinitialize()`, which the CLI calls outside its `try` (`main.cpp` 41).

#### `sokketter_core` — internal, reduced
**Responsibility:** owns the library's parts from start to stop.
**Lifetime:** `instance()` as today, plus a constructor for tests that takes the search and the fetch function.
```cpp
class sokketter_core
{
public:
    static auto instance() -> sokketter_core &;
    sokketter_core(device_search &search, update_checker::fetch_function fetch);

    auto initialize() -> bool;
    auto deinitialize() -> bool;

    auto logging() -> logging_session &;
    auto registry() -> device_registry &;
    auto enumerator() -> device_enumerator &;
    auto updates() -> update_checker &;
};
```
`deinitialize()` is the only place that knows the order, unchanged from today (core 86-138): stop the update
check, stop the enumerator, `device_search::stop()` (waits for late callbacks), close the registry, stop logging.


### Target structure
```mermaid
flowchart TD
    APP[CLI / GUI] --> API["power_strip, power_strip_info, operation_result"]
    BASE[power_strip_base] --> API
    USB[energenie_usb_strip] --> BASE
    LAN[energenie_lan_strip] --> BASE
    TEST[test_device] --> BASE
    BASE --> DATA[power_strip_model.h]
    MODELS[power_strip_models] --> USB
    MODELS --> LAN
    MODELS --> DATA
    CORE[sokketter_core] --> ENUM[device_enumerator]
    CORE --> REG[device_registry]
    CORE --> UPD[update_checker]
    CORE --> LOG[logging_session]
    ENUM --> REG
    ENUM --> MODELS
    ENUM --> SEARCH[device_search]
    REG --> MODELS
    REG --> DB[database_storage]
    DB --> DATA
    DB --> RF[replace_file]
    UPD --> US[update_check_storage]
    US --> RF
    KS[kommpot_device_search] --> SEARCH
```
All units also use `logging.h`, which depends on none of them. Left out to keep the diagram readable.

### Design decisions
- **One result type, not exceptions or `std::optional<error>`.** It matches the library's style of returned
  status. Being a scoped enum, it cannot be used in an `if` by mistake, so callers must compare.
- **`NOT_SAVED` means "took effect, not written".** Verified problem raised in the challenge round: one
  enum covers two outcomes. The definition above makes it unambiguous, and until you decide otherwise the
  applications treat it like `OK`, as they do today.
- **`has_valid_credentials` in the snapshot.** Both applications ask this question (GUI 1392, CLI 1039),
  and the password itself no longer leaves the library.
- **`persist` is a required constructor argument.** The registry provides it, and
  `device_enumerator` passes it on to the strips it creates. Fake devices never
  enter the database, so their provider passes a function that returns `true`. Difference: saving a fake
  strip rewrites the real, unchanged `devices.json` today, and no longer does.
- **Tests before moves.** The search interface goes into the unsplit core first, so today's enumeration
  behavior is pinned before anything else changes. Borrowed from B; C's author agreed.
- **The type enum goes.** Outside the library it is used only to display a name, to select USB or LAN, and
  to special-case fake devices. Tradeoff: an application that needs model-specific behavior later needs a
  new field in `power_strip_info`.
- **The core hands out its parts instead of forwarding to them.** `libsokketter.cpp` calls
  `core.registry().find(id)`. Forwarders would bring back a wide class that only passes calls on.
- **A function, not an interface, for the update request.** It is one call with one result.
- **The LAN strip stays one class.** Its page parsing is one small function without other users, and a fake
  connection tests it. Only the repeated login session becomes one private function, `with_session`.
- **Both 4096-byte response loops stay** (LAN strip, update request). Two short copies with different error
  handling are cheaper than a shared helper.
- **`start_device_search` gets its own name**, because it delivers all stored strips while `devices()`
  returns only the matching ones.

### Stability and compatibility
- **Unchanged:** `devices.json` (keys, enum strings, old files without `address` or `authentication-type`),
  the update-check cache, `LIBSOKKETTER_TEST_*` variables, CLI output and exit codes, GUI texts, MCP fields.
- **Broken on purpose:** the public C++ API. No forwarders for outside users. Suggest a major version (2.0.0);
  the version itself is not changed by this plan.

**Behavior that changes, for you to approve with the plan:**

| Id | Today | After | Step |
| --- | --- | --- | --- |
| D1 | `detach()` clears the connection while a switch may be using it (likely crash) | the operation finishes on its own reference | 3 |
| D6 | After `set_settings` with level `OFF`, or after `deinitialize()`, the library's logger and kommpot's are null and the next log call crashes. Neither application does this while running | a silent logger takes our messages, a discarding callback kommpot's | 4 |
| D3 | An unknown `type`, or a `null` that such an entry was saved back as, becomes a null device that is dereferenced later | it is skipped with an error in the log | 7 |
| D4 | `save()` empties the file before converting the data, which can throw on text that is not valid UTF-8 | it converts first, writes a temporary file and renames it, so a crash cannot leave half a file | 7 |
| D5 | If `initialize()` fails, the list was never loaded, but `deinitialize()` saves it: `devices.json` is emptied. The GUI ignores the failure (GUI 120, 324). The same happens if the file exists but cannot be opened (storage 174-180) | the file is written only after it was read, or was found missing. In such a session the list and switching work as today, but edits and logins are not kept; the log says so | 4, 7 |
| — | Saving a strip after `deinitialize()` crashes in the null logger, before it reaches the file | nothing is written, the result is `NOT_SAVED` | 4, 7 |
| D2 | A rejected GUI login leaves the wrong password in memory; it is saved on exit | the previous password stays | 12 |
| — | The GUI saves after a login on the GUI thread | `log_in` saves on the worker thread that called it | 12 |
| — | `devices(filter)` returns all stored strips; the CLI filters again | it returns the matching ones | 11 |
| — | Debug logs name the removed device classes | they name the model | 6 |

## Mapping (old → new)
| Old symbol / function | New home | Notes |
| --- | --- | --- |
| `initialize`, `deinitialize`, `storage_path`, `logging_level`, `callback_response_structure`, `settings_structure`, `set_settings`, `version_information`, `version`, `release_link`, `update_check_status`, `check_for_update_async`, `last_update_check_status`, `enumeration_status`, `enumeration_status_to_string`, `device_callback`, `status_callback` | unchanged | the header also gets its missing `#include <memory>` |
| `settings()` | deleted | only the log sink used it; no application does |
| `logs_path()` | internal | used by the core, by no application |
| `is_new_release_available()` | `update_checker`, private | used by the core, by no application |
| `device(const size_t &)`, `socket::is_powered_on()` | deleted | no caller; the CLI documents that the first must not be used |
| `device(const std::string &)` | unchanged | |
| `socket_configuration` | unchanged | |
| `socket::configuration`, `socket::configure` | `info().settings.sockets`, `apply` | under the state mutex |
| `socket::power`, `toggle`, `power_state` | `power_strip::power`, `toggle`, `power_state` | an unreadable state still prevents toggling |
| `socket::to_string` | deleted | the applications do not call it, but `test_subcommands.cpp` (139, 178) and `test_device_types.cpp` (97) take expected texts from it. They get a helper that builds "NAME, status: on/off/unknown" from `info()` and `power_state()` |
| both `socket` constructors | deleted | used only inside the library |
| `power_strip_type`, `power_strip_type_to_string` | `power_strip_model`, `power_strip_info::model`, `device_bus` | |
| `power_strip_authentication_type`, `..._to_string` | unchanged | |
| `power_strip_authentication`, `power_strip_configuration` | `power_strip_info`, `power_strip_settings` | |
| `power_strip::configuration` / `configure` + `save` | `info` / `apply`, `log_in`, `log_out` | |
| `power_strip::try_authenticate` | `verify_login`, `log_in` | |
| `power_strip::is_connected`, `to_string` | unchanged | same text |
| `power_strip::detach` | `power_strip_base::detach` | only the core calls it |
| `power_strip::sockets`, `socket(index)` | `info().settings.sockets`, index parameters | |
| `device_filter::included_types` | `device_filter::usb`, `ethernet` | |
| `devices(filter)` / `devices(filter, cb, cb)` | `devices` / `start_device_search` | |
| `forget_device` | same, takes a const reference, returns a result | |
| `power_strip_base::copyFrom` | `restore` | keeps the default for an unknown authentication type |
| `energenie_eg_base` + 5 USB classes | `energenie_usb_strip` | 12 files become 2 |
| `energenie_eg_pmxx_lan` | `energenie_lan_strip` | `login()` separates "request failed" from "login form returned" (314-332) |
| `power_strip_factory::*` | `power_strip_models` | an unknown key still yields no device |
| `database_storage::save`, `load`, `path`, `to_json`/`from_json` | `database_storage` functions, on records | |
| `database_storage::get`, `remove`, `release_resources` | `device_registry::snapshot`, `forget`, `close` | the list is cleared instead of keeping null entries (207-216) |
| `sokketter_core::instance`, `initialize`, `deinitialize` | kept | |
| `sokketter_core::settings`, `set_settings`, `initialize_logger`, `deinitialize_logger`, `logging_callback`, `LOGGER_NAME`, `SOKKETTER_LOGGER` | `logging.{h,cpp}` | the seven null checks in destructors go |
| `sokketter_core::save_database`, `remove_device`, `device(serial)` | `device_registry::save`, `forget`, `find` | |
| `sokketter_core::device(index)` | deleted | see above |
| `sokketter_core::add_new_device`, `detach_unhandled_devices` | `device_registry`, private, behind `integrate` and `detach_missing` | |
| `sokketter_core::devices` (both), `run_enumeration`, `probe_last_known_addresses`, `create_and_reattach`, `new_status_received`, `enumeration_request`, all search members | `device_enumerator` | moved unchanged; kommpot is reached through `device_search` |
| `sokketter_core::new_devices_received` | `device_enumerator` (creating strips), `device_registry::integrate` (the locked part) | |
| `sokketter_core::check_for_update_async`, `last_update_check_status`, `normalize_version_string`, `parse_version_parts`, `is_newer_version`, `current_timestamp`, `m_update_check_*` | `update_checker` | |
| `sokketter_core::is_new_release_available` | request: free function `fetch_latest_release()` in `update_checker.cpp`; parsing: `update_checker` | `instance()` passes the function to the constructor |
| `sokketter_core::release_link` | constant returned by `sokketter::release_link()` | |
| `update_check_storage::get`, `set`, `m_result` | deleted | every reader calls `load()` first, so the kept copy has no use |
| `update_check_storage::save`, `load`, `path`, `parse_update_check_status`, `epoch_seconds_to_timestamp_string` | `update_check_storage` functions, `replace_file` | |
| `get_requested_test_device_number` and four test-device branches in `libsokketter.cpp` | `test_devices.{h,cpp}` | still builds new devices per call |
| CLI `type_matches`, `type_union`, `visible_devices`, login rollback | deleted | |

## Migration steps
**Verification after every step:** `python Build.py --stages CLEAN CONFIGURE BUILD VERIFY TEST`.

**Walkthrough (W)**, recorded before step 1 and repeated after steps 8 and 10-13: drive the GUI with fake devices
through its MCP tools, set up as in `20261226-223752-mainwindow.md` (separate storage folder, MCP enabled, two
fake devices with a password). Rename a strip and a socket, wrong then right password, switch, reset, reopen;
compare `get_ui_state` with the recording.

**Hardware (H)**, yours to run: `CliTests.py` with one USB and one LAN strip, before step 1 and after
steps 3, 6, 8, 9, 11 and 13. After step 8 also refresh in the GUI while unplugging and replugging a strip. After
step 12 open a USB strip and a LAN strip in the GUI by hand: the USB strip must go straight to its sockets,
never to the login page.

*Inside the library:*

1. **Seam and tests.** Add `device_search`, inject it into the core, and add `libsokketter/tests` (GoogleTest).
   The test target compiles the library sources itself, because internals are not exported from a shared
   library. Exclude `tests/` from the recursive glob in `libsokketter/CMakeLists.txt`. Pin today's
   behavior: see *Test strategy*. Until step 7 these tests must not call `power_strip::save()`, which reaches the
   singleton instead of the core under test.
2. **Delete unused API:** `device(index)`, `is_powered_on`; make `settings`, `logs_path` and
   `is_new_release_available` internal.
3. **D1.** Every operation takes one local reference to the connection. Own step, with a test that detaches
   during a blocked write.
4. **Logging.** Move the logger functions and the macro into `logging.{h,cpp}`; replace the includes of
   `sokketter_core.h` in the device and storage files. Then, as separate changes in this order: the "write only
   after reading" flag of D5 in the core, D6, and the sink with its own callback. The order matters: today the null
   logger crashes a late save before it reaches the file, so D6 alone would turn that crash into lost data. Then delete the null checks and `settings`.
5. **Update check.** Move `replace_file` out of `update_check_storage` and make the rest stateless functions; extract
   `update_checker` with the injected request. Add its tests.
6. **Model table and one USB class.** Add the plain public enum `device_bus`; replace the factory and the USB
   classes; rename the LAN strip. `power_strip_type` stays for now as a column of the table. Update "Adding a supported
   device" in `AGENTS.md`.
7. **Records and registry.** Add the plain public struct `power_strip_settings`, `stored_power_strip` and
   `restore`/`record`; make `database_storage` stateless; extract `device_registry` with the list, its mutex and the
   locked functions; add `persist`, which `power_strip::save()` calls from now on instead of the singleton. The public
   `socket` objects stay the only owner of socket names until step 13: `record`, `restore`, and later `info` and `apply`,
   read and write them under the state mutex. `test_device` moves onto the base, its creation into `test_devices`. The 3 `dynamic_cast`s go. Then,
   as separate changes, D3, the stricter `replace_file` with D4, and the unreadable file of D5. A test renames a
   socket through `socket::configure`, saves and loads it again. Update `AGENTS.md` (persistence).
8. **Enumerator.** Move the search thread and the search rules, unchanged, into `device_enumerator`. The core
   keeps `initialize`, `deinitialize` and its parts. Update `AGENTS.md` (architecture).

*Public API:*

9. **Reasons inside the library.** `operation_result` and `socket_reading` in the device classes, `with_session` in the
   LAN strip; the existing public functions convert them to `bool` and `optional`.
10. **Snapshot and settings.** Add `power_strip_info`, `info` and `apply`; move the GUI forms and rows, the
    MCP descriptions and `sokketter-ui/tests/test_mcp_ui_tools.cpp` (126, 161) over to `info` and `apply`.
11. **Filter.** Two `bool`s instead of the mask, `devices()` returns only matching strips, the asynchronous search
    gets its new name; delete the CLI helpers; update the three CLI test files that use the mask.
    `power_strip_type` loses its combined values.
12. **Login.** Add `log_in`, `log_out`, `verify_login`; move CLI, GUI and `test_authentication.cpp` over (D2).
    Delete `configure`, `save`, `try_authenticate`, `power_strip_configuration`, `power_strip_authentication` and
    now also `power_strip_type`.
13. **Socket operations.** Move them, and the ownership of the socket settings, onto `power_strip`, then CLI, GUI and the CLI tests (with the helper from the
    mapping); delete `socket`; make `power_strip` abstract and non-copyable. Update `AGENTS.md` and
    `libsokketter-test-app`; that app is not part of the build (`CMakeLists.txt:121`), so enable it once to check it.

## Acceptance checks
| # | Diagnosed cost | Check | Today | After |
| --- | --- | --- | --- | --- |
| A1 | A new USB strip touches many places | Adding a made-up USB model in a scratch copy changes exactly one source file, and it is found, saved and loaded in a test | 6 files | pass: a made-up row (`SCRATCH-USB`) changed only `power_strip_models.cpp`; a temporary test found, saved and loaded it (then removed) |
| A2 | Library-owned fields can be overwritten | No public function accepts an id, address, bus or authentication type; a test renames a strip while an enumeration stores a new address, and both survive | no | pass: `apply` takes names and socket settings only, `log_in` a password; concurrent rename-while-storing-address tests pass |
| A3 | Internals are public | `power_strip` cannot be copied (`static_assert` in a test); `detach`, mutable sockets and protected data are gone from the header | no | pass: `static_assert`s in `test_operation_results.cpp`; no `detach`, sockets or protected data in the header |
| A4 | Failures are lost | Tests get different results for: detached, open failed, no answer, password missing, password rejected, write to storage failed | no | pass: NOT_CONNECTED, UNREACHABLE, TRANSFER_FAILED, PASSWORD_MISSING, PASSWORD_REJECTED, NOT_SAVED each have a test |
| A5 | Core untested | Every rule listed for the core under *Test strategy* has a test without hardware | 0 tests | pass: every rule in *Test strategy* has a test without hardware (restore with a different socket count added at the end) |
| A6 | Mask arithmetic | No `static_cast` on a device type or filter in library, CLI and GUI | over 20 lines | pass: no `static_cast` on a type, bus or filter in library, CLI or GUI |
| A7 | Unlocked socket names | Settings are reached only under the state mutex; the test for A2 also saves concurrently. This shows no lost or mixed values, not the absence of every race: the project has no sanitizer build | no | pass, within the stated limit: settings only under the state mutex; concurrent rename/save test passes; no sanitizer run |
| A8 | The tests protect the rules | Breaking each on purpose fails a test: match by address instead of MAC, skip the detach sweep, store a rejected password, call `persist` under the state mutex, let a closed registry save, ignore the completion number | no | pass: all six breakages fail a test (address match needed a stronger assertion first); a seventh, `persist` under the mutex in `log_out`, added after review, also fails one |
| A9 | The core does four jobs | `sokketter_core.h` contains no mutex, thread, version or logger member and `sokketter_core.cpp` no HTTP, JSON or search code; no file but `libsokketter.cpp`, the core itself and its tests includes it | 12 other files | pass: core is 102 + 70 lines, members are the four parts; only `libsokketter.cpp` and `test_core.cpp` include it |
| A10 | The lock rule lives in comments | The database mutex is a private member of `device_registry` and no function requires its caller to hold it | 2 functions, 14 lock blocks | pass: the mutex is private; only private `_locked` helpers run with it held |
| A11 | The update check cannot be tested | Tests without network cover: newer, equal and older version, unusable answer, no answer, old cache formats | 0 tests | pass: newer, equal (version test), older, unusable answer, no answer, old cache formats |
| A12 | The logger can be null | A test logs before `initialize()`, after level `OFF` and after `deinitialize()`; another runs a real `kommpot::devices()` with a made-up USB id after `OFF`, which makes kommpot log | crashes | pass: logging before configuration, while OFF, after stop; kommpot searches with a made-up USB id while OFF and after stop |
| A13 | A failed start empties `devices.json` | After a fake search that fails to start, and after a file that could not be opened, the file is unchanged after `deinitialize()` | no | pass: `a_failed_start_leaves_the_file_alone`, `a_device_list_that_cannot_be_read_is_not_overwritten` |

## Test strategy
- **Fake connection:** `kommpot::device_communication` is abstract, so a scripted one can stand in for USB and
  LAN strips and record the bytes sent.
- **Step 1 pins today's behavior:** the bytes for switching and reading on USB; LAN login, switching, state
  parsing and cache; `devices.json` written and read, including old files; and for the core: reattach by MAC,
  foreign MAC at a known address, moved address, detach sweep, excluded bus, both buses off, the latest pending
  request wins, a late result is still added, a late completion of an abandoned search does not end the next one,
  shutdown during a search. For the late completion the core's 5 minute limit becomes a constructor parameter.
  Also: a missing name in `devices.json` loads as an empty text, not as the default name;
  a newly found strip is listed and stored as "Unnamed power strip" (the fakes set their own names, so no
  existing test would notice a change), and `try_authenticate()` succeeds on USB strips.
- **Added with the new API:** `verify_login()` is `OK` without a login and fails on a fake without a password;
  `apply()` with a different number of sockets changes nothing; `restore()` with a different number keeps the
  common part; `null` and unknown entries are skipped.
- **Added with the new units:** `update_checker` with a fixed answer; `replace_file` when writing or replacing
  fails, keeping permissions, following a link, and on Windows with the target open; two threads that integrate, detach, save and look up at once in `device_registry`.
- **Setup:** each test gets its own `LIBSOKKETTER_TEST_STORAGE_PATH`. Until step 4, device and storage tests register a
  "sokketter" logger, because `SOKKETTER_LOGGER` is null otherwise. Core tests must not: `initialize()`
  registers it, and spdlog throws if it exists. From step 4 on, no test needs a logger. Core tests always end with `deinitialize()`.
- **Existing tests:** `sokketter-cli/tests` must pass unchanged through step 9. Later only their library calls
  change, never an expected text or exit code.
- **Not covered automatically:** kommpot's real timing, real USB and LAN strips (H), and the look of the GUI (W).

## Risks
| Risk | Likelihood | Mitigation |
| --- | --- | --- |
| The fakes prove our rules, not real devices | high | H after the steps that touch device code; without it, treat those steps as unverified |
| The GUI changes in steps 10-13 have no tests of their own, and W uses only fakes with a password | medium | W, the manual check after step 12; keep each step a one-to-one replacement of calls |
| Deadlock if `persist` runs under the state mutex | medium | rule in `power_strip_base`; a test whose `persist` calls `info()` (A8) |
| The USB lock shared by all strips is lost in the merge | low | it moves unchanged; test that two USB strips never transfer at once |
| Moving the search code changes its timing or shutdown | medium | it moves unchanged in a step of its own; the shutdown and late-result tests from step 1; H after step 8 |
| `replace_file` behaves differently from writing in place (permissions, owner, links, another process reading) | medium | the rules in its description, tests; on failure the old file stays and the result is `false` |
| 13 steps are a long time on a branch | medium | every step can be merged on its own; stop after 8 if the API can wait |
| Outside users of the library break | certain | your decision; name the changes in the release notes |
| Linux and macOS behave differently | low | CI builds and tests all platforms; W runs on Windows only |

## Out of scope
- **Showing the new reasons to users** and failing the CLI when saving failed. It changes texts and exit
  codes, so it is a feature of its own, and cheap after step 13.
- A reattached strip whose `initialize()` fails is still marked as connected (core 1091-1097).
- A corrupt (not merely unreadable) `devices.json` is replaced with an empty database on exit (`load()` starts empty, `deinitialize()` saves).
- Two different LAN models on port 80 cannot be told apart (`power_strip_factory.cpp` 198).
- The version comparison keeps every digit, so "1.2.3-rc1" counts as 1.2.31 (core `normalize_version_string`).
- The LAN strip sends the password without escaping it (`pw=` + password), so `&`, `+` or `%` in it may not arrive
  intact. Whether the strip expects escaping needs a real device.
- Closing the application waits for a running update check, up to its 10 second timeout.
- `third-party/kommpot` has the same null logger and settings pattern; it is vendored and not touched.
- The parked `mainwindow.cpp` plan. If this plan is carried out first, that one needs a new revision, because it
  is written against `socket`, `configure` and `save`.

## Critique
### Revision 2
A second independent subagent that saw neither the proposals nor the author's reasoning. It found no unit to drop
and no simpler design, and confirmed that all 14 lock blocks, the callback order and the shutdown order survive the
split. It judged the draft not approvable until its first five points were fixed. All eleven are resolved; those marked
"suspicion" were not proven, but are cheap to guard against.

| Objection | Resolution |
| --- | --- |
| D6 was half fixed: kommpot's logger is null too, and the check could not notice | fixed: discarding callback, A12 extended |
| Making the logger safe before D5 turns a crash into lost data; the D5 text was wrong about today | fixed: the write flag comes first in step 4, text corrected |
| `replace_file` could install a cut-off file, expose passwords, change the owner (suspicion), or fail while another process reads (suspicion) | fixed: rules added, applied before the device list uses it |
| `persist` was introduced in three different steps | fixed: step 7, provided by the registry |
| Socket names had two owners during steps 7-12 | fixed: `socket` stays the owner until step 13, with a test |
| The GitHub request had no home | fixed: `fetch_latest_release()`, A9 covers the `.cpp` |
| An unreadable `devices.json` was overwritten as well | fixed: part of D5 |
| It was unclear what a closed registry still does | fixed: only file writes stop |
| The completion number was moved without a test | fixed: adjustable limit, test, A8 |
| Logging at program exit touched destroyed objects (suspicion) | fixed: one holder that is never destroyed |
| Fakes and missing names behave slightly differently; the cast count was wrong | fixed: listed, pinned, recounted |

### Revision 1
Step numbers in this table are those of revision 1.

Independent subagent that saw neither the proposals nor the author's reasoning. It found no simpler design that
removes the same costs, confirmed D1, D2 and D4, and judged the first draft not approvable until its first six
points were fixed. All nine held up against the code.

| Objection | Resolution |
| --- | --- |
| Steps 7-10 do not compile in the planned order: the bus type came last but was needed first | fixed: reordered to snapshot, filter, login, sockets |
| `verify_login()` on USB strips was undefined; the wrong choice would send every USB strip in the GUI to the login page | fixed: defined as `OK`, tested, plus a manual GUI check |
| The default name "Unnamed power strip" was lost | fixed: default in the struct, pinned in step 1 |
| `socket::to_string` does have callers, and the affected tests were not named | fixed: mapping, helper, test files named per step |
| The test setup would throw, because the core registers the same logger | fixed: separate rules for core and device tests |
| Internal types formed a cycle and lacked a home; fakes could appear disconnected | fixed: `power_strip_model.h`, fakes defined explicitly |
| `apply()` with a different number of sockets was undefined | fixed: rejected, nothing changes |
| Null devices can still come from `null` entries and `release_resources()` | fixed: D3 extended, the list is cleared |
| A7 required a sanitizer the project does not have; the filter step had no hardware check | fixed: A7 reduced, H after step 8 |

## Open questions for the reviewer
1. All 13 steps, or stop after step 8? Stopping there gives you the tests, the reworked inside and the fixes for
   D1 and D3-D6, and leaves the applications' library calls almost unchanged. It does not give you failure reasons or fix D2.
2. D1-D6 can also be fixed first, as small separate commits. Recommended if a release is close.

## Coverage gaps
- Nothing was built or run; all statements come from reading the code.
- `third-party/kommpot` was read only at its public header; one architect read parts of its search code.
- The challenge round worked from a condensed version of the proposals.
- Most of the CLI tests were only searched, not read. All library files have now been read except the five USB
  classes, of which revision 1 compared the differences.
- The extension in revision 2 was designed by the main agent from the panel's proposals C and D, without a new panel.

## Progress
| Step | Status | Verification | Checkpoint | Notes |
| --- | --- | --- | --- | --- |
| Baseline | done | `Build.py` CLEAN..TEST: build OK, 216 tests passed; 130 MSVC warnings (118 C4267, 10 C4996, 2 C4018) | `a04d62d` | Your local kommpot change (static build) kept. W/H through MCP with the real EG-PMS2 (USB) and EG-PMxx-LAN: list, socket states, rename strip + socket, reset time, reopen, saved `devices.json`. Switching not run: all 8 sockets were on |
| 1 | done | full run: build OK, 245 tests passed (216 + 29 new library tests) | `2063006` | Characterization tests pass on unchanged library code; mutation checks are done once for all tests (A8). Library warnings now appear twice, because the test target compiles the library sources too. New files formatted with clang-format 19.1; existing files do not follow that version, so edits there keep their style by hand. |
| 2 | done | Build.py CONFIGURE BUILD TEST: 245 passed (no CLEAN between full runs) | `89102d2` | Header lost exactly: logs_path, settings, is_new_release_available, socket::is_powered_on, device(index). logs_path is now declared internally in sokketter_core.h; core's device(index) deleted. A CLI comment that named device(index) was shortened. |
| 3 | done | full run: 246 passed; new D1 test crashed the test process before the fix, passes 5/5 after | `aa2ff36` | D1 fixed: power_strip_base keeps the pointer private; operations take communication() once (under the state lock) and keep their reference. LAN helpers get the connection as a parameter. |
| 4 | done | full run: 251 passed (5 new: 4 logging, 1 D5) | `df55591` | logging.{h,cpp}: library_logger() reads a never-destroyed holder (silent logger when off); logging_session configure/start/stop; sink copies the callback; kommpot gets CRIT + a discarding callback when off/stopped (D6). D5 guard: save_loaded_database() writes only after the file was read. 12 includes of sokketter_core.h now include logging.h; 7 null checks and core::settings() deleted. The logger is no longer in spdlog's registry (nothing looked it up by name). |
| 5 | done | full run: 256 passed (5 new update tests) | `816c76e` | file_replace.{h,cpp} (moved from update_check_storage, unchanged rules for now); update_check_storage is a namespace of load/save/path; update_checker owns thread, running flag and cache mutex, takes the fetch function; fetch_latest_release() is the moved GitHub request, now returning the text; version functions are free functions. RELEASE_LINK moved onto update_checker. Walkthrough after step 4 with real strips: identical to baseline. |
| 6 | done | full run: 258 passed (2 new table tests); real-strip walkthrough identical to baseline | `203cd02` | Public enum device_bus added. power_strip_model.h (plain data, includes no device), power_strip_models.{h,cpp} table replaces power_strip_factory; energenie_usb_strip replaces energenie_eg_base and the 5 USB classes; energenie_eg_pmxx_lan renamed energenie_lan_strip and put directly on power_strip_base. 16 files deleted, 6 added. Dead m_serial_number/m_socket_number gone. power_strip_type kept as a table column. AGENTS.md updated. |
| 7 | done | full run: 265 passed, 1 skipped (symlink test needs rights Windows does not give; runs on Linux/macOS) | `29c3dde` | Public power_strip_settings and device_bus::TEST added. stored_power_strip + persist_function in power_strip_model.h; power_strip_base gets model+persist, restore/record replace copyFrom; registry (open/close/save/persist/snapshot/find/forget/integrate/detach_missing) owns list and mutex; database_storage is load/save/path; core keeps no lock of its own for the list; the 3 dynamic_casts are gone, power_strip::save() has one until step 12. test_device on the base (login type stays Unknown without a test password, a CLI test caught my first try), creation in test_devices. D3 (null/unknown entries skipped), D4 (convert first; replace_file flushes/closes/checks, copies permissions first, follows links, writes in place for another owner, retries rename on Windows) and D5 (unreadable file: registry stays closed) with tests. Done in one pass rather than as separate changes. AGENTS.md updated. |
| 8 | done | full run: 267 passed; real-strip walkthrough identical to baseline (list, states, stored file) | `4dbc7c5` | Search thread, request debounce, completion generations, probe/create/reattach moved unchanged into device_enumerator (run/start/stop); core is 190 lines and only starts/stops logging, registry, enumerator, updates. Completion timeout became a constructor parameter (default 5 min, same as before) so a test can shorten it. Fake search now fixes skip_completion when a search is scheduled. New tests: a late completion of an abandoned search does not end the next one; a search starts again after stop(). AGENTS.md describes the parts. |
| 9 | done | full run: 272 passed; real-strip walkthrough identical to baseline | `629ceae` | Public operation_result and socket_reading added. Base builds the public sockets once and routes them to protected write_power/read_power/check_password (zero-based); try_authenticate moved to the base (check_password of the stored password). USB, LAN and fake strips return reasons; LAN login separates TRANSFER_FAILED from PASSWORD_REJECTED, and its three open/login/logout/close copies are one with_session. Public socket and try_authenticate still return bool/optional. Tests reach the protected operations through test-only subclasses (using-declarations), so A4's device part is covered now: detached, open failed, no answer, password missing, password rejected, invalid socket, no login on a fake. |
| 10 | done | full run: 277 passed; GUI walkthrough with both real strips (rename strip and socket, reset time, save, reopen) identical to baseline | `8ac6ef4` | Public power_strip_info, info() and apply() added (the base implements them under the state mutex, apply saves once without it and returns INVALID_SOCKET/NOT_SAVED). Header gets <memory>. GUI rows, socket page, edit forms and save, MCP descriptions and test_mcp_ui_tools moved to info/apply; the GUI login still uses configure until step 12 but refreshes its row from info(). DeviceEditForm now returns name()/description(). Tests: A2 deterministic (rename after a search stored a new address) and concurrent (50 renames during searches that move the address), count mismatch changes nothing, info fields, NOT_SAVED after deinitialize. |
| 11 | done | full run: 279 passed; GUI walkthrough identical to baseline; read-only CLI on both real strips: list (USB only), list ethernet, list usb,ethernet, power status by index and by serial, serial outside the selection refused, index out of range | `ea740bf` | device_filter is two bools with includes(bus) (fake strips always included); power_strip_type lost USB_DEVICES/ETHERNET_DEVICES/ALL_DEVICES. Registry sweep and model table take the filter and use the model's bus. devices() returns only matching strips (approved change); the background search is now start_device_search and still delivers all. CLI type_matches/type_union/visible_devices deleted, parse_device_types fills a filter; the serial path checks filter.includes(info().bus). GUI builds the filter from its two settings. The three CLI test files only changed their library calls. A6 holds: no static_cast on a type or filter left. |
| 12 | done | full CLEAN build + VERIFY + TEST: 274/282 pass; the 8 failures are CLI tests that compare stderr exactly and see libusb warnings about a Logitech Bluetooth mouse connected at 16:49, after step 11 (each failure checked: libusb lines are the only difference); warnings 138, same as step 11; GUI walkthrough on real strips same as baseline, both strips open straight to live socket states | `7c4001a` | header cut left a stray member of the old struct (fixed); device tests compare model storage keys instead of the removed type enum; CLI tests check has_valid_credentials instead of reading the password |
| 13 | done | full CLEAN build + VERIFY + TEST: 284/284 pass; warnings 138, same set as step 12; libsokketter-test-app enabled once and compiles (not run: it switches every socket), then disabled again; GUI walkthrough on real strips same as baseline; read-only CLI on both strips: list, power status by index and serial, selected sockets, out-of-range 0 and 5 rejected before any I/O | `645036a` | socket class, sockets(), socket(index), detach and protected data gone from the header; power_strip abstract and not copyable (A3 static_asserts); base owns the socket settings and checks socket numbers (INVALID_SOCKET); public is_connected reads info(), the base's is_attached replaces the override the fake strip needed; forget_device returns a result; CLI tests share socket_status_text.h; AGENTS.md: adding a device is one table row |

## Found during implementation
| # | Where | What | Status |
| --- | --- | --- | --- |
| F1 | `sokketter-cli/tests/test_subcommands.cpp`, `test_device_types.cpp` | Eight CLI tests that run without fake strips compare stderr exactly, so they fail whenever libusb prints a warning about an unrelated device on the machine (here a Logitech Bluetooth mouse: `set_composite_interface` warnings). Seen from step 12 on, after the mouse connected; the code under test is not involved. | Not fixed (not part of this refactoring). Possible fix: compare only the CLI's own lines, or have kommpot set libusb's log level. |
| F2 | `libsokketter/tests/test_core.cpp` | The foreign-host test did not notice matching by address: the stored strip then takes the foreign MAC, and the regular search adds the moved one as new, so ids and addresses still match. It now also checks that the stored name stays with its strip. | Fixed (test only). |
| F3 | `sokketter_core.cpp`, `.h` | Unused includes left from step 8 (JSON, kommpot, `<thread>`, `<mutex>`). | Removed. |
| F4 | `libsokketter/tests/test_devices.cpp` | The test that pins the old display names threw on any new table row, which would have made adding a device a two-file change. | It now checks only the models that existed before. |

## Outcome
**Result:** all 13 steps done; every acceptance check passes. Final run: CLEAN, CONFIGURE, BUILD, VERIFY, TEST, 292 tests,
138 compiler warnings (130 at the baseline): the same kinds, `getenv` (C4996) now reported in the new files the code moved
into, and size conversions (C4267) in `energenie_usb_strip.cpp`.

**Diagnosis re-judged for the new code**
| Dimension | Before | After |
| --- | --- | --- |
| Complexity | concern | ok: one USB class and one table; a new USB model is one row (A1) |
| Responsibilities | concern | ok: snapshot (`info`) and operations are separate; the core only starts and stops four parts |
| Coupling & dependencies | concern | ok: abstract, non-copyable public class; nothing outside the library reaches internals |
| Robustness | concern | ok: every operation returns a reason; D1-D6 fixed, each with a test |
| Performance by design | ok | ok |
| Changeability & testability | concern | ok: 77 library tests run without hardware; seven deliberate breakages are caught |

**Public API comparison:** removed exactly what *Mapping* deletes (`socket`, `power_strip_configuration`, `power_strip_authentication`,
`power_strip_type` and its string function, `configuration`/`configure`/`save`/`try_authenticate`, `sockets`/`socket`, `detach`,
`settings`, `logs_path`, `is_new_release_available`, `device(index)`); added `power_strip_info`, `power_strip_settings`,
`operation_result`, `socket_reading`, `device_bus`, `device_filter::usb`/`ethernet`, `start_device_search`, and the strip operations.

**Independent review** (fresh agent, read-only): no high-severity defect; confirmed CLI texts and exit codes, `devices.json`, the
reattach rule, lock order, shutdown order and the password fix. Its low-severity points:
1. `replace_file` retries 20 x 50 ms on access denied while the registry mutex is held, so a save that can never succeed (another
   user's file) stalls about 1 s; Windows never writes in place for another owner. Kept as approved in D4; follow-up below.
2. Missing `replace_file` tests: added (folder cannot be made, target held open, permissions kept on Linux/macOS).
3. `persist` under the mutex in `log_out` was not caught: test added, the breakage now fails it.
4. `detach()` can run kommpot's `close()` under the state mutex (old behavior, comment overstates it): not changed, follow-up.
5. `TESTING.md` and one header comment named removed functions: fixed.
6. The CLI tests now filter with the same library call as the CLI, so filtering is covered by the library tests only. Accepted.

**Deviations from the plan:** none in design. Small ones are in *Progress* and *Found during implementation*.

**Real strips (EG-PMS2 over USB, EG-PMxx-LAN at 192.168.50.166), Windows only:** GUI walkthrough over MCP after steps 7-13 identical to
the baseline (rename strip and socket, reset time, save, reopen, stored file); read-only CLI after steps 11 and 13. With your OK, socket 4 on both strips was switched off and on again through the GUI's MCP
server (single click, state read back each time, no error dialog); the CLI then read all 8 sockets as on.

**Not verified:** Linux and macOS builds and tests; toggle and timed reset on real strips; logging in to the LAN strip with a typed password
(the stored one was used); CLI login/logout on real hardware; `CliTests.py`; unplugging a strip during a search.

**Follow-ups:** shorten or narrow the `replace_file` retry (review 1); close kommpot connections outside the state mutex (review 4);
make the eight stderr-exact CLI tests ignore libusb warnings (F1).
