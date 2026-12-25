---
name: test-release-package
description: Runs the sokketter testing plan (TESTING.md) against the packages from a GitHub Actions build-artifacts run or a release, on the OS the agent is running on (Windows, Ubuntu or macOS), and records the results in a per-OS copy (TESTING-windows.md, TESTING-linux.md, TESTING-macos.md). Use when asked to test a build or release on this machine, to run the testing plan, to fill in the result column for the current OS, or to verify the installation packages.
---

# Test release package: run TESTING.md on the current OS

The result is a copy of [TESTING.md](../../../TESTING.md) named after the OS, with the result
column for the current OS filled in, a run summary and a list of the defects found. The run uses the
**packages** (installer, `.deb`, AppImage, DMG, zips), not a local build, and connected hardware
where it is available.

## When to use

- "Test the packages from run <id> / release <tag> on this machine", "run the testing plan",
  "fill in the Windows/Linux/macOS column".

## When NOT to use

- Building or unit-testing the code: use `python Build.py --stages CLEAN CONFIGURE BUILD VERIFY TEST`
  (see [AGENTS.md](../../../AGENTS.md)).
- Fixing the defects found: report them, then fix them only when asked, one change per branch.

## Inputs

- **Source of the packages:** a GitHub Actions run id or URL, or a release tag. If none is given,
  ask. Do not pick one on your own.
- **Hardware on hand:** check what is connected (step 2); ask the user which devices exist and
  whether they can unplug and replug them during the run.
- **LAN password:** needed for the EG-PMxx-LAN cases. Ask for it. Never write it into the report,
  a log line you show, or a commit.

## Ground rules

- **Ask before anything outward-facing or hard to reverse** that the user has not already
  agreed to: installing system-wide (`sudo`, UAC), changing OS settings (dark mode), toggling
  sockets that power real equipment. Starting this skill is agreement to install and remove
  sokketter per-user and to toggle the test strips; say so when you start.
- **Back up first, restore at the end:** the storage folder, socket states, OS theme, shortcuts and
  any existing installation (step 2, step 9).
- **Stop only processes you started.** Record their ids.
- **Put downloads in their own empty folder** in the session scratch directory and keep helper
  scripts elsewhere; run Python that reads downloaded files with `-I`.
- **Never run Build.py's PACKAGE stage on the test machine:** its installer validation reuses the
  real AppId and shortcut names, and its uninstall removes an existing installation's
  registration and Start-menu shortcut.
- **Report honestly:** a case is ✅ only if every part of **Expected** was observed. Mark a part you
  could not check as not checked in the notes; mark a case you could not run ⬜ or ⚠️ with the
  reason. Never fill in a result you did not observe.
- **Do not commit** unless the user asks. If asked, commit the report on its own branch.

## Result legend (from TESTING.md)

✅ Pass · ❌ Fail · ⚠️ Blocked/NA (no hardware, wrong platform) · ⬜ Not run (needs a person or a
step that was not done). TESTING.md pre-marks cases that do not apply to a platform with ⚠️;
keep those unless the case does apply here.

## Progress updates

