"""Finding fake power strips and switching their sockets."""

import pytest

import sokketter
from conftest import FAKE_STRIP_COUNT


def test_three_fake_strips() -> None:
    strips = sokketter.devices()

    assert len(strips) == FAKE_STRIP_COUNT
    assert all(isinstance(strip, sokketter.PowerStrip) for strip in strips)


def test_power_then_state() -> None:
    strip = sokketter.devices()[0]

    strip.power(1, True)
    assert strip.power_state(1) is True

    strip.power(1, False)
    assert strip.power_state(1) is False


def test_devices_in_a_session(open_session) -> None:
    assert len(sokketter.devices(sokketter.DeviceFilter(usb=True, ethernet=False))) == (
        FAKE_STRIP_COUNT
    )


def test_nested_session_is_refused(open_session) -> None:
    with pytest.raises(RuntimeError):
        with sokketter.session():
            pass
