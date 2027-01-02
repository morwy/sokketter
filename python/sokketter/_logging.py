"""Library log messages in Python: the settings, the log thread, and forwarding to logging.

The library logs on its own threads, sometimes while it holds a lock of a power strip. Its
messages therefore never call Python there: the native module queues them, and the
"sokketter-log" thread hands them to the callback.
"""

import logging
import sys
import threading
from dataclasses import dataclass
from typing import Callable, Optional

from . import _sokketter
from ._sokketter import LoggingLevel, LogMessage

LogCallback = Callable[[LogMessage], None]

_WAIT_MILLISECONDS = 250
_JOIN_SECONDS = 2.0

_PYTHON_LEVELS = {
    LoggingLevel.TRACE: logging.DEBUG,
    LoggingLevel.DEBUG: logging.DEBUG,
    LoggingLevel.INFO: logging.INFO,
    LoggingLevel.WARN: logging.WARNING,
    LoggingLevel.ERR: logging.ERROR,
    LoggingLevel.CRIT: logging.CRITICAL,
}


@dataclass
class Settings:
    """How the library logs.

    Attributes:
        logging_level: the lowest level logged; OFF logs nothing.
        logging_callback: receives every message on the "sokketter-log" thread; without one the
            library logs to the console (and the debugger on Windows, syslog elsewhere).
        logging_pattern: the spdlog pattern of console output; a callback gets the plain message.
    """

    logging_level: LoggingLevel = LoggingLevel.ERR
    logging_callback: Optional[LogCallback] = None
    logging_pattern: str = "%+"


_lock = threading.Lock()
_callback: Optional[LogCallback] = None
_level = LoggingLevel.ERR
_thread: Optional[threading.Thread] = None
_closed = False


def _report(message: str) -> None:
    try:
        logging.getLogger("sokketter").exception(message)
    except BaseException:  # noqa: B036 (last resort)
        try:
            print(f"sokketter: {message}", file=sys.stderr)
        except BaseException:  # noqa: B036
            pass


def _deliver() -> None:
    """The log thread: hands queued messages to the current callback until the queue closes."""
    while True:
        try:
            message = _sokketter.wait_log(_WAIT_MILLISECONDS)
        except _sokketter.Closed:
            return
        except BaseException:  # noqa: B036 (the thread must not die)
            _report("waiting for sokketter log messages failed")
            continue

        if message is None:
            continue

        with _lock:
            callback = _callback
            level = _level
        # Messages logged before a level change may still wait in the queue.
        if callback is None or int(message.level) < int(level):
            continue

        try:
            callback(message)
        except BaseException:  # noqa: B036 (nothing may stop the log thread)
            _report("exception raised in the sokketter logging callback")


def set_settings(settings: Settings) -> None:
    """Sets how the library logs; takes effect at once, also during a session."""
    global _callback, _level, _thread

    with _lock:
        if _closed:
            return
        _callback = settings.logging_callback
        _level = settings.logging_level
        if _callback is not None and _thread is None:
            _thread = threading.Thread(target=_deliver, name="sokketter-log", daemon=True)
            _thread.start()

    _sokketter.set_logging(
        settings.logging_level, settings.logging_pattern, settings.logging_callback is not None
    )


def forward_to_logging(logger: Optional[logging.Logger] = None) -> LogCallback:
    """A logging callback that passes library messages to a Python logger.

    Args:
        logger: the logger; logging.getLogger("sokketter") if not given.

    Example:
        sokketter.set_settings(sokketter.Settings(
            logging_level=sokketter.LoggingLevel.DEBUG,
            logging_callback=sokketter.forward_to_logging()))
    """
    target = logger if logger is not None else logging.getLogger("sokketter")

    def forward(message: LogMessage) -> None:
        level = _PYTHON_LEVELS.get(message.level, logging.ERROR)
        if not target.isEnabledFor(level):
            return
        record = target.makeRecord(
            target.name,
            level,
            message.file or "(libsokketter)",
            message.line,
            message.message,
            None,
            None,
            func=message.function or None,
        )
        target.handle(record)

    return forward


def _shutdown() -> None:
    """Stops library logging into Python and ends the log thread."""
    global _closed

    with _lock:
        _closed = True
        thread = _thread
    _sokketter.set_logging(LoggingLevel.OFF, Settings.logging_pattern, False)
    _sokketter.close_log()
    if thread is not None:
        thread.join(_JOIN_SECONDS)
