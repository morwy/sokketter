#!/usr/bin/env python

"""
CLI test runner script for the project.

Runs the sokketter-cli test cases defined in TESTING.md (section A: parsing cases CLI-PRS-01..28
that require no hardware, and hardware cases CLI-HW-01..30 that require real devices) directly
against a built sokketter-cli binary. Every case is executed as a scripted invocation with
exit-code, stdout and stderr assertions; cases that are inherently physical (plugging in a
specific device, unplugging mid-session) prompt the operator for a Pass/Fail/Skip verdict.

The script expects a path to the folder containing the sokketter-cli binary. The path can be
provided via the --folder flag; without the flag the user is prompted for it. If nothing valid
is provided, the script exits with an error.

The run is split into two phases:
1. Parsing phase - all cases that work without any hardware. The operator is asked to disconnect
   all hardware beforehand, and the sokketter device database is cleaned for a fresh start.
2. Hardware phase - all cases that require real hardware. The operator is asked to switch the
   hardware on beforehand, and the device database is cleaned again.

After each phase a one-line phase statistics summary is printed. At the end of testing a single
combined TESTING.md-style markdown results table is printed (test id plus one result column for
the currently tested OS, filled with the bare emoji legend from TESTING.md), so the whole result
column can be copy-pasted straight into the TESTING.md execution tables. The same report is also
written to a "YYYY-MM-DD-HH-MM-cli-tests.md" markdown file. Whenever a case fails, the failed
assertion (expected) is reported together with the received exit code, stdout and stderr of the
last CLI invocation.

This script is designed to be cross-platform and should work on Windows, Linux, and macOS.
"""

# --------------------------------------------------------------------------------------------------
#
# Imports.
#
# --------------------------------------------------------------------------------------------------
import argparse
import contextlib
import json
import logging
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from enum import Enum

from Environment import Environment, System


# --------------------------------------------------------------------------------------------------
#
# Global variables.
#
# --------------------------------------------------------------------------------------------------
# The markdown results tables use the emoji legend from TESTING.md; make sure the console can
# encode them, even when it (or a redirection pipe) uses a legacy code page such as cp1252.
_stdout_reconfigure = getattr(sys.stdout, "reconfigure", None)
if callable(_stdout_reconfigure):
    _stdout_reconfigure(encoding="utf-8", errors="replace")


class TestStatus(str, Enum):
    """
    Enum to define the possible results of a single test case.
    """

    PASS = "Pass"
    FAIL = "Fail"
    BLOCKED = "Blocked"
    SKIPPED = "Skipped"


class CaseFailure(Exception):
    """
    Raised when a test case does not match its expectation; the case is recorded as Fail.
    """


class CaseBlocked(Exception):
    """
    Raised when a test case cannot be executed on the current setup; it is recorded as Blocked.
    """


# Device type display strings produced by power_strip::to_string(), used to parse list output.
DEVICE_TYPE_PATTERN = (
    r"Gembird SIS-PM|Gembird MSIS-PM \(2\)|Gembird MSIS-PM|Energenie EG-PMS|"
    r"Energenie EG-PMS2|Energenie EG-PMxx-LAN|TEST DEVICE|Unknown"
)

DEVICE_LINE_REGEX = re.compile(
    r"^(?P<index>\d+)\. .*"
    r"\((?P<type>" + DEVICE_TYPE_PATTERN + r"), (?P<id>[^,]+), "
    r"(?P<address>available at .+|disconnected)\)$"
)

LAN_TYPE = "Energenie EG-PMxx-LAN"

# TESTING.md result legend: each result cell of the markdown table is filled with one of these
# bare emoji verdicts so the whole column can be copy-pasted straight into the TESTING.md
# execution tables (the legend itself is printed once below the table).
STATUS_TO_CELL: dict[TestStatus, str] = {
    TestStatus.PASS: "✅",
    TestStatus.FAIL: "❌",
    TestStatus.BLOCKED: "⚠️",
    TestStatus.SKIPPED: "⬜",
}

RESULT_COLUMN_BY_SYSTEM: dict[System, str] = {
    System.WINDOWS: "Windows",
    System.LINUX: "Linux",
    System.MACOS: "macOS",
}

# Separator written to the log between consecutive test cases so each case's logs are visually
# delimited.
CASE_SEPARATOR = "-" * 79


