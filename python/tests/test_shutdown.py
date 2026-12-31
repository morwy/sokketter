"""Leaving the interpreter and stopping the library while searches and callbacks run.

Each case runs in its own interpreter with a timeout, so that a deadlock fails the test instead of
hanging the suite. Real-mode cases search USB only (a real network search takes tens of seconds)
and never switch a socket.
"""

import os
import subprocess
import sys
import textwrap
import time
from typing import Dict

import pytest

TIMEOUT_SECONDS = 30

PRELUDE = """
import sys, threading, time
import sokketter
from sokketter import DeviceFilter, EnumerationStatus
USB_ONLY = DeviceFilter(usb=True, ethernet=False)
"""


def _run(script: str, real_mode: bool = False) -> subprocess.CompletedProcess:
    environment: Dict[str, str] = dict(os.environ)
    if real_mode:
        environment.pop("LIBSOKKETTER_TEST_DEVICE_NUMBER", None)
    return subprocess.run(
        [sys.executable, "-c", PRELUDE + textwrap.dedent(script)],
        env=environment,
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
    )


def _assert_clean(process: subprocess.CompletedProcess) -> None:
    assert process.returncode == 0, process.stdout + process.stderr
    assert "Traceback" not in process.stderr, process.stderr


def test_exit_with_an_open_session_and_a_search() -> None:
    process = _run(
        """
        sokketter.set_settings(sokketter.Settings(sokketter.LoggingLevel.DEBUG, lambda message: None))
        sokketter.initialize()
        sokketter.start_device_search(USB_ONLY, lambda strips: None, lambda status: None)
        print("leaving")
        """,
        real_mode=True,
    )

    _assert_clean(process)
    assert "leaving" in process.stdout


def test_deinitialize_while_a_search_runs() -> None:
    process = _run(
        """
        statuses = []
        lock = threading.Lock()
        running = threading.Event()
        def on_status(status):
            with lock:
                statuses.append(status)
            running.set()
        sokketter.initialize()
        sokketter.start_device_search(USB_ONLY, None, on_status)
        # deinitialize() drops a search that has not started yet, so it waits until one runs.
        running.wait(10)
        stopper = threading.Thread(target=sokketter.deinitialize)
        with lock:
            completed_first = EnumerationStatus.COMPLETED in statuses
        stopper.start()
        stopper.join()
        with lock:
            seen = len(statuses)
        time.sleep(0.5)
        with lock:
            late = len(statuses) - seen
        print("COMPLETED_FIRST" if completed_first else "RACED")
        print("LATE", late)
        """,
        real_mode=True,
    )

    _assert_clean(process)
    assert "LATE 0" in process.stdout
    if "COMPLETED_FIRST" in process.stdout:
        pytest.skip("the search ended before deinitialize() was called")


@pytest.mark.parametrize("real_mode", [False, True], ids=["fake", "real"])
@pytest.mark.parametrize(
    "stop", ["sokketter.deinitialize()", "context.__exit__(None, None, None)"]
)
def test_stopping_from_a_status_callback_is_refused(real_mode: bool, stop: str) -> None:
    process = _run(
        f"""
        refused = threading.Event()
        def on_status(status):
            try:
                {stop}
            except RuntimeError:
                refused.set()
        context = sokketter.session()
        context.__enter__()
        sokketter.start_device_search(USB_ONLY, None, on_status)
        print("REFUSED" if refused.wait(10) else "ACCEPTED")
        """,
        real_mode=real_mode,
    )

    _assert_clean(process)
    assert process.stdout.split() == ["REFUSED"]


def test_exit_is_quick_and_deinitializes() -> None:
    started = time.monotonic()
    process = _run(
        """
        import sokketter._session as session_module
        original = session_module.deinitialize
        def reporting_deinitialize():
            result = original()
            print("DEINITIALIZED", result, flush=True)
            return result
        session_module.deinitialize = reporting_deinitialize
        sokketter.set_settings(sokketter.Settings(sokketter.LoggingLevel.DEBUG, lambda message: None))
        sokketter.initialize()
        done = threading.Event()
        sokketter.start_device_search(USB_ONLY, None,
            lambda status: done.set() if status == EnumerationStatus.COMPLETED else None)
        done.wait(10)
        """,
        real_mode=True,
    )
    elapsed = time.monotonic() - started

    _assert_clean(process)
    assert "DEINITIALIZED True" in process.stdout
    assert elapsed < 5 + 2, f"took {elapsed:.1f} s (5 s limit plus interpreter start-up)"


