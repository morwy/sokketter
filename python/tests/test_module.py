"""The package's free functions against fake power strips."""

import pathlib

import pytest

import sokketter
from sokketter import NotSavedError, OperationResult


def test_storage_path_follows_the_test_variable(fake_environment: pathlib.Path) -> None:
    path = sokketter.storage_path()

    assert isinstance(path, pathlib.Path)
    assert path == fake_environment


def test_version() -> None:
    version = sokketter.version()

    assert isinstance(version, sokketter.VersionInfo)
    assert str(version) == ".".join(
        str(part) for part in (version.major, version.minor, version.micro, version.nano)
    )
    assert isinstance(version.git_hash, str)
    assert str(version) in repr(version)


def test_release_link() -> None:
    assert sokketter.release_link().startswith("https://")


def test_update_check_without_network() -> None:
    sokketter.check_for_update_async()

    status = sokketter.last_update_check_status()
    assert isinstance(status, sokketter.UpdateCheckStatus)
    assert isinstance(status.checked_at, str)
    assert isinstance(status.new_version, str)


def test_device_by_id() -> None:
    strip = sokketter.devices()[1]

    found = sokketter.device(strip.info().id)

    assert isinstance(found, sokketter.PowerStrip)
    assert found == strip


def test_unknown_device_is_none() -> None:
    assert sokketter.device("NO_SUCH_SERIAL") is None


def test_forget_device(open_session) -> None:
    strip = sokketter.devices()[0]

    sokketter.forget_device(strip)


def test_forget_device_that_cannot_be_saved(
    open_session, fake_environment: pathlib.Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    blocker = fake_environment / "not-a-folder"
    blocker.write_text("")
    monkeypatch.setenv("LIBSOKKETTER_TEST_STORAGE_PATH", str(blocker / "storage"))
    strip = sokketter.devices()[0]

    with pytest.raises(NotSavedError) as raised:
        sokketter.forget_device(strip)

    assert raised.value.result == OperationResult.NOT_SAVED


def test_forget_device_needs_a_power_strip() -> None:
    with pytest.raises(TypeError):
        sokketter.forget_device("TEST_SERIAL_NUMBER_0")  # type: ignore[arg-type]


def test_initialize_and_deinitialize() -> None:
    sokketter.initialize()
    try:
        assert len(sokketter.devices()) == 3
    finally:
        assert sokketter.deinitialize() is True

    assert sokketter.deinitialize() is False


def test_a_second_initialize_is_refused() -> None:
    # Starting the library again would retire every stored strip of the open session (fake strips
    # are not stored, so this test can only check the refusal).
    sokketter.initialize()
    try:
        with pytest.raises(RuntimeError, match="already open"):
            sokketter.initialize()
    finally:
        assert sokketter.deinitialize() is True


@pytest.mark.parametrize(
    "enum_type, to_string",
    [
        (sokketter.EnumerationStatus, "enumeration_status_to_string"),
        (sokketter.AuthenticationType, "power_strip_authentication_type_to_string"),
    ],
)
def test_enum_text_is_the_library_text(enum_type, to_string: str) -> None:
    from sokketter import _sokketter

    for value in enum_type:
        assert str(value) == getattr(_sokketter, to_string)(value)
        assert str(value)


def test_enums_are_int_enums() -> None:
    import enum

    for enum_type in (
        sokketter.OperationResult,
        sokketter.LoggingLevel,
        sokketter.DeviceBus,
        sokketter.AuthenticationType,
        sokketter.EnumerationStatus,
    ):
        assert issubclass(enum_type, enum.IntEnum)


def test_device_filter() -> None:
    usb_only = sokketter.DeviceFilter(usb=True, ethernet=False)

    assert usb_only.includes(sokketter.DeviceBus.USB)
    assert not usb_only.includes(sokketter.DeviceBus.ETHERNET)
    assert "ethernet=False" in repr(usb_only)
