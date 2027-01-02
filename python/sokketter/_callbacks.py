"""Connects Python callables to the native search dispatch, and shuts the library down at exit.

The library calls search callbacks on its search thread (in fake mode on the thread that started
the search, before start_device_search() returns). The native module passes them here as
(token, kind, payload); the token says which Python callables belong to the search.
"""

import atexit
import itertools
import logging
import sys
import threading
import time
from typing import Callable, Dict, List, Optional, Set, Tuple

from . import _logging, _session, _sokketter
from ._sokketter import DeviceFilter, EnumerationStatus
from ._strip import PowerStrip

_logger = logging.getLogger("sokketter")

DevicesCallback = Callable[[List[PowerStrip]], None]
StatusCallback = Callable[[EnumerationStatus], None]

_KIND_DEVICES = 0
_KIND_STATUS = 1

_SHUTDOWN_CALL_TIMEOUT_SECONDS = 5.0

_lock = threading.Lock()
# Held while a search gets its number and reaches the library, so that the numbers follow the order
# in which the library receives the searches, which _forget_replaced_searches() relies on. Reentrant:
# a fake-mode callback may start a search on the same thread. Not _lock, which _dispatch() takes.
_start_lock = threading.RLock()
_searches: Dict[int, Tuple[Optional[DevicesCallback], Optional[StatusCallback]]] = {}
_delivering: Dict[int, int] = {}
_tokens = itertools.count(1)

_pending = threading.local()


def _report(message: str) -> None:
    """Logs a callback error; falls back to stderr, since the dispatcher must never raise."""
    try:
        _logger.exception(message)
    except BaseException:  # noqa: B036 (last resort)
        try:
            print(f"sokketter: {message}", file=sys.stderr)
        except BaseException:  # noqa: B036
            pass


def _forget_replaced_searches(token: int) -> None:
    """A search with this token runs, so the requests before it never will; keeps the ones whose
    callbacks run right now (a fake-mode search started from a callback)."""
    replaced: Set[int] = {
        older for older in _searches if older < token and _delivering.get(older, 0) == 0
    }
    for older in replaced:
        del _searches[older]


def _dispatch(token: int, kind: int, payload: object) -> None:
    """Calls the Python callable of one search callback. Never raises."""
    try:
        with _lock:
            callbacks = _searches.get(token)
            if callbacks is None:
                return
            if kind == _KIND_STATUS:
                _forget_replaced_searches(token)
            _delivering[token] = _delivering.get(token, 0) + 1

        try:
            on_devices, on_status = callbacks
            _session._enter_search_callback()
            try:
                if kind == _KIND_DEVICES and on_devices is not None:
                    on_devices([PowerStrip(native) for native in payload])  # type: ignore
                elif kind == _KIND_STATUS and on_status is not None:
                    on_status(EnumerationStatus(payload))
            finally:
                _session._leave_search_callback()
        except (SystemExit, KeyboardInterrupt) as error:
            # Re-raised by start_device_search() when the callback ran on its thread.
            if getattr(_pending, "error", None) is None:
                _pending.error = error
            _report(f"{type(error).__name__} raised in a sokketter search callback")
        except BaseException:  # noqa: B036 (nothing may reach the library)
            _report("exception raised in a sokketter search callback")
        finally:
            with _lock:
                _delivering[token] -= 1
                if _delivering[token] == 0:
                    del _delivering[token]
                if kind == _KIND_STATUS and payload == EnumerationStatus.COMPLETED:
                    _searches.pop(token, None)
    except BaseException:  # noqa: B036
        _report("the sokketter search dispatch failed")


def start_device_search(
    filter: DeviceFilter,  # noqa: A002 (library name)
    on_devices: Optional[DevicesCallback] = None,
    on_status: Optional[StatusCallback] = None,
) -> None:
    """Starts a device search in the background and returns at once.

    on_devices receives the whole list of known power strips each time it changed; on_status
    receives the progress, ending with COMPLETED unless a later search replaced this one before it
    started. Both run on the library's search thread; an exception they raise is logged to the
    "sokketter" logger and never reaches the library. Only one search runs at a time: the latest
    request waiting behind a running one wins.
    """
    outer_error = getattr(_pending, "error", None)
    _pending.error = None
    try:
        # The library never calls back while it holds a lock that this call waits for, so a
        # callback on the search thread that starts a search only waits until this call returns.
        # A fake-mode search runs its callbacks under this lock: they must not wait for a search
        # started on another thread.
        with _start_lock:
            token = next(_tokens)
            with _lock:
                _searches[token] = (on_devices, on_status)
            # Not under _lock: a fake-mode search calls back before this returns.
            _session._call(_sokketter.start_device_search_with_token, filter, token)
    finally:
        error = _pending.error
        _pending.error = outer_error
    if error is not None:
        raise error


def _forget_searches() -> None:
    """After deinitialize(), no callback of an earlier search arrives any more."""
    with _lock:
        _searches.clear()


# Long enough to mean "until the callbacks returned", short enough for every clock type.
_WAIT_FOREVER_SECONDS = 1e9


def _shutdown() -> None:
    """Stops the library before the interpreter finalizes.

    Closes the search dispatch so that no further callback starts, then waits at most
    _SHUTDOWN_CALL_TIMEOUT_SECONDS in all for the search callbacks and library calls that still
    run. Then:
    - on Windows, the library is deinitialized only if calls and callbacks ended; otherwise the
      library is left running (with a warning while a session is open), since the exit ends its
      threads;
    - elsewhere, a warning is logged and the exit waits for the callbacks, since the library's
      static destructor would wait for the search thread anyway, and a callback that runs while
      the interpreter finalizes aborts or hangs the process.
    deinitialize() is never called while a library call started before the exit still runs.
    """
    try:
        deadline = time.monotonic() + _SHUTDOWN_CALL_TIMEOUT_SECONDS

        def remaining() -> float:
            return max(0.0, deadline - time.monotonic())

        # Closed first, so that no callback starts while the exit waits. Callbacks that ended in
        # time also ended their own library calls, so the calls wait then sees only the others.
        callbacks_finished = _sokketter.close_search_dispatch(remaining())
        calls_finished = _session._wait_for_calls(remaining())
        session_open = _session.is_session_open()
        waits = sys.platform != "win32"

        if not calls_finished and session_open:
            _logger.warning(
                "sokketter library calls still run at exit; the library is not deinitialized"
            )
        if not callbacks_finished and (session_open or waits):
            _logger.warning(
                "sokketter search callbacks still run at exit; "
                + ("waiting for them" if waits else "the library is not deinitialized")
            )

        if session_open and calls_finished and (callbacks_finished or waits):
            # Joins the search thread while the interpreter is alive.
            _session.deinitialize()
        elif waits and not callbacks_finished:
            _sokketter.close_search_dispatch(_WAIT_FOREVER_SECONDS)
        _logging._shutdown()
    except BaseException:  # noqa: B036 (exit goes on)
        _report("the sokketter shutdown failed")


_session._after_deinitialize.append(_forget_searches)
_sokketter.set_search_dispatcher(_dispatch)
atexit.register(_shutdown)