def test_a_nested_fake_search_neither_deadlocks_nor_loses_callbacks() -> None:
    process = _run(
        """
        outer, inner = [], []
        def on_outer(status):
            outer.append(status)
            if len(outer) == 1:
                sokketter.start_device_search(DeviceFilter(), None, inner.append)
        sokketter.start_device_search(DeviceFilter(), None, on_outer)
        print(outer[-1] == EnumerationStatus.COMPLETED, inner[-1] == EnumerationStatus.COMPLETED)
        """
    )

    _assert_clean(process)
    assert process.stdout.split() == ["True", "True"]


@pytest.mark.skipif(
    sys.platform != "win32",
    reason="elsewhere the library's static destructor still waits for the stuck search thread",
)
def test_exit_with_a_callback_that_never_returns_warns_and_ends() -> None:
    started = time.monotonic()
    process = _run(
        """
        import logging
        logging.basicConfig(level=logging.WARNING)
        never = threading.Event()
        entered = threading.Event()
        def on_status(status):
            entered.set()
            never.wait()
        sokketter.initialize()
        sokketter.start_device_search(USB_ONLY, None, on_status)
        entered.wait(10)
        print("leaving", flush=True)
        """,
        real_mode=True,
    )
    elapsed = time.monotonic() - started

    assert process.returncode == 0, process.stdout + process.stderr
    assert "leaving" in process.stdout
    assert "search callbacks still run at exit" in process.stderr, process.stderr
    assert elapsed < 2 * 5 + 5, f"took {elapsed:.1f} s"


def test_exit_with_a_slow_callback_ends_cleanly() -> None:
    # The callback outlasts the exit wait. On Linux and macOS the exit then waits for it, so that it
    # never runs while the interpreter finalizes (which aborts on Python 3.8-3.13 under glibc and
    # hangs on 3.14); on Windows the exit goes on without it.
    process = _run(
        """
        import logging
        logging.basicConfig(level=logging.WARNING)
        import sokketter._callbacks
        sokketter._callbacks._SHUTDOWN_CALL_TIMEOUT_SECONDS = 0.5
        entered = threading.Event()
        def on_status(status):
            if not entered.is_set():
                entered.set()
                time.sleep(2)
                print("callback returned", flush=True)
        sokketter.initialize()
        sokketter.start_device_search(USB_ONLY, None, on_status)
        entered.wait(10)
        print("leaving", flush=True)
        """,
        real_mode=True,
    )

    _assert_clean(process)
    assert "leaving" in process.stdout
    if sys.platform == "win32":
        assert "search callbacks still run at exit; the library is not" in process.stderr
    else:
        assert "search callbacks still run at exit; waiting for them" in process.stderr
        assert "callback returned" in process.stdout, process.stdout + process.stderr


def test_no_search_callback_starts_once_the_exit_began() -> None:
    # A library call on another thread is still running at exit. The search's first callback
    # returns only after the exit began; none of its later callbacks may start after that.
    process = _run(
        """
        import atexit
        from sokketter import _session
        exit_began = threading.Event()
        first = threading.Event()
        def on_status(status):
            if not first.is_set():
                first.set()
                exit_began.wait(10)
                time.sleep(0.5)  # the exit closes the dispatch meanwhile
            elif exit_began.is_set():
                print("late callback", status, flush=True)
        sokketter.initialize()
        sokketter.start_device_search(USB_ONLY, None, on_status)
        first.wait(10)
        call_started = threading.Event()
        def slow_call():
            call_started.set()
            time.sleep(2)
        threading.Thread(target=_session._call, args=(slow_call,), daemon=True).start()
        call_started.wait(10)
        # Runs before the package's exit handler, which was registered on import.
        atexit.register(exit_began.set)
        print("leaving", flush=True)
        """,
        real_mode=True,
    )

    _assert_clean(process)
    assert "leaving" in process.stdout
    assert "late callback" not in process.stdout, process.stdout
