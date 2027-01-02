"""Library log messages reach Python on the "sokketter-log" thread."""

import logging
import os
import subprocess
import sys
import textwrap
import threading
from typing import Iterator, List

import pytest

import sokketter
from sokketter import LoggingLevel, LogMessage, Settings

WAIT_SECONDS = 10


@pytest.fixture(autouse=True)
def default_logging() -> Iterator[None]:
    """Every test starts and ends with the library's default logging."""
    sokketter.set_settings(Settings())
    yield
    sokketter.set_settings(Settings())


class Collector:
    """A logging callback that keeps what it receives and on which thread."""

    def __init__(self) -> None:
        self.messages: List[LogMessage] = []
        self.threads: List[str] = []
        self.received = threading.Event()

    def __call__(self, message: LogMessage) -> None:
        self.messages.append(message)
        self.threads.append(threading.current_thread().name)
        self.received.set()


def test_messages_arrive_on_the_log_thread() -> None:
    collector = Collector()
    sokketter.set_settings(Settings(logging_level=LoggingLevel.DEBUG, logging_callback=collector))

    sokketter.devices()[0].power(0, True)

    assert collector.received.wait(WAIT_SECONDS)
    message = collector.messages[0]
    assert isinstance(message, LogMessage)
    assert isinstance(message.level, LoggingLevel)
    assert message.message
    assert isinstance(message.file, str)
    assert isinstance(message.line, int)
    assert set(collector.threads) == {"sokketter-log"}


def test_the_level_filters_messages() -> None:
    collector = Collector()
    sokketter.set_settings(Settings(logging_level=LoggingLevel.ERR, logging_callback=collector))

    strip = sokketter.devices()[0]
    strip.power(0, True)
    strip.power_state(0)

    assert not collector.received.wait(0.5), [m.message for m in collector.messages]


def test_messages_queued_before_a_level_change_are_filtered() -> None:
    # DEBUG messages still wait in the queue when the level goes up to ERR and the callback
    # changes: the new callback must not receive them.
    held = threading.Event()
    release = threading.Event()

    def holding(message: LogMessage) -> None:
        held.set()
        release.wait(WAIT_SECONDS)

    sokketter.set_settings(Settings(logging_level=LoggingLevel.DEBUG, logging_callback=holding))
    strip = sokketter.devices()[0]
    strip.power(0, True)
    strip.power_state(0)
    assert held.wait(WAIT_SECONDS)

    collector = Collector()
    sokketter.set_settings(Settings(logging_level=LoggingLevel.ERR, logging_callback=collector))
    release.set()

    assert not collector.received.wait(0.5), [m.message for m in collector.messages]


def test_a_callback_may_use_a_strip() -> None:
    process = subprocess.run(
        [
            sys.executable,
            "-c",
            textwrap.dedent(
                """
                import threading
                import sokketter
                from sokketter import LoggingLevel, OperationError, Settings
                strip = sokketter.devices()[0]
                calls = []
                done = threading.Event()
                def callback(message):
                    if len(calls) < 3:
                        calls.append(strip.info().id)
                        try:
                            strip.power_state(99)
                        except OperationError:
                            pass
                    else:
                        done.set()
                sokketter.set_settings(Settings(LoggingLevel.DEBUG, callback))
                for _ in range(5):
                    strip.power(0, True)
                print("DONE" if done.wait(10) else "STUCK")
                """
            ),
        ],
        env=dict(os.environ),
        capture_output=True,
        text=True,
        timeout=30,
    )

    assert process.returncode == 0, process.stdout + process.stderr
    assert process.stdout.split() == ["DONE"]


def test_a_raising_callback_is_logged(caplog: pytest.LogCaptureFixture) -> None:
    collector = Collector()

    def fails(message: LogMessage) -> None:
        collector(message)
        raise ValueError("log callback failed on purpose")

    with caplog.at_level(logging.ERROR, logger="sokketter"):
        sokketter.set_settings(Settings(LoggingLevel.DEBUG, fails))
        strip = sokketter.devices()[0]
        strip.power(0, True)
        assert collector.received.wait(WAIT_SECONDS)
        collector.received.clear()
        strip.power(0, False)
        assert collector.received.wait(WAIT_SECONDS)

    assert "log callback failed on purpose" in caplog.text


def test_forward_to_logging() -> None:
    logger = logging.getLogger("sokketter.test.forwarded")
    records: List[logging.LogRecord] = []
    forwarded = threading.Event()

    class Keep(logging.Handler):
        """Keeps the records itself: a handler further up (caplog's on the root logger) runs
        after this one, on the log thread, so it may not have them yet when the event is set."""

        def emit(self, record: logging.LogRecord) -> None:
            records.append(record)
            forwarded.set()

    handler = Keep()
    level = logger.level
    logger.addHandler(handler)
    logger.setLevel(logging.DEBUG)
    try:
        sokketter.set_settings(Settings(LoggingLevel.DEBUG, sokketter.forward_to_logging(logger)))
        sokketter.devices()[0].power(0, True)
        assert forwarded.wait(WAIT_SECONDS)
    finally:
        sokketter.set_settings(Settings())
        logger.removeHandler(handler)
        logger.setLevel(level)

    record = records[0]
    assert record.name == "sokketter.test.forwarded"
    assert record.levelno == logging.DEBUG
    assert record.getMessage()


def test_console_logging_without_a_callback() -> None:
    sokketter.set_settings(Settings(LoggingLevel.DEBUG, None, "[%l] %v"))

    sokketter.devices()[0].power(0, True)