# --------------------------------------------------------------------------------------------------
#
# Class definition.
#
# --------------------------------------------------------------------------------------------------
class CliTests:
    """
    Class to run the TESTING.md CLI cases against a built sokketter-cli binary.
    """

    def __init__(
        self,
        folder: str,
        storage_path: str | None,
        assume_hardware: bool,
        lan_password: str | None = None,
    ) -> None:
        """
        Initialize the CLI tests class.
        """
        self.logger = logging.getLogger(__name__)
        self.logger.info("CliTests class initialized.")

        self.system = Environment.get_os()
        self.logger.info("Operating system: %s", self.system.value)

        self.cli_binary = self.__resolve_cli_binary(folder)
        self.logger.info("Target sokketter-cli binary: %s", self.cli_binary)

        self.storage_path = storage_path or self.__get_default_storage_path()
        self.logger.info("sokketter storage path: %s", self.storage_path)

        self.assume_hardware = assume_hardware
        self.logger.info("Assume hardware ready: %s", self.assume_hardware)

        self.lan_password = lan_password
        if lan_password is None:
            self.logger.info("LAN device password: not provided via --lan-password.")

        self.results: list[tuple[str, TestStatus]] = []
        self.phase_results: dict[str, list[tuple[str, TestStatus]]] = {}
        self.current_phase: str = ""
        self.total_runtime_seconds: float = 0.0

        self.last_command: list[str] = []
        self.last_result: subprocess.CompletedProcess | None = None

        self.usb_inventory: list[dict[str, str]] = []
        self.lan_inventory: list[dict[str, str]] = []

    # ---------------------------------------------------------------------------------------------
    #
    # Supporting functions.
    #
    # ---------------------------------------------------------------------------------------------
    def __resolve_cli_binary(self, folder: str) -> str:
        """
        Validate the given folder and resolve the sokketter-cli executable inside it.
        """
        path = os.path.abspath(os.path.expanduser(folder))

        if os.path.isfile(path):
            return path

        if not os.path.isdir(path):
            raise FileNotFoundError(f"Provided folder does not exist: {path}")

        executable_name = (
            "sokketter-cli.exe" if self.system == System.WINDOWS else "sokketter-cli"
        )
        candidate = os.path.join(path, executable_name)

        if not os.path.isfile(candidate):
            raise FileNotFoundError(
                f"sokketter-cli binary was not found in folder: {path}"
            )

        return candidate

    def __get_default_storage_path(self) -> str:
        """
        Get the default sokketter storage path for the current platform.
        """
        if self.system == System.WINDOWS:
            program_data = os.environ.get("ProgramData", "C:\\ProgramData")
            return os.path.join(program_data, "sokketter")

        if self.system == System.MACOS:
            return "/Users/Shared/sokketter"

        if self.system == System.LINUX:
            return os.path.join(os.path.expanduser("~"), ".local", "share", "sokketter")

        raise EnvironmentError("Unsupported platform")

    def __clean_device_database(self) -> None:
        """
        Delete the device database (devices.json) to start every phase from a clean slate.
        """
        database_file = os.path.join(self.storage_path, "devices.json")

        if os.path.exists(database_file):
            os.remove(database_file)
            self.logger.info("Removed device database file: %s", database_file)
        else:
            self.logger.info("No device database file to remove: %s", database_file)

    def __build_environment(
        self, test_device_number: int | None, device_password: str | None = None
    ) -> dict[str, str]:
        """
        Build the subprocess environment for a CLI invocation.

        @attention test_device_number forces an artificial device bus via the
        LIBSOKKETTER_TEST_DEVICE_NUMBER variable; passing None leaves real devices enumerable.
        @attention device_password opts the fake devices into authentication by setting
        LIBSOKKETTER_TEST_DEVICE_PASSWORD (they then advertise PASSWORD_ONLY and validate against
        that value); it is meaningless for real devices and therefore only applied together with
        a forced device bus.
        @attention the update check is always skipped to keep the run deterministic and offline.
        """
        environment = os.environ.copy()
        environment["LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK"] = "1"

        if self.storage_path:
            environment["LIBSOKKETTER_TEST_STORAGE_PATH"] = self.storage_path
        else:
            environment.pop("LIBSOKKETTER_TEST_STORAGE_PATH", None)

        if test_device_number is not None:
            environment["LIBSOKKETTER_TEST_DEVICE_NUMBER"] = str(test_device_number)

            if device_password is not None:
                environment["LIBSOKKETTER_TEST_DEVICE_PASSWORD"] = device_password
            else:
                environment.pop("LIBSOKKETTER_TEST_DEVICE_PASSWORD", None)
        else:
            environment.pop("LIBSOKKETTER_TEST_DEVICE_NUMBER", None)
            environment.pop("LIBSOKKETTER_TEST_DEVICE_PASSWORD", None)

        return environment

    @staticmethod
    def __mask_passwords(tokens: list[str]) -> list[str]:
        """
        @brief redact the value of --password so a customer-supplied device password never lands
        in stdout or cli_tests.log (AGENTS.md: never log secrets); covers both the space-separated
        and the --password=<value> form CLI11 accepts, and keeps the command readable.
        """
        masked: list[str] = []
        previous = ""
        for token in tokens:
            if previous == "--password":
                masked.append("<redacted>")
            elif token.startswith("--password="):
                masked.append("--password=<redacted>")
            else:
                masked.append(token)
            previous = token
        return masked

    def __run_cli(
        self,
        arguments: list[str],
        test_device_number: int | None = 0,
        device_password: str | None = None,
    ) -> subprocess.CompletedProcess:
        """
        Run the sokketter-cli binary with the given arguments and capture its output.
        """
        command = [self.cli_binary] + arguments
        self.logger.info("Executing: %s", " ".join(self.__mask_passwords(command)))

        result = subprocess.run(
            command,
            check=False,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            env=self.__build_environment(test_device_number, device_password),
            timeout=120,
        )

        self.logger.info("Exit code: %d", result.returncode)

        self.last_command = arguments
        self.last_result = result

        return result

    @staticmethod
    def __expect_exit(
        result: subprocess.CompletedProcess, expected: int, context: str
    ) -> None:
        """
        Assert the documented exit-code contract (0 success, 1 any failure).
        """
        if result.returncode != expected:
            raise CaseFailure(
                f"{context}: expected exit code {expected}, received {result.returncode}"
            )

    @staticmethod
    def __expect_in(haystack: str, needle: str, context: str) -> None:
        """
        Assert that the given text appears in the captured output.
        """
        if needle not in haystack:
            raise CaseFailure(
                f"{context}: expected {needle!r} to be present in the output"
            )

    @staticmethod
    def __expect_not_in(haystack: str, needle: str, context: str) -> None:
        """
        Assert that the given text does not appear in the captured output.
        """
        if needle in haystack:
            raise CaseFailure(
                f"{context}: expected {needle!r} NOT to be present in the output"
            )

    @staticmethod
    def __expect_match(pattern: str, text: str, context: str) -> re.Match:
        """
        Assert that the given regular expression matches somewhere in the captured output.
        """
        match = re.search(pattern, text)
        if match is None:
            raise CaseFailure(
                f"{context}: expected pattern {pattern!r} to match the output"
            )

        return match

    @staticmethod
    def __parse_list_output(
        result: subprocess.CompletedProcess,
    ) -> list[dict[str, str]]:
        """
        Parse the numbered device lines printed by the list subcommand.
        """
        devices: list[dict[str, str]] = []

        for line in result.stdout.splitlines():
            match = DEVICE_LINE_REGEX.match(line.strip())
            if match is not None:
                devices.append(
                    {
                        "index": match.group("index"),
                        "type": match.group("type"),
                        "id": match.group("id"),
                        "address": match.group("address"),
                    }
                )

        return devices

    def __enumerate_devices(self) -> None:
        """
        Populate the USB and Ethernet inventories by enumerating real hardware.
        """
        usb_result = self.__run_cli(["list"], test_device_number=None)
        self.__expect_exit(usb_result, 0, "USB enumeration")
        self.usb_inventory = self.__parse_list_output(usb_result)

        lan_result = self.__run_cli(
            ["list", "--include-device-types", "ethernet"], test_device_number=None
        )
        self.__expect_exit(lan_result, 0, "Ethernet enumeration")
        self.lan_inventory = self.__parse_list_output(lan_result)

        self.logger.info(
            "Enumerated %d USB and %d Ethernet device(s).",
            len(self.usb_inventory),
            len(self.lan_inventory),
        )

    def __require_first_usb(self) -> dict[str, str]:
        """
        Return the first USB device from the inventory or block the calling case.
        """
        if not self.usb_inventory:
            raise CaseBlocked("no USB device is connected")

        return self.usb_inventory[0]

    def __require_first_lan(self) -> dict[str, str]:
        """
        Return the first Ethernet device from the inventory or block the calling case.
        """
        if not self.lan_inventory:
            raise CaseBlocked("no Ethernet device is connected")

        return self.lan_inventory[0]

    def __socket_count_of_first_usb(self) -> int:
        """
        Determine the socket count of the first USB device from its status output.
        """
        result = self.__run_cli(["power", "status", "-i", "1"], test_device_number=None)
        self.__expect_exit(result, 0, "socket count lookup")

        return len(re.findall(r"^\s+Socket \d+:", result.stdout, re.MULTILINE))

    @staticmethod
    def __count_occurrences(text: str, needle: str) -> int:
        """
        Count how many times the given line text occurs in the output.
        """
        return sum(1 for line in text.splitlines() if needle in line)

    def __read_device_database(self) -> list:
        """
        Read and parse devices.json from the storage path; return the parsed device list.
        """
        database_file = os.path.join(self.storage_path, "devices.json")

        if not os.path.exists(database_file):
            raise CaseFailure(f"device database file was not created: {database_file}")

        try:
            with open(file=database_file, mode="r", encoding="utf-8") as file:
                database = json.load(file)
        except json.JSONDecodeError as error:
            raise CaseFailure(f"device database file is not valid JSON: {error}") from error

        if not isinstance(database, list):
            raise CaseFailure(
                f"device database file does not contain a list: {database!r}"
            )

        return database

    def __prompt(self, message: str) -> None:
        """
        Ask the operator to confirm a hardware state change before continuing.
        """
        if self.assume_hardware:
            self.logger.info("Assuming hardware state; skipping prompt: %s", message)
            return

        try:
            input(f"\n{message}\nPress Enter when ready... ")
        except EOFError:
            self.logger.info(
                "No interactive terminal; continuing without confirmation."
            )

    def __manual_verdict(self, case_id: str, steps: str, expected: str) -> TestStatus:
        """
        Present the operator with the TESTING.md steps of a physical case and ask for a verdict.
        """
        self.logger.info("%s is a manual case; asking the operator.", case_id)
        print(f"\n--- {case_id} ---\nSteps: {steps}\nExpected: {expected}\n")

        while True:
            try:
                answer = (
                    input(f"Result for {case_id} ([P]ass / [F]ail / [S]kip)? ")
                    .strip()
                    .lower()
                )
            except EOFError:
                self.logger.info(
                    "No interactive terminal; recording %s as skipped.", case_id
                )
                return TestStatus.SKIPPED

            if answer in ("p", "pass"):
                return TestStatus.PASS
            if answer in ("f", "fail"):
                return TestStatus.FAIL
            if answer in ("s", "skip"):
                return TestStatus.SKIPPED

            print("Please answer P, F or S.")

    def __lan_password_or_block(self) -> str:
        """
        Return the EG-PMxx-LAN device password supplied via --lan-password, or ask the operator
        for it interactively; an empty/absent answer blocks the calling case (a password-authenticated
        device cannot be operated without one).
        """
        if self.lan_password:
            return self.lan_password

        try:
            entered = input("\nPassword of the EG-PMxx-LAN device: ").strip()
        except EOFError:
            entered = ""

        if not entered:
            raise CaseBlocked(
                "no LAN device password available (provide it with --lan-password)"
            )

        return entered

    def __lan_login(self, serial: str, password: str) -> subprocess.CompletedProcess:
        """
        Run the CLI login subcommand against the LAN device addressed by serial, restricted to the
        ethernet bus with -t, and assert it reported a successful authentication.
        """
        result = self.__run_cli(
            [
                "login",
                "-n",
                serial,
                "-t",
                "ethernet",
                "--authentication-type",
                "PASSWORD",
                "--password",
                password,
            ],
            test_device_number=None,
        )
        self.__expect_exit(result, 0, f"LAN login {serial}")
        self.__expect_in(result.stdout, "Authenticated successfully.", f"LAN login {serial}")
        return result

    @contextlib.contextmanager
    def __lan_logged_in(self, serial: str):
        """
        Log in to the LAN device for the duration of a case and log out afterwards, so the cases
        that follow still start without stored credentials. Blocks the case when no password is
        available.
        """
        self.__lan_login(serial, self.__lan_password_or_block())
        try:
            yield
        finally:
            self.__run_cli(
                ["logout", "-n", serial, "-t", "ethernet"], test_device_number=None
            )

    def __run_socket_cycle(
        self,
        serial: str,
        expected_socket_count: int,
        cli_type: str | None = None,
        login_password: str | None = None,
    ) -> list[str]:
        """
        Drive the addressed power strip fully through the CLI: switch all of its sockets off,
        then all on, then toggle each of its sockets 1..N individually. When cli_type is given
        (e.g. "ethernet" for an EG-PMxx-LAN device), every command is restricted to that device
        type via -t. When login_password is given, the device is first authenticated with the
        login subcommand so the library persists the credentials every subsequent power operation
        relies on. Returns the list of problems observed (empty when every operation matched the
        expectations).
        """
        problems: list[str] = []
        selection = ["-t", cli_type] if cli_type else []

        if login_password is not None:
            login = self.__run_cli(
                ["login", "-n", serial]
                + selection
                + ["--authentication-type", "PASSWORD", "--password", login_password],
                test_device_number=None,
            )
            if login.returncode != 0 or "Authenticated successfully." not in login.stdout:
                problems.append(
                    f"'login -n {serial}': exit {login.returncode}; "
                    f"stderr: {login.stderr!r}"
                )
                return problems

        status = self.__run_cli(
            ["power", "status", "-n", serial] + selection, test_device_number=None
        )
        if status.returncode != 0:
            problems.append(
                f"'power status -n {serial}' exited {status.returncode}; "
                f"stderr: {status.stderr!r}"
            )
            return problems

        socket_count = len(re.findall(r"^\s+Socket \d+:", status.stdout, re.MULTILINE))
        if socket_count != expected_socket_count:
            problems.append(
                f"expected {expected_socket_count} socket(s), 'power status' reported "
                f"{socket_count}"
            )

        off = self.__run_cli(
            ["power", "off", "-n", serial] + selection, test_device_number=None
        )
        turned_off = self.__count_occurrences(off.stdout, "turned off.")
        if off.returncode != 0 or turned_off != socket_count:
            problems.append(
                f"'power off -n {serial}': exit {off.returncode}, {turned_off} 'turned off.' "
                f"line(s) but {socket_count} socket(s); stderr: {off.stderr!r}"
            )

        on = self.__run_cli(
            ["power", "on", "-n", serial] + selection, test_device_number=None
        )
        turned_on = self.__count_occurrences(on.stdout, "turned on.")
        if on.returncode != 0 or turned_on != socket_count:
            problems.append(
                f"'power on -n {serial}': exit {on.returncode}, {turned_on} 'turned on.' "
                f"line(s) but {socket_count} socket(s); stderr: {on.stderr!r}"
            )

        for socket_index in range(1, socket_count + 1):
            toggle = self.__run_cli(
                ["power", "toggle", "-n", serial, "-s", str(socket_index)] + selection,
                test_device_number=None,
            )
            if toggle.returncode != 0 or self.__count_occurrences(
                toggle.stdout, "toggled."
            ) != 1:
                problems.append(
                    f"'power toggle -n {serial} -s {socket_index}': exit "
                    f"{toggle.returncode}; stdout: {toggle.stdout!r}; "
                    f"stderr: {toggle.stderr!r}"
                )

        return problems

    def __device_cycle_verdict(
        self, case_id: str, device: dict[str, str], problems: list[str]
    ) -> str:
        """
        After the automated socket cycle, ask the operator to confirm that the correct power
        strip was detected and physically operated, and that every off/on/toggle visibly worked.
        Returns "pass", "fail" or "skip" (non-interactive EOF is treated as "skip" so the case
        is never failed without operator feedback).
        """
        problem_report = (
            "\n".join(f"  - {problem}" for problem in problems)
            if problems
            else "  none"
        )

        print(
            f"\n--- {case_id} ---\n"
            f"Device under test: {device['type']} (id {device['id']})\n"
            "Operations just performed: ALL sockets off -> ALL sockets on -> individual "
            "toggle of every socket 1..N.\n"
            f"Automated operation problems:\n{problem_report}\n"
            f"\nDid the {device['type']} power strip physically react "
            "(off/on/toggle) and was it the correct strip detected and used?"
        )

        while True:
            try:
                answer = (
                    input(f"Result for {case_id} ([P]ass / [F]ail / [S]kip)? ")
                    .strip()
                    .lower()
                )
            except EOFError:
                self.logger.info(
                    "No interactive terminal; recording %s as skipped.", case_id
                )
                return "skip"

            if answer in ("p", "pass"):
                return "pass"
            if answer in ("f", "fail"):
                return "fail"
            if answer in ("s", "skip"):
                return "skip"

            print("Please answer P, F or S.")

    def __device_socket_cycle_case(
        self,
        case_id: str,
        device_type: str,
        expected_sockets: int,
        inventory: list[dict[str, str]] | None = None,
        cli_type: str | None = None,
        login_password: str | None = None,
    ) -> TestStatus:
        """
        Automate a device-specific TESTING.md case: locate the detected device of device_type in
        inventory (USB by default; pass lan_inventory plus the matching cli_type for a network
        device), address it by serial, switch all of its sockets off then on, toggle each of its
        sockets 1..N, and finally ask the operator to confirm that the correct power strip
        reacted and that every operation visibly worked. The case fails only after operator
        feedback (or is skipped when no feedback can be obtained). When login_password is given,
        the device is authenticated before the cycle (password-authenticated network devices need
        it for the power operations to succeed).
        """
        source = inventory if inventory is not None else self.usb_inventory
        devices = [device for device in source if device["type"] == device_type]
        if not devices:
            raise CaseBlocked(f"no {device_type} device is connected")

        device = devices[0]

        self.__prompt(
            f"{case_id}: watch the {device_type} device (id {device['id']}). The runner will "
            "now switch ALL of its sockets OFF, then ALL ON, then toggle each socket "
            "individually. Observe which power strip physically reacts."
        )

        problems = self.__run_socket_cycle(
            device["id"], expected_sockets, cli_type, login_password
        )
        verdict = self.__device_cycle_verdict(case_id, device, problems)

        if verdict == "fail":
            raise CaseFailure(
                "operator reported that the wrong power strip reacted or that an operation "
                f"visibly failed; automated problems: {problems or 'none'}"
            )
        if verdict == "skip":
            return TestStatus.SKIPPED
        if problems:
            raise CaseFailure(
                "operator confirmed the correct power strip, but the automated operations did "
                f"not all succeed: {problems}"
            )

        return TestStatus.PASS

    def __record(self, case_id: str, status: TestStatus, detail: str = "") -> None:
        """
        Store the result of one test case (both overall and in the current phase) and log it. The
        result is always reported with the TESTING.md emoji on the first line; any extra detail
        (e.g. the expected-vs-received block of a failure) follows on subsequent lines.
        """
        self.results.append((case_id, status))

        if self.current_phase:
            self.phase_results[self.current_phase].append((case_id, status))

        report_line = f"{case_id}: {STATUS_TO_CELL[status]}"
        if detail:
            report_line += f"\n{detail}"

        self.logger.info("%s", report_line)

    def __run_case(self, case_id: str, test_function) -> None:
        """
        Execute one test function and translate its outcome into a recorded status.
        """
        self.logger.info("%s", CASE_SEPARATOR)
        self.logger.info("Running test case %s.", case_id)

        try:
            returned_status = test_function()
            self.__record(case_id, returned_status or TestStatus.PASS)

        except CaseBlocked as error:
            self.__record(case_id, TestStatus.BLOCKED, f"reason: {error}")

        except CaseFailure as error:
            self.__record(case_id, TestStatus.FAIL, self.__failure_detail(str(error)))

        except Exception as error:  # pylint: disable=broad-except  # noqa: BLE001
            # A case crash must not abort the suite; BaseException subclasses
            # (KeyboardInterrupt, SystemExit) are intentionally not caught.
            self.__record(case_id, TestStatus.FAIL, f"unexpected error: {error}")

    def __failure_detail(self, assertion_message: str) -> str:
        """
        Build the expected-vs-received block of a failed case: the expected condition on one line,
        then the received command, exit code, stdout and stderr of the most recent CLI invocation
        on the following line.
        """
        detail = f"expected: {assertion_message}"

        if self.last_result is not None:
            detail += (
                f"\nreceived: {self.cli_binary} {' '.join(self.__mask_passwords(self.last_command))}"
                f"\n  exit code: {self.last_result.returncode}"
                f"\n  stdout:\n{self.last_result.stdout}"
                f"  stderr:\n{self.last_result.stderr}"
            )

        return detail

    # ---------------------------------------------------------------------------------------------
    #
    # No-hardware test functions (CLI-PRS-*). One function per test case from TESTING.md.
    #
    # ---------------------------------------------------------------------------------------------
    def test_cli_prs_01(self) -> None:
        """
        @brief CLI-PRS-01: no args. Exit 1; stderr "A subcommand is required".
        """
        result = self.__run_cli([])
        self.__expect_exit(result, 1, "no args")
        self.__expect_in(result.stderr, "A subcommand is required", "no args")

    def test_cli_prs_02(self) -> None:
        """
        @brief CLI-PRS-02: --help / -h. Exit 0; prints the descriptive help text.
        """
        for flag in ("--help", "-h"):
            result = self.__run_cli([flag])
            self.__expect_exit(result, 0, f"{flag} help")
            self.__expect_in(result.stdout, "sokketter-cli", f"{flag} help")

    def test_cli_prs_03(self) -> None:
        """
        @brief CLI-PRS-03: --version / -v. Exit 0; prints "sokketter-cli version ...".
        """
        for flag in ("--version", "-v"):
            result = self.__run_cli([flag])
            self.__expect_exit(result, 0, f"{flag} version")
            self.__expect_in(result.stdout, "sokketter-cli version", f"{flag} version")

    def test_cli_prs_04(self) -> None:
        """
        @brief CLI-PRS-04: list with no devices. Exit 0; stdout listing header then
        "No devices found." (message, not exit code, marks the empty bus).
        """
        result = self.__run_cli(["list"])
        self.__expect_exit(result, 0, "list no devices")
        self.__expect_in(result.stdout, "Listing available devices", "list no devices")
        self.__expect_in(result.stdout, "No devices found.", "list no devices")

    def test_cli_prs_05(self) -> None:
        """
        @brief CLI-PRS-05: "list power" and "power list". Both exit 1, but with different errors:
        "list power" reports an unexpected argument (list is a leaf), while "power list" reports
        "A subcommand is required" (power is itself a command group needing a status/on/off/toggle
        sub-subcommand).
        """
        result = self.__run_cli(["list", "power"])
        self.__expect_exit(result, 1, "list power")
        self.__expect_in(
            result.stderr, "The following argument was not expected", "list power"
        )

        result = self.__run_cli(["power", "list"])
        self.__expect_exit(result, 1, "power list")
        self.__expect_in(result.stderr, "A subcommand is required", "power list")

    def test_cli_prs_06(self) -> None:
        """
        @brief CLI-PRS-06: "power status -i 1 -n <serial>". Exit 1; the two device options exclude.
        """
        result = self.__run_cli(["power", "status", "-i", "1", "-n", "TEST-SERIAL"])
        self.__expect_exit(result, 1, "index excludes serial")
        self.__expect_in(
            result.stderr,
            "--device-at-index excludes --device-with-serial",
            "index excludes serial",
        )

    def test_cli_prs_07(self) -> None:
        """
        @brief CLI-PRS-07: "power status" without device flag. Exit 1; option group required.
        """
        result = self.__run_cli(["power", "status"])
        self.__expect_exit(result, 1, "power status without flags")
        self.__expect_in(
            result.stderr,
            "[Option Group: --device-at-index or --device-with-serial] is required.",
            "power status without flags",
        )

    def test_cli_prs_08(self) -> None:
        """
        @brief CLI-PRS-08: "power status -n <missing>". Exit 1; no device for that serial.
        """
        result = self.__run_cli(["power", "status", "-n", "MISSING-SERIAL"])
        self.__expect_exit(result, 1, "missing serial")
        self.__expect_in(
            result.stderr,
            'No device was found for serial "MISSING-SERIAL".',
            "missing serial",
        )

    def test_cli_prs_09(self) -> None:
        """
        @brief CLI-PRS-09: "power on/status/off/toggle --help". Exit 0; help takes precedence.
        """
        for action in ("on", "status", "off", "toggle"):
            result = self.__run_cli(["power", action, "--help"])
            self.__expect_exit(result, 0, f"power {action} --help")
            if not result.stdout.strip():
                raise CaseFailure(f"power {action} --help: help output is empty")

    def test_cli_prs_10(self) -> None:
        """
        @brief CLI-PRS-10: Windows-style /help, mixed case LIST, underscore aliases parse the
        same as their canonical forms.
        """
        result = self.__run_cli(["/help"])
        self.__expect_exit(result, 0, "windows-style /help")

        result = self.__run_cli(["LIST"])
        self.__expect_exit(result, 0, "mixed case LIST")
        self.__expect_in(result.stdout, "Listing available devices", "mixed case LIST")

        result = self.__run_cli(["power", "status", "--device_at_index", "1"])
        self.__expect_exit(result, 1, "underscore option alias")
        self.__expect_in(result.stderr, "is out of range", "underscore option alias")

    def test_cli_prs_11(self) -> None:
        """
        @brief CLI-PRS-11: "list --include-device-types ethernet". Exit 0; filter accepted.
        """
        result = self.__run_cli(["list", "--include-device-types", "ethernet"])
        self.__expect_exit(result, 0, "ethernet include filter")
        self.__expect_in(
            result.stdout, "Listing available devices", "ethernet include filter"
        )

    def test_cli_prs_12(self) -> None:
        """
        @brief CLI-PRS-12: "list --include-device-types lan". Exit 0; alias of ethernet.
        """
        result = self.__run_cli(["list", "--include-device-types", "lan"])
        self.__expect_exit(result, 0, "lan alias filter")
        self.__expect_in(result.stdout, "Listing available devices", "lan alias filter")

    def test_cli_prs_13(self) -> None:
        """
        @brief CLI-PRS-13: "power status -i 0". Exit 1; index 0 is out of range.
        """
        result = self.__run_cli(["power", "status", "-i", "0"])
        self.__expect_exit(result, 1, "index 0")
        self.__expect_in(
            result.stderr,
            "Device index 0 is out of range (valid range starts from 1).",
            "index 0",
        )

    def test_cli_prs_14(self) -> None:
        """
        @brief CLI-PRS-14: "power status -i 1 -t garbage". Exit 1; unknown device type error,
        and no update-notification line (validation runs before the update check).
        """
        result = self.__run_cli(["power", "status", "-i", "1", "-t", "garbage"])
        self.__expect_exit(result, 1, "unknown device type")
        self.__expect_in(
            result.stderr,
            "Unknown device type: garbage. Available types are: USB, ETHERNET, LAN.",
            "unknown device type",
        )
        self.__expect_not_in(
            result.stderr + result.stdout,
            "A new sokketter version",
            "unknown device type",
        )

    def test_cli_prs_15(self) -> None:
        """
        @brief CLI-PRS-15: "list --include-device-types ,usb" (and trailing comma). Exit 1;
        empty device type token error.
        """
        for value in (",usb", "usb,"):
            result = self.__run_cli(["list", "--include-device-types", value])
            self.__expect_exit(result, 1, f"empty device type token {value!r}")
            self.__expect_in(
                result.stderr,
                "Empty device type in --include-device-types.",
                f"empty device type token {value!r}",
            )

    def test_cli_prs_16(self) -> None:
        """
        @brief CLI-PRS-16: 'list --include-device-types " "'. Exit 1; whitespace-only token.
        """
        result = self.__run_cli(["list", "--include-device-types", " "])
        self.__expect_exit(result, 1, "whitespace device type")
        self.__expect_in(
            result.stderr,
            "Empty device type in --include-device-types.",
            "whitespace device type",
        )

    def test_cli_prs_17(self) -> None:
        """
        @brief CLI-PRS-17: "list --include-device-types=usb". Exit 0; = form accepted.
        """
        result = self.__run_cli(["list", "--include-device-types=usb"])
        self.__expect_exit(result, 0, "equals form filter")
        self.__expect_in(
            result.stdout, "Listing available devices", "equals form filter"
        )

    def test_cli_prs_18(self) -> None:
        """
        @brief CLI-PRS-18: "power status -i 1" with no devices. Exit 1; no devices available.
        """
        result = self.__run_cli(["power", "status", "-i", "1"])
        self.__expect_exit(result, 1, "index with no devices")
        self.__expect_in(
            result.stderr,
            "Device index 1 is out of range (no devices are available).",
            "index with no devices",
        )

    def test_cli_prs_19(self) -> None:
        """
        @brief CLI-PRS-19: SIZE_MAX parses and is out of range; SIZE_MAX + 1 is a conversion
        error. Both exit 1.
        """
        size_max_result = self.__run_cli(
            ["power", "status", "-i", "18446744073709551615"]
        )
        self.__expect_exit(size_max_result, 1, "SIZE_MAX index")
        self.__expect_in(size_max_result.stderr, "out of range", "SIZE_MAX index")

        overflow_result = self.__run_cli(
            ["power", "status", "-i", "18446744073709551616"]
        )
        self.__expect_exit(overflow_result, 1, "SIZE_MAX + 1 index")
        self.__expect_in(
            overflow_result.stderr, "18446744073709551616", "SIZE_MAX + 1 index"
        )

    def test_cli_prs_20(self) -> None:
        """
        @brief CLI-PRS-20: "list list" / "power status status". Exit 1; unexpected argument.
        """
        for arguments in (["list", "list"], ["power", "status", "status"]):
            result = self.__run_cli(arguments)
            self.__expect_exit(result, 1, " ".join(arguments))
            self.__expect_in(
                result.stderr,
                "The following argument was not expected",
                " ".join(arguments),
            )

    def test_cli_prs_21(self) -> None:
        """
        @brief CLI-PRS-21: "login" / "logout" with no device flag. Exit 1; the device option group
        is required on both authentication subcommands.
        """
        for arguments in (
            ["login", "--authentication-type", "PASSWORD", "--password", "x"],
            ["logout"],
        ):
            result = self.__run_cli(arguments)
            self.__expect_exit(result, 1, " ".join(arguments))
            self.__expect_in(
                result.stderr,
                "[Option Group: --device-at-index or --device-with-serial] is required.",
                " ".join(arguments),
            )

    def test_cli_prs_22(self) -> None:
        """
        @brief CLI-PRS-22: "login -i 1 --password x" (no --authentication-type). Exit 1; the
        authentication type is required and the password alone is not enough.
        """
        result = self.__run_cli(["login", "-i", "1", "--password", "secret"])
        self.__expect_exit(result, 1, "login without authentication type")
        self.__expect_in(
            result.stderr,
            "The --authentication-type option is required for the login subcommand.",
            "login without authentication type",
        )

    def test_cli_prs_23(self) -> None:
        """
        @brief CLI-PRS-23: "login -i 1 --authentication-type certificate --password x". Exit 1;
        unknown authentication type.
        """
        result = self.__run_cli(
            ["login", "-i", "1", "--authentication-type", "certificate", "--password", "secret"]
        )
        self.__expect_exit(result, 1, "unknown authentication type")
        self.__expect_in(
            result.stderr,
            "Unknown authentication type: certificate. Available types are: PASSWORD.",
            "unknown authentication type",
        )

    def test_cli_prs_24(self) -> None:
        """
        @brief CLI-PRS-24: "login -i 1 --authentication-type PASSWORD" (no --password). Exit 1;
        the PASSWORD type needs a password.
        """
        result = self.__run_cli(["login", "-i", "1", "--authentication-type", "PASSWORD"])
        self.__expect_exit(result, 1, "PASSWORD type without password")
        self.__expect_in(
            result.stderr,
            "The --password option is required for the PASSWORD authentication type.",
            "PASSWORD type without password",
        )

    def test_cli_prs_25(self) -> None:
        """
        @brief CLI-PRS-25: "login --help" / "logout --help". Exit 0; help takes precedence and
        prints non-empty text.
        """
        for subcommand in ("login", "logout"):
            result = self.__run_cli([subcommand, "--help"])
            self.__expect_exit(result, 0, f"{subcommand} --help")
            if not result.stdout.strip():
                raise CaseFailure(f"{subcommand} --help: help output is empty")

    def test_cli_prs_26(self) -> None:
        """
        @brief CLI-PRS-26: "logout -i 1 --password x". Exit 1; logout has no authentication
        options, so --password is rejected as unexpected.
        """
        result = self.__run_cli(["logout", "-i", "1", "--password", "secret"])
        self.__expect_exit(result, 1, "logout rejects --password")
        self.__expect_in(
            result.stderr, "--password", "logout rejects --password"
        )

    def test_cli_prs_27(self) -> None:
        """
        @brief CLI-PRS-27: mixed-case LOGIN plus underscored/spelling-variant option aliases parse
        identically to the canonical forms (reach the same validation error).
        """
        result = self.__run_cli(
            ["LOGIN", "--device_at_index", "1", "--authentication_type", "certificate"]
        )
        self.__expect_exit(result, 1, "mixed-case LOGIN with underscore aliases")
        self.__expect_in(
            result.stderr,
            "Unknown authentication type: certificate.",
            "mixed-case LOGIN with underscore aliases",
        )

    def test_cli_prs_28(self) -> None:
        """
        @brief CLI-PRS-28: logout on a fake device that advertises PASSWORD_ONLY but stores no
        credentials. Exit 1; logout reports the no-op as a failure.
        """
        result = self.__run_cli(
            ["logout", "-i", "1"], test_device_number=1, device_password="lan-password"
        )
        self.__expect_exit(result, 1, "logout without stored credentials")
        self.__expect_in(
            result.stderr, "No credentials are stored for this device.", "logout no-op"
        )

    def run_no_hardware_phase(self) -> None:
        """
        Run the whole no-hardware (parsing) phase.
        """
        self.logger.info("Starting the no-hardware (parsing) phase.")

        self.current_phase = "parsing"
        self.phase_results["parsing"] = []

        self.__prompt(
            "PHASE 1: make sure ALL supported power-strip hardware is disconnected "
            "from this machine."
        )

        self.__clean_device_database()

        for case_id, test_function in [
            ("CLI-PRS-01", self.test_cli_prs_01),
            ("CLI-PRS-02", self.test_cli_prs_02),
            ("CLI-PRS-03", self.test_cli_prs_03),
            ("CLI-PRS-04", self.test_cli_prs_04),
            ("CLI-PRS-05", self.test_cli_prs_05),
            ("CLI-PRS-06", self.test_cli_prs_06),
            ("CLI-PRS-07", self.test_cli_prs_07),
            ("CLI-PRS-08", self.test_cli_prs_08),
            ("CLI-PRS-09", self.test_cli_prs_09),
            ("CLI-PRS-10", self.test_cli_prs_10),
            ("CLI-PRS-11", self.test_cli_prs_11),
            ("CLI-PRS-12", self.test_cli_prs_12),
            ("CLI-PRS-13", self.test_cli_prs_13),
            ("CLI-PRS-14", self.test_cli_prs_14),
            ("CLI-PRS-15", self.test_cli_prs_15),
            ("CLI-PRS-16", self.test_cli_prs_16),
            ("CLI-PRS-17", self.test_cli_prs_17),
            ("CLI-PRS-18", self.test_cli_prs_18),
            ("CLI-PRS-19", self.test_cli_prs_19),
            ("CLI-PRS-20", self.test_cli_prs_20),
            ("CLI-PRS-21", self.test_cli_prs_21),
            ("CLI-PRS-22", self.test_cli_prs_22),
            ("CLI-PRS-23", self.test_cli_prs_23),
            ("CLI-PRS-24", self.test_cli_prs_24),
            ("CLI-PRS-25", self.test_cli_prs_25),
            ("CLI-PRS-26", self.test_cli_prs_26),
            ("CLI-PRS-27", self.test_cli_prs_27),
            ("CLI-PRS-28", self.test_cli_prs_28),
        ]:
            self.__run_case(case_id, test_function)

        self.__print_phase_stats("Phase 1 (parsing)", self.phase_results["parsing"])

        self.logger.info("No-hardware phase completed.")

    # ---------------------------------------------------------------------------------------------
    #
    # Hardware test functions (CLI-HW-*). One function per test case from TESTING.md.
    #
    # ---------------------------------------------------------------------------------------------
    def test_cli_hw_01(self) -> None:
        """
        @brief CLI-HW-01: "list" with N devices. Exit 0; numbered device list printed.
        """
        result = self.__run_cli(["list"], test_device_number=None)
        self.__expect_exit(result, 0, "list devices")

        if not self.usb_inventory:
            raise CaseBlocked("no USB device is connected")

        if len(self.usb_inventory) < 1:
            raise CaseFailure("list did not print any numbered device line")

    def test_cli_hw_02(self) -> None:
        """
        @brief CLI-HW-02: "power status -i 1 -s 1". Exit 0; device + socket 1 status printed.
        """
        self.__require_first_usb()
        result = self.__run_cli(
            ["power", "status", "-i", "1", "-s", "1"], test_device_number=None
        )
        self.__expect_exit(result, 0, "status by index")
        self.__expect_in(result.stdout, "Socket 1:", "status by index")

    def test_cli_hw_03(self) -> None:
        """
        @brief CLI-HW-03: "power status -n <serial> -s 1". Exit 0; same output by serial.
        """
        device = self.__require_first_usb()
        result = self.__run_cli(
            ["power", "status", "-n", device["id"], "-s", "1"], test_device_number=None
        )
        self.__expect_exit(result, 0, "status by serial")
        self.__expect_in(result.stdout, "Socket 1:", "status by serial")

    def test_cli_hw_04(self) -> None:
        """
        @brief CLI-HW-04: "power on -i 1" without --sockets. Exit 0; all sockets turned on.
        """
        self.__require_first_usb()
        expected_sockets = self.__socket_count_of_first_usb()
        result = self.__run_cli(["power", "on", "-i", "1"], test_device_number=None)
        self.__expect_exit(result, 0, "power on all sockets")

        turned_on = self.__count_occurrences(result.stdout, "turned on.")
        if turned_on != expected_sockets:
            raise CaseFailure(
                f"expected {expected_sockets} 'turned on.' lines, got {turned_on}: "
                f"{result.stdout!r}"
            )

    def test_cli_hw_05(self) -> None:
        """
        @brief CLI-HW-05: "power on -i 1 -s 1". Exit 0; only socket 1 turned on.
        """
        self.__require_first_usb()
        result = self.__run_cli(
            ["power", "on", "-i", "1", "-s", "1"], test_device_number=None
        )
        self.__expect_exit(result, 0, "power on socket 1")

        if self.__count_occurrences(result.stdout, "turned on.") != 1:
            raise CaseFailure(
                f"expected exactly one 'turned on.' line, got: {result.stdout!r}"
            )

    def test_cli_hw_06(self) -> None:
        """
        @brief CLI-HW-06: "power off -i 1 -s 1 2". Exit 0; sockets 1 and 2 turned off.
        """
        self.__require_first_usb()
        if self.__socket_count_of_first_usb() < 2:
            raise CaseBlocked("first USB device has fewer than 2 sockets")

        result = self.__run_cli(
            ["power", "off", "-i", "1", "-s", "1", "2"], test_device_number=None
        )
        self.__expect_exit(result, 0, "power off sockets 1 and 2")

        if self.__count_occurrences(result.stdout, "turned off.") != 2:
            raise CaseFailure(
                f"expected two 'turned off.' lines, got: {result.stdout!r}"
            )

    def test_cli_hw_07(self) -> None:
        """
        @brief CLI-HW-07: "power toggle -i 1 -s 1" twice. Exit 0; socket back to original state.
        """
        self.__require_first_usb()

        before = self.__run_cli(
            ["power", "status", "-i", "1", "-s", "1"], test_device_number=None
        )
        self.__expect_exit(before, 0, "toggle before")
        before_line = self.__expect_match(
            r"Socket 1: .*status: (on|off)", before.stdout, "toggle"
        )

        for _ in range(2):
            toggle = self.__run_cli(
                ["power", "toggle", "-i", "1", "-s", "1"], test_device_number=None
            )
            self.__expect_exit(toggle, 0, "toggle run")
            self.__expect_in(toggle.stdout, "toggled.", "toggle run")

        after = self.__run_cli(
            ["power", "status", "-i", "1", "-s", "1"], test_device_number=None
        )
        self.__expect_exit(after, 0, "toggle after")
        after_line = self.__expect_match(
            r"Socket 1: .*status: (on|off)", after.stdout, "toggle"
        )

        if before_line.group(0) != after_line.group(0):
            raise CaseFailure(
                f"socket state changed after two toggles: {before_line.group(0)!r} -> "
                f"{after_line.group(0)!r}"
            )

    def test_cli_hw_08(self) -> None:
        """
        @brief CLI-HW-08: "power status -i 1 -s 0" and "-s 99". Exit 1; socket out of range.
        """
        self.__require_first_usb()

        for socket_index in ("0", "99"):
            result = self.__run_cli(
                ["power", "status", "-i", "1", "-s", socket_index],
                test_device_number=None,
            )
            self.__expect_exit(result, 1, f"socket index {socket_index}")
            self.__expect_match(
                r"Socket index \d+ is out of range \(valid range: 1-\d+\)\.",
                result.stderr,
                f"socket index {socket_index}",
            )

    def test_cli_hw_09(self) -> None:
        """
        @brief CLI-HW-09: "power status -i 1 -t usb". Exit 0; index resolves under USB selection.
        """
        self.__require_first_usb()
        result = self.__run_cli(
            ["power", "status", "-i", "1", "-t", "usb"], test_device_number=None
        )
        self.__expect_exit(result, 0, "index under usb selection")
        self.__expect_in(result.stdout, "Socket 1:", "index under usb selection")

    def test_cli_hw_10(self) -> None:
        """
        @brief CLI-HW-10: "power status -i 1 -t ethernet" with a real Ethernet device online.
        Exit 0; the real Ethernet device stays addressable by index under an Ethernet selection.
        The device is logged in first, as reading its sockets needs a stored password.
        """
        device = self.__require_first_lan()
        with self.__lan_logged_in(device["id"]):
            result = self.__run_cli(
                ["power", "status", "-i", "1", "-t", "ethernet"], test_device_number=None
            )
            self.__expect_exit(result, 0, "index under ethernet selection")
            self.__expect_in(result.stdout, "Socket 1:", "index under ethernet selection")

    def test_cli_hw_11(self) -> None:
        """
        @brief CLI-HW-11: "power status -n <real Ethernet serial> -t ethernet". Exit 0; the real
        Ethernet device stays addressable by serial under an Ethernet selection. The device is
        logged in first, as reading its sockets needs a stored password.
        """
        device = self.__require_first_lan()
        with self.__lan_logged_in(device["id"]):
            result = self.__run_cli(
                ["power", "status", "-n", device["id"], "-t", "ethernet"],
                test_device_number=None,
            )
            self.__expect_exit(result, 0, "serial under ethernet selection")
            self.__expect_in(result.stdout, "Socket 1:", "serial under ethernet selection")

    def test_cli_hw_12(self) -> None:
        """
        @brief CLI-HW-12: "power status -n <real USB serial> -t ethernet". Exit 1; a serial
        outside the selection is reported as not found.
        """
        device = self.__require_first_usb()
        result = self.__run_cli(
            ["power", "status", "-n", device["id"], "-t", "ethernet"],
            test_device_number=None,
        )
        self.__expect_exit(result, 1, "USB serial under ethernet selection")
        self.__expect_in(
            result.stderr,
            f'No device was found for serial "{device["id"]}".',
            "USB serial under ethernet selection",
        )

    def test_cli_hw_13(self) -> None:
        """
        @brief CLI-HW-13: last valid socket index exits 0; one past it exits 1 with the range
        named in the message.
        """
        self.__require_first_usb()
        socket_count = self.__socket_count_of_first_usb()

        inside = self.__run_cli(
            ["power", "status", "-i", "1", "-s", str(socket_count)],
            test_device_number=None,
        )
        self.__expect_exit(inside, 0, f"socket index {socket_count}")

        outside = self.__run_cli(
            ["power", "status", "-i", "1", "-s", str(socket_count + 1)],
            test_device_number=None,
        )
        self.__expect_exit(outside, 1, f"socket index {socket_count + 1}")
        self.__expect_in(
            outside.stderr,
            f"valid range: 1-{socket_count}",
            f"socket index {socket_count + 1}",
        )

    def test_cli_hw_14(self) -> None:
        """
        @brief CLI-HW-14: "-i N" exits 0 while "-i N+1" exits 1 naming the valid range.
        """
        if not self.usb_inventory:
            raise CaseBlocked("no USB device is connected")

        device_count = len(self.usb_inventory)

        inside = self.__run_cli(
            ["power", "status", "-i", str(device_count)], test_device_number=None
        )
        self.__expect_exit(inside, 0, f"device index {device_count}")

        outside = self.__run_cli(
            ["power", "status", "-i", str(device_count + 1)], test_device_number=None
        )
        self.__expect_exit(outside, 1, f"device index {device_count + 1}")
        self.__expect_in(
            outside.stderr,
            f"valid range: 1-{device_count}",
            f"device index {device_count + 1}",
        )

    def test_cli_hw_15(self) -> None:
        """
        @brief CLI-HW-15: "power off -i 1 -s 2 1" and "-s 1 1 2 2". Exit 0; sockets reported in
        sorted order and repeated indices applied once.
        """
        self.__require_first_usb()
        if self.__socket_count_of_first_usb() < 2:
            raise CaseBlocked("first USB device has fewer than 2 sockets")

        for socket_arguments in (["-s", "2", "1"], ["-s", "1", "1", "2", "2"]):
            result = self.__run_cli(
                ["power", "off", "-i", "1"] + socket_arguments, test_device_number=None
            )
            self.__expect_exit(result, 0, "power off socket order")

            lines = [
                line for line in result.stdout.splitlines() if "turned off." in line
            ]
            if len(lines) != 2:
                raise CaseFailure(
                    f"expected exactly two 'turned off.' lines, got {lines!r}"
                )
            if "Socket 1:" not in lines[0] or "Socket 2:" not in lines[1]:
                raise CaseFailure(
                    f"sockets were not reported in sorted order: {lines!r}"
                )

    def test_cli_hw_16(self) -> None:
        """
        @brief CLI-HW-16: a connected device is appended to devices.json with
        type/id/name/description/auth/sockets fields.
        """
        if not self.usb_inventory and not self.lan_inventory:
            raise CaseBlocked("no device is connected to be persisted")

        database = self.__read_device_database()
        if not database:
            raise CaseFailure("device database is empty although hardware is connected")

        required_keys = {
            "type",
            "id",
            "name",
            "description",
            "authentication-type",
            "sockets",
        }

        for device in database:
            missing = required_keys - set(device.keys())
            if missing:
                raise CaseFailure(f"device entry is missing keys {missing}: {device!r}")
            if not isinstance(device["sockets"], list):
                raise CaseFailure(f"device sockets field is not a list: {device!r}")

    def test_cli_hw_17(self) -> None:
        """
        @brief CLI-HW-17: corrupt devices.json. The CLI runs the command, warns that the file could
        not be read and leaves it unchanged instead of crashing or replacing it.
        """
        database_file = os.path.join(self.storage_path, "devices.json")

        backup_file = database_file + ".bak"
        if os.path.exists(database_file):
            with open(file=database_file, mode="rb") as source:
                content = source.read()
            with open(file=backup_file, mode="wb") as target:
                target.write(content)

        with open(file=database_file, mode="w", encoding="utf-8") as file:
            file.write("{corrupted device database!!!")

        try:
            result = self.__run_cli(["list"], test_device_number=None)
            self.__expect_exit(result, 0, "corrupted database startup")
            self.__expect_in(
                result.stderr,
                "could not be read, so it was left unchanged",
                "corrupted database startup",
            )
            with open(file=database_file, mode="r", encoding="utf-8") as file:
                if file.read() != "{corrupted device database!!!":
                    raise AssertionError("corrupted database startup: the file was changed")
        finally:
            if os.path.exists(backup_file):
                os.replace(backup_file, database_file)
            elif os.path.exists(database_file):
                os.remove(database_file)

    def test_cli_hw_18(self) -> TestStatus:
        """
        @brief CLI-HW-18: Gembird SIS-PM: the detected device is driven automatically (all 4
        sockets off, all on, each of the 4 sockets toggled individually) and the operator
        confirms the correct strip physically reacted.
        """
        return self.__device_socket_cycle_case("CLI-HW-18", "Gembird SIS-PM", 4)

    def test_cli_hw_19(self) -> TestStatus:
        """
        @brief CLI-HW-19: Gembird MSIS-PM: the detected device is driven automatically (its
        single socket off, on, toggled) and the operator confirms the correct strip physically
        reacted.
        """
        return self.__device_socket_cycle_case("CLI-HW-19", "Gembird MSIS-PM", 1)

    def test_cli_hw_20(self) -> TestStatus:
        """
        @brief CLI-HW-20: Gembird MSIS-PM (2): the detected second MSIS-PM is driven
        automatically (its single socket off, on, toggled) and the operator confirms the correct
        strip physically reacted.
        """
        return self.__device_socket_cycle_case("CLI-HW-20", "Gembird MSIS-PM (2)", 1)

    def test_cli_hw_21(self) -> TestStatus:
        """
        @brief CLI-HW-21: Energenie EG-PMS: the detected device is driven automatically (all 4
        sockets off, all on, each of the 4 sockets toggled individually) and the operator
        confirms the correct strip physically reacted.
        """
        return self.__device_socket_cycle_case("CLI-HW-21", "Energenie EG-PMS", 4)

    def test_cli_hw_22(self) -> TestStatus:
        """
        @brief CLI-HW-22: Energenie EG-PMS2: the detected device is driven automatically (all 4
        sockets off, all on, each of the 4 sockets toggled individually) and the operator
        confirms the correct strip physically reacted.
        """
        return self.__device_socket_cycle_case("CLI-HW-22", "Energenie EG-PMS2", 4)

    def test_cli_hw_23(self) -> TestStatus:
        """
        @brief CLI-HW-23: Energenie EG-PMxx-LAN: the detected LAN device is addressed by serial,
        then driven automatically (all 4 sockets off, all on, each of the 4 sockets toggled
        individually with status read-back under an ethernet selection) and the operator confirms
        the correct strip physically reacted. The device is first authenticated with the login
        subcommand so the power operations use the stored credentials; a password-authenticated
        device cannot be operated at all without a password, so the case is blocked when none was
        supplied via --lan-password and none is entered interactively.
        """
        return self.__device_socket_cycle_case(
            "CLI-HW-23",
            LAN_TYPE,
            4,
            inventory=self.lan_inventory,
            cli_type="ethernet",
            login_password=self.__lan_password_or_block(),
        )

    def test_cli_hw_24(self) -> TestStatus:
        """
        @brief CLI-HW-24: Linux, any USB device: run without udev rules, then with them.
        Not applicable on Windows/macOS.
        """
        if self.system != System.LINUX:
            raise CaseBlocked("udev rules case does not apply on this platform")

        if not self.usb_inventory:
            raise CaseBlocked("no USB device is connected")

        return self.__manual_verdict(
            "CLI-HW-24",
            "On Linux, run without the udev rules installed, then install them and run again.",
            "Without rules: access denied / enumeration fails; with rules: works.",
        )

    def test_cli_hw_25(self) -> None:
        """
        @brief CLI-HW-25: EG-PMxx-LAN login with a wrong password. Exit 1; stderr
        "Authentication failed: the device did not accept the password."; the wrong password is never
        persisted to devices.json.
        """
        device = self.__require_first_lan()
        password = self.__lan_password_or_block()

        result = self.__run_cli(
            [
                "login",
                "-n",
                device["id"],
                "-t",
                "ethernet",
                "--authentication-type",
                "PASSWORD",
                "--password",
                password + "-definitely-wrong",
            ],
            test_device_number=None,
        )
        self.__expect_exit(result, 1, "LAN wrong password login")
        self.__expect_in(
            result.stderr,
            "Authentication failed: the device did not accept the password.",
            "LAN wrong password login",
        )

        database = self.__read_device_database()
        if any(password + "-definitely-wrong" in json.dumps(entry) for entry in database):
            raise CaseFailure(
                "the rejected wrong password was persisted to devices.json"
            )

    def test_cli_hw_26(self) -> None:
        """
        @brief CLI-HW-26: EG-PMxx-LAN login with the correct password. Exit 0; stdout
        "Authenticated successfully."; the password is persisted in devices.json.
        """
        device = self.__require_first_lan()
        password = self.__lan_password_or_block()

        self.__lan_login(device["id"], password)

        database = self.__read_device_database()
        stored = [entry for entry in database if entry.get("id") == device["id"]]
        if not stored:
            raise CaseFailure(
                f"the LAN device {device['id']} is missing from devices.json after login"
            )
        if not any(
            entry.get("authentication-password") == password for entry in stored
        ):
            raise CaseFailure(
                f"the authenticated password of LAN device {device['id']} was not persisted "
                "in devices.json"
            )

    def test_cli_hw_27(self) -> None:
        """
        @brief CLI-HW-27: login/logout on a USB device (no authentication mechanism). Exit 1;
        login reports the authentication-mechanism mismatch, logout reports that the device does
        not require authentication.
        """
        device = self.__require_first_usb()

        for subcommand in ("login", "logout"):
            arguments = [subcommand, "-n", device["id"]]
            if subcommand == "login":
                arguments += ["--authentication-type", "PASSWORD", "--password", "anything"]

            result = self.__run_cli(arguments, test_device_number=None)
            self.__expect_exit(result, 1, f"{subcommand} on unauthenticated USB device")
            self.__expect_in(
                result.stderr,
                "The device's authentication mechanism (None) does not match "
                "--authentication-type PASSWORD."
                if subcommand == "login"
                else "Device does not require authentication.",
                f"{subcommand} on unauthenticated USB device",
            )

    def test_cli_hw_28(self) -> None:
        """
        @brief CLI-HW-28: EG-PMxx-LAN credential persistence across CLI invocations: after a
        successful login, a power operation succeeds using the stored credentials; after logout,
        the same operation fails again. Exit codes 0/1 in that order.
        """
        device = self.__require_first_lan()
        password = self.__lan_password_or_block()

        self.__lan_login(device["id"], password)

        powered_on = self.__run_cli(
            ["power", "on", "-n", device["id"], "-t", "ethernet"], test_device_number=None
        )
        self.__expect_exit(powered_on, 0, "power on with stored credentials")
        if self.__count_occurrences(powered_on.stdout, "turned on.") != 4:
            raise CaseFailure(
                f"expected 4 'turned on.' lines, received: {powered_on.stdout!r}"
            )

        logout = self.__run_cli(
            ["logout", "-n", device["id"], "-t", "ethernet"], test_device_number=None
        )
        self.__expect_exit(logout, 0, "LAN logout")
        self.__expect_in(logout.stdout, "Stored credentials removed.", "LAN logout")

        database = self.__read_device_database()
        stored = [entry for entry in database if entry.get("id") == device["id"]]
        if any(entry.get("authentication-password") for entry in stored):
            raise CaseFailure(
                "the password of LAN device "
                f"{device['id']} is still persisted after logout"
            )

        powered_off_attempt = self.__run_cli(
            ["power", "on", "-n", device["id"], "-t", "ethernet"], test_device_number=None
        )
        self.__expect_exit(
            powered_off_attempt, 1, "power on after logout (credentials removed)"
        )

    def test_cli_hw_29(self) -> None:
        """
        @brief CLI-HW-29: login against an Ethernet device that is powered off. The persisted
        database entry keeps it addressable by serial; login must fail with the reachability
        diagnostic instead of a credential rejection. Blocked when the operator cannot take
        the device offline.
        """
        device = self.__require_first_lan()
        password = self.__lan_password_or_block()
        self.__prompt("POWER OFF the Ethernet device before this login attempt.")

        result = self.__run_cli(
            [
                "login",
                "-n",
                device["id"],
                "-t",
                "ethernet",
                "--authentication-type",
                "PASSWORD",
                "--password",
                password,
            ],
            test_device_number=None,
        )
        if "No device was found for serial" in result.stderr:
            raise CaseBlocked("the offline Ethernet device is not addressable by serial")
        if "Authenticated successfully." in result.stdout:
            raise CaseBlocked(
                "the Ethernet device was still reachable (offline state not confirmed)"
            )

        self.__expect_exit(result, 1, "login on unreachable LAN device")
        self.__expect_in(
            result.stderr,
            "Device is not reachable (is it connected?).",
            "login on unreachable LAN device",
        )

        self.__prompt("POWER the Ethernet device back ON before continuing.")

    def test_cli_hw_30(self) -> None:
        """
        @brief CLI-HW-30: double logout after a successful login. The first logout removes the
        credentials; the second reports the no-op as a failure. devices.json keeps the password
        empty after both runs.
        """
        device = self.__require_first_lan()
        password = self.__lan_password_or_block()

        self.__lan_login(device["id"], password)

        first_logout = self.__run_cli(
            ["logout", "-n", device["id"], "-t", "ethernet"], test_device_number=None
        )
        self.__expect_exit(first_logout, 0, "first logout on authenticated LAN device")
        self.__expect_in(first_logout.stdout, "Stored credentials removed.", "first logout")

        second_logout = self.__run_cli(
            ["logout", "-n", device["id"], "-t", "ethernet"], test_device_number=None
        )
        self.__expect_exit(second_logout, 1, "second logout reports a no-op as a failure")
        self.__expect_in(
            second_logout.stderr, "No credentials are stored for this device.", "second logout"
        )

        database = self.__read_device_database()
        stored = [entry for entry in database if entry.get("id") == device["id"]]
        if any(entry.get("authentication-password") for entry in stored):
            raise CaseFailure(
                "the password of LAN device "
                f"{device['id']} is still persisted after the double logout"
            )

    def run_hardware_phase(self) -> None:
        """
        Run the whole hardware phase.
        """
        self.logger.info("Starting the hardware phase.")

        self.current_phase = "hardware"
        self.phase_results["hardware"] = []

        self.__prompt(
            "PHASE 2: make sure the power-strip hardware is connected and switched ON."
        )

        self.__clean_device_database()

        self.__enumerate_devices()

        if not self.usb_inventory and not self.lan_inventory:
            self.logger.warning(
                "No hardware was detected; recording hardware cases as blocked."
            )

        for case_id, test_function in [
            ("CLI-HW-01", self.test_cli_hw_01),
            ("CLI-HW-02", self.test_cli_hw_02),
            ("CLI-HW-03", self.test_cli_hw_03),
            ("CLI-HW-04", self.test_cli_hw_04),
            ("CLI-HW-05", self.test_cli_hw_05),
            ("CLI-HW-06", self.test_cli_hw_06),
            ("CLI-HW-07", self.test_cli_hw_07),
            ("CLI-HW-08", self.test_cli_hw_08),
            ("CLI-HW-09", self.test_cli_hw_09),
            ("CLI-HW-10", self.test_cli_hw_10),
            ("CLI-HW-11", self.test_cli_hw_11),
            ("CLI-HW-12", self.test_cli_hw_12),
            ("CLI-HW-13", self.test_cli_hw_13),
            ("CLI-HW-14", self.test_cli_hw_14),
            ("CLI-HW-15", self.test_cli_hw_15),
            ("CLI-HW-16", self.test_cli_hw_16),
            ("CLI-HW-17", self.test_cli_hw_17),
            ("CLI-HW-18", self.test_cli_hw_18),
            ("CLI-HW-19", self.test_cli_hw_19),
            ("CLI-HW-20", self.test_cli_hw_20),
            ("CLI-HW-21", self.test_cli_hw_21),
            ("CLI-HW-22", self.test_cli_hw_22),
            ("CLI-HW-23", self.test_cli_hw_23),
            ("CLI-HW-24", self.test_cli_hw_24),
            ("CLI-HW-25", self.test_cli_hw_25),
            ("CLI-HW-26", self.test_cli_hw_26),
            ("CLI-HW-27", self.test_cli_hw_27),
            ("CLI-HW-28", self.test_cli_hw_28),
            ("CLI-HW-29", self.test_cli_hw_29),
            ("CLI-HW-30", self.test_cli_hw_30),
        ]:
            self.__run_case(case_id, test_function)

        self.__print_phase_stats("Phase 2 (hardware)", self.phase_results["hardware"])

        self.logger.info("Hardware phase completed.")

    # ---------------------------------------------------------------------------------------------
    #
    # Reporting.
    #
    # ---------------------------------------------------------------------------------------------
    def __build_markdown_table(self, results: list[tuple[str, TestStatus]]) -> str:
        """
        Build a TESTING.md-style markdown results table: one row per test case and a single
        result column for the currently tested OS, filled with the bare emoji verdicts from the
        TESTING.md legend, so the whole result column can be copy-pasted straight into the
        TESTING.md tables.
        """
        current_column = RESULT_COLUMN_BY_SYSTEM[self.system]

        lines: list[str] = [
            f"| ID | Result: {current_column} |",
            "| ---------- | --------------- |",
        ]

        for case_id, status in results:
            lines.append(f"| {case_id} | {STATUS_TO_CELL[status]} |")

        return "\n".join(lines)

    @staticmethod
    def __phase_stats_line(phase_name: str, results: list[tuple[str, TestStatus]]) -> str:
        """
        Build the brief one-line testing statistics summary of one phase.
        """
        counts = {
            status: sum(1 for _, recorded in results if recorded == status)
            for status in TestStatus
        }

        return (
            f"{phase_name} stats: {len(results)} total | "
            f"✅ Pass {counts[TestStatus.PASS]} | "
            f"❌ Fail {counts[TestStatus.FAIL]} | "
            f"⚠️ Blocked/NA {counts[TestStatus.BLOCKED]} | "
            f"⬜ Not run {counts[TestStatus.SKIPPED]}"
        )

    def __print_phase_stats(self, phase_name: str, results: list[tuple[str, TestStatus]]) -> None:
        """
        Print the brief one-line testing statistics summary of one phase (exactly once).
        """
        print("\n" + self.__phase_stats_line(phase_name, results))

    def __print_results_table(self) -> None:
        """
        Print the combined markdown results table for the whole run (exactly once).
        """
        report = "\n".join(
            [
                "### CLI test results (all phases)",
                "",
                self.__build_markdown_table(self.results),
                "",
                "Legend: ✅ Pass · ❌ Fail · ⚠️ Blocked/NA · ⬜ Not run",
            ]
        )

        print("\n" + report)

    def __write_markdown_report(self) -> None:
        """
        Write the per-phase run report (TESTING.md-style tables and statistics for each of the
        two phases; no combined overall table) to a "YYYY-MM-DD-HH-MM-cli-tests.md" markdown file
        for later copy-pasting of the result columns into TESTING.md.
        """
        run_time = datetime.now()
        filename = run_time.strftime("%Y-%m-%d-%H-%M-cli-tests.md")

        current_column = RESULT_COLUMN_BY_SYSTEM[self.system]

        sections: list[str] = [
            f"# sokketter CLI test results — {run_time.strftime('%Y-%m-%d %H:%M')} "
            f"({current_column})",
            "",
        ]

        for title, phase_key in (
            ("A1. Parsing (no devices required)", "parsing"),
            ("A2. Hardware (devices are required)", "hardware"),
        ):
            phase = self.phase_results.get(phase_key, [])
            sections.append(f"## {title}")
            sections.append("")
            sections.append(self.__build_markdown_table(phase))
            sections.append("")
            sections.append(self.__phase_stats_line(f"Phase {phase_key}", phase))
            sections.append("")

        sections.append("Legend: ✅ Pass · ❌ Fail · ⚠️ Blocked/NA · ⬜ Not run")
        sections.append("")
        sections.append(self.__runtime_line())

        with open(file=filename, mode="w", encoding="utf-8") as file:
            file.write("\n".join(sections) + "\n")

        self.logger.info("Markdown results report written to: %s", filename)

    def __runtime_line(self) -> str:
        """
        Build the one-line total test runtime summary from the wall-clock duration recorded by
        run().
        """
        total_seconds = self.total_runtime_seconds
        minutes, seconds = divmod(total_seconds, 60)
        hours, minutes = divmod(int(minutes), 60)

        if hours:
            duration = f"{hours}h {minutes:02d}m {seconds:04.1f}s"
        elif minutes:
            duration = f"{minutes}m {seconds:04.1f}s"
        else:
            duration = f"{seconds:.1f}s"

        return f"Total test runtime: {duration}"

    def run(self) -> None:
        """
        Run both test phases and print the results table.
        """
        self.logger.info("Starting the CLI test run.")

        start_time = time.monotonic()

        self.run_no_hardware_phase()
        self.run_hardware_phase()

        self.total_runtime_seconds = time.monotonic() - start_time

        self.__print_results_table()
        self.__print_phase_stats("Overall", self.results)
        self.__write_markdown_report()

        failures = sum(1 for _, status in self.results if status == TestStatus.FAIL)
        self.logger.info("CLI test run completed. Failed cases: %d", failures)
        self.logger.info("%s", self.__runtime_line())

        if failures:
            sys.exit(1)


