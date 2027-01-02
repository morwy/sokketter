"""Background device searches with Python callbacks, against fake power strips.

In fake mode the library calls back on the thread that started the search, before
start_device_search() returns, as the C++ API does.
"""

import logging
import threading
import time
from typing import List

import pytest

import sokketter
from sokketter import EnumerationStatus
from conftest import FAKE_STRIP_COUNT


def test_callbacks_receive_strips_and_status() -> None:
    found: List[List[sokketter.PowerStrip]] = []
    statuses: List[EnumerationStatus] = []

    sokketter.start_device_search(sokketter.DeviceFilter(), found.append, statuses.append)

    assert len(found) == 1
    assert len(found[0]) == FAKE_STRIP_COUNT
    assert all(isinstance(strip, sokketter.PowerStrip) for strip in found[0])
    assert statuses[-1] == EnumerationStatus.COMPLETED
    assert all(isinstance(status, EnumerationStatus) for status in statuses)


def test_callbacks_may_be_left_out() -> None:
    statuses: List[EnumerationStatus] = []

    sokketter.start_device_search(sokketter.DeviceFilter(), None, statuses.append)
    sokketter.start_device_search(sokketter.DeviceFilter())

    assert statuses[-1] == EnumerationStatus.COMPLETED


def test_a_strip_can_be_used_in_the_callback() -> None:
    states: List[bool] = []

    def switch_first(strips: List[sokketter.PowerStrip]) -> None:
        strips[0].power(0, True)
        states.append(strips[0].power_state(0))

    sokketter.start_device_search(sokketter.DeviceFilter(), switch_first, None)

    assert states == [True]


def test_a_raising_callback_is_logged(caplog: pytest.LogCaptureFixture) -> None:
    statuses: List[EnumerationStatus] = []

    def fails(strips: List[sokketter.PowerStrip]) -> None:
        raise ValueError("callback failed on purpose")

    with caplog.at_level(logging.ERROR, logger="sokketter"):
        sokketter.start_device_search(sokketter.DeviceFilter(), fails, statuses.append)

    assert statuses[-1] == EnumerationStatus.COMPLETED
    assert "callback failed on purpose" in caplog.text


def test_keyboard_interrupt_reaches_the_caller() -> None:
    statuses: List[EnumerationStatus] = []

    def interrupts(strips: List[sokketter.PowerStrip]) -> None:
        raise KeyboardInterrupt

    with pytest.raises(KeyboardInterrupt):
        sokketter.start_device_search(sokketter.DeviceFilter(), interrupts, statuses.append)

    assert statuses[-1] == EnumerationStatus.COMPLETED


def test_a_search_started_from_a_callback_keeps_both_searches() -> None:
    outer: List[EnumerationStatus] = []
    inner: List[EnumerationStatus] = []

    def start_another(status: EnumerationStatus) -> None:
        outer.append(status)
        if len(outer) == 1:
            sokketter.start_device_search(sokketter.DeviceFilter(), None, inner.append)

    sokketter.start_device_search(sokketter.DeviceFilter(), None, start_another)

    assert inner[-1] == EnumerationStatus.COMPLETED
    assert outer[-1] == EnumerationStatus.COMPLETED
    assert len(outer) == len(inner)


def test_searches_from_two_threads_both_complete(monkeypatch: pytest.MonkeyPatch) -> None:
    # The second thread takes its search number first but reaches the library last; its search is
    # the one that runs later, so the first search's status must not drop it.
    from sokketter import _session

    original_call = _session._call
    second_has_its_number = threading.Event()

    def slow_call(function, *args):  # type: ignore[no-untyped-def]
        if threading.current_thread().name == "second":
            second_has_its_number.set()
            time.sleep(0.2)
        return original_call(function, *args)

    monkeypatch.setattr(_session, "_call", slow_call)
    first: List[EnumerationStatus] = []
    second: List[EnumerationStatus] = []
    thread = threading.Thread(
        name="second",
        target=sokketter.start_device_search,
        args=(sokketter.DeviceFilter(), None, second.append),
    )

    thread.start()
    assert second_has_its_number.wait(5)
    sokketter.start_device_search(sokketter.DeviceFilter(), None, first.append)
    thread.join(10)

    assert first[-1:] == [EnumerationStatus.COMPLETED]
    assert second[-1:] == [EnumerationStatus.COMPLETED]


def test_deinitialize_in_a_callback_is_refused(open_session) -> None:
    errors: List[BaseException] = []

    def stops(status: EnumerationStatus) -> None:
        try:
            sokketter.deinitialize()
        except RuntimeError as error:
            errors.append(error)

    sokketter.start_device_search(sokketter.DeviceFilter(), None, stops)

    assert errors
    assert sokketter._session.is_session_open()