Every message to the user that says which test case is running now (e.g. "currently running
CLI-HW-23") must also say how many cases are already done out of all of them:

> Running CLI-HW-23 (LAN toggle cycle): 41 of 131 cases done.

- **N (all cases)** is the number of test case rows in the report: every row whose ID matches
  `CLI-PRS-*`, `CLI-HW-*`, `UI-FUN-*`, `UI-HW-*`, `INST-*`. Count it once, when the report copy is
  created (step 3); `mark_results.py` prints it as `total cases`. Do not count `AUTO-*` rows
  (future development) and do not drop cases that do not apply to this OS: they are part of N.
- **Done** is the number of cases whose result for this run is decided: ✅, ❌, or ⚠️ for this run
  (no hardware, needs a person, other platform, including the pre-marked ⚠️ that were confirmed).
  A case is not done while any of its steps still has to run.
- Keep a running list of finished case IDs with their results while you work (e.g. a JSON file
  in the scratch directory, the same one later passed to `mark_results.py`), so the count stays
  right across long runs and context summaries.
- When a message names several cases ("running CLI-PRS-01 to CLI-PRS-28"), give the count from
  before that batch; after the batch, report the new count.

## Procedure

### 1. Identify the platform and the packages

- OS and architecture: Windows → `$env:PROCESSOR_ARCHITECTURE` and `[Environment]::OSVersion`;
  Linux → `uname -m`, `/etc/os-release`; macOS → `uname -m`, `sw_vers`.
- Result column and report file:

  | OS      | Column            | Report file           |
  | ------- | ----------------- | --------------------- |
  | Windows | `Result: Windows` | `TESTING-windows.md`  |
  | Ubuntu  | `Result: Linux`   | `TESTING-linux.md`    |
  | macOS   | `Result: macOS`   | `TESTING-macos.md`    |

- List the artifacts and pick the ones for this OS and architecture (names look like
  `sokketter-<ver>-windows-2022Server-x86_64`, `sokketter-<ver>-linux-22.04-x86_64`,
  `sokketter-<ver>-macos-15.8-arm64`, plus `sokketter-cli-…` and `libsokketter-…`):

  ```sh
  gh run view <run-id> -R morwy/sokketter                  # jobs and artifact names
  gh run download <run-id> -R morwy/sokketter -n <ui-artifact> -n <cli-artifact> -D <download-dir>
  # release instead: gh release download <tag> -R morwy/sokketter -p '<pattern>' -D <download-dir>
  ```

  If the job for this platform has not finished, say so and wait or ask. Do not substitute
  another platform's package. Unpack the zips into separate folders.

### 2. Preflight: record and back up

- Copy the storage folder (`C:\ProgramData\sokketter`, `~/.local/share/sokketter`,
  `/Users/Shared/sokketter`) to the scratch directory.
- Existing installation: Windows → uninstall key
  `HKCU|HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{9E2D4F0C-9E5B-4C6A-9F0C-1E2A3B4C5D6E}_is1`
  and `%LOCALAPPDATA%\Programs\sokketter`; Linux → `dpkg -l sokketter`; macOS →
  `/Applications/sokketter.app`. An older installed release doubles as the "previous release"
  for INST-05; note its version.
- Shortcuts that exist (Start menu, desktop, `.desktop` entries).
- Qt on `PATH` (it must not be, or missing runtime libraries go unnoticed); note whether the
  machine is a clean VM.
- Connected devices: Windows `Get-PnpDevice -PresentOnly | ? InstanceId -match 'VID_04B4'`;
  Linux `lsusb | grep 04b4`; macOS `system_profiler SPUSBDataType`. LAN strip: its address is in
  `devices.json` (`address`); `ping` it.
- Socket states of every strip (`sokketter-cli power status …`) and the OS light/dark setting, to
  restore later.

### 3. Create the report copy

Copy `TESTING.md` to the report file. Keep its line endings (TESTING.md uses CRLF) and table
widths. Fill only this OS's column; leave the other columns as they are. Results are written with
[scripts/mark_results.py](scripts/mark_results.py) (step 8).

Count N, the number of test cases (see [Progress updates](#progress-updates)), now, and start the
list of finished cases. Running `mark_results.py` with an empty map (`{}`) on the fresh copy
prints `total cases` without changing anything.

### 4. Install (section C, first part)

Order the installation cases so that one install serves the CLI and GUI cases:

1. **INST-05** if a previous release is installed: install the new package over it without
   uninstalling. Check that one installation is registered, `devices.json`/`sokketter-ui.json` are
   unchanged (compare hashes with the backup), and look for files the old version leaves behind.
2. **INST-04:** install the same package again.
3. Run sections A and B (steps 5–7) against the **installed** binaries.
4. Later (step 8): **INST-06** uninstall, **INST-01** clean install, then INST-02/03/07, the
   platform cases and the zips, and finally reinstall so the machine ends with the new version.

Silent install and removal commands are in TESTING.md section C. Windows per-user:
`setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /LOG=<log>`; add
`/MERGETASKS=desktopicon` when restoring a user who had the desktop icon. Read the install log for
errors. Linux `.deb` and `/ALLUSERS` need elevation: ask first.

### 5. CLI cases (section A)

- **Windows Git Bash:** set `MSYS_NO_PATHCONV=1`, otherwise `/help` becomes a path. In
  PowerShell, do not name a helper function `R` (alias of `Invoke-History`).
- Capture stdout, stderr and the exit code for every command.
- **No-device cases** (CLI-PRS-04, CLI-PRS-18): with devices saved in `devices.json` the CLI lists
  them as `disconnected`. Run these with `devices.json` temporarily set to `[]` and the USB strip
  unplugged, then put the file back. Do not change the file while the GUI is running.
- **Fake device** (CLI-PRS-28): `LIBSOKKETTER_TEST_DEVICE_NUMBER=1` and
  `LIBSOKKETTER_TEST_DEVICE_PASSWORD=<anything>`; release builds honour it.
- **LAN device:** `login`/`logout`/`power` search USB only unless `-t ethernet` is given. Run each
  case as written first and record that result, then with `-t ethernet` if it differs, and say so
  in the notes. Each LAN command can take ~45 s (network scan); run long loops in the background
  and wait for completion instead of polling.
- **Database cases** (CLI-HW-16/17): remove an entry or truncate `devices.json`, run `list`,
  inspect the file, then restore it from the backup.
- Toggle cases switch mains power: restore the recorded socket states afterwards.
- After many runs the GitHub update check may print a 403 to stderr; note it, it is not the case
  under test.

### 6. GUI cases (section B) through the MCP server

The GUI embeds an MCP server for exactly this (see TESTING.md, "AI-driven UI testing").

- Before launching, set `"is_mcp_server_enabled": true` in `sokketter-ui.json` (the app is
  closed, so the file is not overwritten). Launch the installed app and record its process id.
- Talk to it with [scripts/mcp_client.py](scripts/mcp_client.py):
  `python -I mcp_client.py <tool> '<json args>' [--port N] [--png out.png]`;
  `python -I mcp_client.py tools` lists the tools and their arguments.
- Tool habits that avoid false results:
  - `click` takes `widget` (object name), or `list` + `row`/`id`, or both for a widget in a row.
  - Call `wait_for_idle` after every action. Use `ignore_enumeration: true` after socket actions.
    Before navigating to a device, wait for a full idle (`timeout_ms` up to 60000): a click made
    during an enumeration can be refused ("not performed"), so the next step runs on the wrong page.
  - `set_text` types like a user (validators apply); use `submit: true` for Enter.
  - The MCP screenshot shows the client area only. Title bar colours, window position and
    other windows need an OS-level capture: Windows
    [scripts/windows/shot_window.ps1](scripts/windows/shot_window.ps1), Linux `import -window`
    or `gnome-screenshot -w`, macOS `screencapture -l <window id>`.
  - Tab bars and other widgets without an object name: click with the OS mouse. Windows:
    [scripts/windows/click_window.ps1](scripts/windows/click_window.ps1). Coordinates are logical
    client coordinates; the script applies the DPI scale.
- **Closing the app:** request a normal close and wait up to 90 s for the process to exit. While a
  network search runs, the process keeps running for ~40 s after its window closes. Never start an
  uninstall while it is still running.
- **Persistence cases** (UI-FUN-01, UI-FUN-10): close and relaunch at least 3 times and compare
  the saved `window` values with the real frame position each time; a single relaunch hides
  drift.
- **OS theme case** (UI-FUN-07): with permission, flip the OS setting (Windows:
  `AppsUseLightTheme` under `HKCU:\…\Themes\Personalize` plus a `WM_SETTINGCHANGE`
  "ImmersiveColorSet" broadcast), capture, and set it back.
- **Port cases** (UI-FUN-12): occupy the port with
  [scripts/occupy_port.py](scripts/occupy_port.py) (IPv4 and IPv6). Without MCP, read the status
  line through an OS-level capture after a mouse click on **Settings**. Stop the occupier, then
  restore the port.
- **"Open data folder"** (UI-FUN-05) opens the system's folder handler, which may be a third-party
  file manager. Compare with opening the folder through the shell before calling it a failure.

### 7. Hardware cases needing a person

Follow the order of section B2 and batch the steps that need hands, asking the user at each sync
point (one question per physical step, with a "skip" option that marks the affected cases ⚠️):

1. With everything connected: all UI-HW cases that need online devices, including the LAN login
   and the concurrent resets.
2. "Unplug the LAN strip": UI-HW-30 (toggle on the open socket list, then Refresh), CLI-HW-29.
3. "Unplug the USB strip": UI-HW-32, then the no-device cases (CLI-PRS-04/18, UI-FUN-02 with an
   empty `devices.json`, UI-HW-01 to UI-HW-07 with a legacy `devices.json` that has no
   `authentication-type`/`address`, UI-HW-33/34 deletes).
4. Before replugging, store a wrong LAN password in `devices.json` (app closed), relaunch, then
   "replug both": UI-HW-31. Log in again with the right password afterwards.

Devices not on hand: mark their cases ⚠️. Cases for another platform (e.g. udev on Windows): ⚠️ as
already pre-marked.

### 8. Remaining installation cases, then mark the report

- Close the app and confirm the process exited, then **INST-06** (silent uninstall): binaries,
  shortcuts and registration removed, storage folder kept.
- **INST-01** clean install with a log; check files, shortcuts, no `PATH` change. **INST-02**
  launch. **INST-03** CLI `--version` against the package name. **INST-07** launch from the OS
  launcher entry.
- Platform cases: Windows uninstall entry (`DisplayName`, `DisplayVersion`, `Publisher`,
  `DisplayIcon`), Linux `desktop-file-validate`, udev rule, `apt purge`, AppImage, macOS
  `hdiutil verify`, `codesign --verify`. Interactive wizards, SmartScreen, UAC and Gatekeeper
  dialogs need a person: ⬜ unless the user does them with you.
- Zips: run the CLI-only zip and the GUI zip from their unpacked folders.
- Write the results: create a JSON map `{"CLI-PRS-01": "✅", …}` for every case ID and run
  `python -I scripts/mark_results.py <report file> <Windows|Linux|macOS> <results.json>`. It
  fills only that column, keeps line endings and column widths, and lists IDs it did not find.
- Insert a **run section** after the introduction of the report:
  - a table: Date, Tester, OS (version, architecture, display scaling, clean VM or not), Build
    (version, commit and build date from the About page, static/shared), Packages (run/release link
    and artifact names), Hardware, Summary (counts per mark);
  - **Failures**: one bullet per ❌ case with what was observed, what was expected and, if found,
    the cause with a `file:line` link;
  - **Not run or blocked**: case IDs and why;
  - **Notes on passed cases**: deviations in wording, steps run differently (e.g. `-t ethernet`),
    parts not checked;
  - **Other findings**: defects that no case covers.
- Check the report with a markdown linter if the editor shows one (table style, alignment).

### 9. Restore and hand over

- Reinstall the new package if the user had sokketter installed before (with the same tasks, e.g.
  desktop icon).
- Restore `devices.json`, `sokketter-ui.json` and `update-check.json` from the backup and compare
  hashes; restore socket states, the OS theme and any shortcut a test uninstall removed.
- Stop processes you started (port occupier, app instances) by id; remove your temp folders.
- Report to the user: the counts, each failure in one line, what was not run, and anything on the
  machine that is not as it was before (e.g. a newer version installed). Offer to fix failures,
  each on its own branch.

## Scripts

| Script | Use |
| --- | --- |
| [scripts/mcp_client.py](scripts/mcp_client.py) | Minimal MCP client for the GUI's server (initialize, list tools, call a tool, save screenshots). |
| [scripts/mark_results.py](scripts/mark_results.py) | Fills one OS's result column of the report from a JSON map of case IDs to marks. |
| [scripts/occupy_port.py](scripts/occupy_port.py) | Holds a TCP port on IPv4 and IPv6 loopback for a number of seconds (UI-FUN-12). |
| [scripts/windows/shot_window.ps1](scripts/windows/shot_window.ps1) | Captures a process's main window including the title bar. |
| [scripts/windows/click_window.ps1](scripts/windows/click_window.ps1) | Real mouse click at logical client coordinates of a window found by title; optional capture. |