# --------------------------------------------------------------------------------------------------
#
# Entry point.
#
# --------------------------------------------------------------------------------------------------
if __name__ == "__main__":
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s [%(levelname)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
        handlers=[
            logging.StreamHandler(sys.stdout),
            logging.FileHandler("cli_tests.log", mode="w", encoding="utf-8"),
        ],
    )

    entry_logger = logging.getLogger("cli-tests")

    parser = argparse.ArgumentParser(
        description="Runs the sokketter-cli test cases from TESTING.md against a built binary."
    )

    parser.add_argument(
        "--folder",
        type=str,
        default=None,
        metavar="FOLDER",
        help="Path to the folder containing the sokketter-cli binary.",
    )

    parser.add_argument(
        "--storage-path",
        type=str,
        default=None,
        metavar="STORAGE_PATH",
        help="Override of the sokketter storage path (default: platform-specific location).",
    )

    parser.add_argument(
        "--assume-hardware",
        action="store_true",
        help="Skip the interactive prompts asking to disconnect/connect the hardware.",
    )

    parser.add_argument(
        "--lan-password",
        type=str,
        default=None,
        metavar="PASSWORD",
        help="Password of the EG-PMxx-LAN device, used by the authentication cases "
        "(CLI-HW-23 and CLI-HW-25..30). If omitted it is requested interactively.",
    )

    args = parser.parse_args()

    cli_folder = args.folder

    if not cli_folder:
        try:
            cli_folder = input("Path to the folder containing sokketter-cli: ").strip()
        except EOFError:
            cli_folder = ""

    if not cli_folder:
        entry_logger.error(
            "No folder was provided. Provide --folder or enter the path interactively."
        )
        sys.exit(1)

    try:
        CliTests(
            cli_folder, args.storage_path, args.assume_hardware, args.lan_password
        ).run()
    except FileNotFoundError as error:
        entry_logger.error("%s", error)
        sys.exit(1)
