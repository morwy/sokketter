"""Every PowerStrip member against fake power strips."""

import pytest

import sokketter
from sokketter import NotSavedError, OperationError, OperationResult

PASSWORD = "fake-password"


@pytest.fixture
def strip() -> sokketter.PowerStrip:
    return sokketter.devices()[0]


@pytest.fixture
def password_strip(monkeypatch: pytest.MonkeyPatch) -> sokketter.PowerStrip:
    """A fake strip that asks for a password; read anew, since fakes read it when created."""
    monkeypatch.setenv("LIBSOKKETTER_TEST_DEVICE_PASSWORD", PASSWORD)
    return sokketter.devices()[0]


def test_info_describes_the_fake(strip: sokketter.PowerStrip) -> None:
    info = strip.info()

    assert isinstance(info, sokketter.PowerStripInfo)
    assert info.id.startswith("TEST_SERIAL_NUMBER_")
    assert info.address.startswith("TEST_ADDRESS_")
    assert info.model
    assert info.bus == sokketter.DeviceBus.TEST
    assert isinstance(info.authentication, sokketter.AuthenticationType)
    assert info.is_connected is True
    assert len(info.settings.sockets) == 4
    assert "TEST_SERIAL_NUMBER_" in repr(info)


def test_info_is_read_only(strip: sokketter.PowerStrip) -> None:
    with pytest.raises(AttributeError):
        strip.info().id = "other"  # type: ignore[misc]


def test_changing_the_info_snapshot_does_not_change_the_strip(
    strip: sokketter.PowerStrip,
) -> None:
    snapshot = strip.info()
    snapshot.settings.name = "Only in the snapshot"

    assert strip.info().settings.name != "Only in the snapshot"


def test_is_connected_and_str(strip: sokketter.PowerStrip) -> None:
    assert strip.is_connected is True
    assert str(strip)
    assert strip.info().id in repr(strip)


def test_equality_follows_the_id() -> None:
    first = sokketter.devices()
    second = sokketter.devices()

    assert first[0] == second[0]
    assert hash(first[0]) == hash(second[0])
    assert first[0] != first[1]
    assert len({*first, *second}) == len(first)


def test_toggle_flips_the_socket(strip: sokketter.PowerStrip) -> None:
    strip.power(2, False)

    strip.toggle(2)
    assert strip.power_state(2) is True

    strip.toggle(2)
    assert strip.power_state(2) is False


@pytest.mark.parametrize(
    "operation",
    [
        lambda strip: strip.power(99, True),
        lambda strip: strip.toggle(99),
        lambda strip: strip.power_state(99),
    ],
    ids=["power", "toggle", "power_state"],
)
def test_socket_out_of_range_is_invalid(strip: sokketter.PowerStrip, operation) -> None:
    with pytest.raises(OperationError) as raised:
        operation(strip)

    assert raised.value.result == OperationResult.INVALID_SOCKET
    assert raised.value.message == sokketter.operation_result_to_string(
        OperationResult.INVALID_SOCKET
    )
    assert type(raised.value) is OperationError


def test_negative_socket_is_a_value_error(strip: sokketter.PowerStrip) -> None:
    with pytest.raises(ValueError):
        strip.power(-1, True)


def test_socket_must_be_an_int(strip: sokketter.PowerStrip) -> None:
    with pytest.raises(TypeError):
        strip.power("1", True)  # type: ignore[arg-type]


def test_apply_renames(strip: sokketter.PowerStrip) -> None:
    settings = strip.info().settings
    settings.name = "Desk"
    settings.description = "Under the desk"

    strip.apply(settings)

    assert strip.info().settings.name == "Desk"
    assert strip.info().settings.description == "Under the desk"


def test_edit_socket_in_place_then_apply(strip: sokketter.PowerStrip) -> None:
    settings = strip.info().settings
    settings.sockets[0].name = "Lamp"
    settings.sockets[1].configurable_reset_msec = 1500

    strip.apply(settings)

    assert strip.info().settings.sockets[0].name == "Lamp"
    assert strip.info().settings.sockets[1].configurable_reset_msec == 1500


def test_settings_built_from_keywords() -> None:
    socket = sokketter.SocketConfiguration(name="Fan", description="", configurable_reset_msec=0)
    settings = sokketter.PowerStripSettings(name="Bench", description="", sockets=[socket] * 4)

    assert settings.sockets[3].name == "Fan"
    assert len(settings.sockets) == 4
    assert "Bench" in repr(settings)


def test_apply_that_cannot_be_saved(
    strip: sokketter.PowerStrip, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setenv("LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS", "1")
    saving_fails = sokketter.devices()[0]
    settings = saving_fails.info().settings
    settings.name = "Kept until exit"

    for _ in range(2):
        with pytest.raises(NotSavedError) as raised:
            saving_fails.apply(settings)
        assert raised.value.result == OperationResult.NOT_SAVED

    assert saving_fails.info().settings.name == "Kept until exit"


def test_log_in_without_authentication_is_not_supported(strip: sokketter.PowerStrip) -> None:
    with pytest.raises(OperationError) as raised:
        strip.log_in("anything")

    assert raised.value.result == OperationResult.NOT_SUPPORTED


def test_log_in_and_out(password_strip: sokketter.PowerStrip) -> None:
    assert password_strip.info().authentication == sokketter.AuthenticationType.PASSWORD_ONLY

    password_strip.log_in(PASSWORD)
    assert password_strip.info().has_valid_credentials is True
    password_strip.verify_login()

    password_strip.log_out()
    assert password_strip.info().has_valid_credentials is False


def test_wrong_password_is_rejected(password_strip: sokketter.PowerStrip) -> None:
    with pytest.raises(OperationError) as raised:
        password_strip.log_in("wrong")

    assert raised.value.result == OperationResult.PASSWORD_REJECTED
    assert "wrong" not in str(raised.value)
    assert "wrong" not in repr(raised.value)


def test_log_in_and_out_that_cannot_be_saved(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("LIBSOKKETTER_TEST_DEVICE_PASSWORD", PASSWORD)
    monkeypatch.setenv("LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS", "1")
    strip = sokketter.devices()[0]

    with pytest.raises(NotSavedError):
        strip.log_in(PASSWORD)
    with pytest.raises(NotSavedError):
        strip.log_out()
