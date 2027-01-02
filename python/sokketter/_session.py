"""The library session, and the bookkeeping of library calls that the shutdown relies on: the
calls in flight, and whether the current thread runs a search callback."""

import contextlib
import threading
from typing import Callable, Iterator, List, TypeVar

from . import _sokketter
from ._errors import SokketterError

_T = TypeVar("_T")

_state_lock = threading.Lock()
_session_open = False

_calls_lock = threading.Condition()
_calls_in_flight = 0

_callback_state = threading.local()

# Run after the library was deinitialized, without any lock held.
_after_deinitialize: List[Callable[[], None]] = []


def _enter_search_callback() -> None:
    _callback_state.depth = getattr(_callback_state, "depth", 0) + 1


def _leave_search_callback() -> None:
    _callback_state.depth -= 1


def in_search_callback() -> bool:
    """Tells whether the current thread runs a search callback."""
    return getattr(_callback_state, "depth", 0) > 0


def _call(function: Callable[..., _T], *args: object) -> _T:
    """Runs one user-initiated library call, counted so that the shutdown can wait for it."""
    global _calls_in_flight

    with _calls_lock:
        _calls_in_flight += 1
    try:
        return function(*args)
    finally:
        with _calls_lock:
            _calls_in_flight -= 1
            if _calls_in_flight == 0:
                _calls_lock.notify_all()


def _wait_for_calls(timeout: float) -> bool:
    """Waits until no user-initiated library call runs; returns False on timeout."""
    with _calls_lock:
        return _calls_lock.wait_for(lambda: _calls_in_flight == 0, timeout)


def is_session_open() -> bool:
    """Tells whether initialize() succeeded and deinitialize() was not called since."""
    with _state_lock:
        return _session_open


def initialize() -> None:
    """Starts the library: storage, logging, device search, stored power strips.

    Raises:
        RuntimeError: a session is already open; starting the library again would retire every
            power strip of that session.
        SokketterError: the storage folders or the device search could not be set up.
    """
    global _session_open

    with _state_lock:
        if _session_open:
            raise RuntimeError("a sokketter session is already open")
        if not _call(_sokketter.initialize):
            raise SokketterError("the sokketter library could not be initialized")
        _session_open = True


def deinitialize() -> bool:
    """Stops the library; strips still held afterwards report FORGOTTEN.

    Returns:
        False if devices.json could not be read when the library was initialized, so that no change
        of the session was kept; also False if no session is open.

    Raises:
        RuntimeError: called from a search callback, which deinitialize() would wait for.
    """
    global _session_open

    if in_search_callback():
        raise RuntimeError(
            "deinitialize() cannot be called from a search callback: it waits for the search"
        )

    with _state_lock:
        if not _session_open:
            return False
        _session_open = False

    # Not under the lock: deinitialize() waits for running search callbacks, which may ask for the
    # session state.
    try:
        return bool(_call(_sokketter.deinitialize))
    finally:
        for hook in _after_deinitialize:
            hook()


@contextlib.contextmanager
def session() -> Iterator[None]:
    """Runs initialize() on entry and deinitialize() on exit.

    Raises:
        RuntimeError: a session is already open.
        SokketterError: the library could not be initialized.
    """
    initialize()
    try:
        yield
    finally:
        deinitialize()
