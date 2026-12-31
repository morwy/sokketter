"""Control Energenie and Gembird power strips over USB and the network.

Example:
    import sokketter

    with sokketter.session():
        for strip in sokketter.devices():
            strip.power(0, True)
"""

import pathlib
from typing import List, Optional

from ._certificates import use_system_certificates

# Before anything can reach the library: its first HTTPS request must already find them.
use_system_certificates()

from . import _sokketter  # noqa: E402
from ._errors import NotSavedError, OperationError, SokketterError, _check
from ._session import _call, deinitialize, initialize, session
from ._sokketter import (
    AuthenticationType,
    DeviceBus,
    DeviceFilter,
    EnumerationStatus,
    LoggingLevel,
    LogMessage,
    OperationResult,
    PowerStripInfo,
    PowerStripSettings,
    SocketConfiguration,
    SocketConfigurationList,
    UpdateCheckStatus,
    VersionInfo,
)
from ._strip import PowerStrip
from ._callbacks import start_device_search
from ._logging import Settings, forward_to_logging, set_settings

__all__ = [
    "AuthenticationType",
    "DeviceBus",
    "DeviceFilter",
    "EnumerationStatus",
    "LoggingLevel",
    "LogMessage",
    "NotSavedError",
    "OperationError",
    "OperationResult",
    "PowerStrip",
    "PowerStripInfo",
    "PowerStripSettings",
    "Settings",
    "SocketConfiguration",
    "SocketConfigurationList",
    "SokketterError",
    "UpdateCheckStatus",
    "VersionInfo",
    "__version__",
    "check_for_update_async",
    "deinitialize",
    "device",
    "devices",
    "forget_device",
    "forward_to_logging",
    "initialize",
    "last_update_check_status",
    "operation_result_to_string",
    "release_link",
    "session",
    "set_settings",
    "start_device_search",
    "storage_path",
    "succeeded",
    "version",
]


def _enumeration_status_text(status: EnumerationStatus) -> str:
    return _sokketter.enumeration_status_to_string(status)


def _authentication_type_text(authentication: AuthenticationType) -> str:
    return _sokketter.power_strip_authentication_type_to_string(authentication)


#
# str() of these enums gives the library's own texts, as its *_to_string functions do.
#
EnumerationStatus.__str__ = _enumeration_status_text  # type: ignore[assignment]
AuthenticationType.__str__ = _authentication_type_text  # type: ignore[assignment]


def version() -> VersionInfo:
    """The version of libsokketter, which is also the version of this package."""
    return _sokketter.version()


__version__ = str(version())


def storage_path() -> pathlib.Path:
    """The folder of the device database, the logs and the update-check cache."""
    return pathlib.Path(_call(_sokketter.storage_path))


def release_link() -> str:
    """The web page of the latest sokketter release."""
    return _sokketter.release_link()


def check_for_update_async() -> None:
    """Starts a check for a newer release in the background; see last_update_check_status()."""
    _call(_sokketter.check_for_update_async)


def last_update_check_status() -> UpdateCheckStatus:
    """The result of the last update check, stored between runs."""
    return _call(_sokketter.last_update_check_status)


def operation_result_to_string(result: OperationResult) -> str:
    """The library's description of an operation result."""
    return _sokketter.operation_result_to_string(result)


def succeeded(result: OperationResult) -> bool:
    """Whether the operation took effect: OK, or NOT_SAVED."""
    return bool(_sokketter.succeeded(result))


def devices(filter: Optional[DeviceFilter] = None) -> List[PowerStrip]:  # noqa: A002
    """Searches, then returns the known power strips the filter includes, sorted by name.

    Blocks while the search runs; only one search runs at a time.
    """
    if filter is None:
        filter = DeviceFilter()
    return [PowerStrip(native) for native in _call(_sokketter.devices, filter)]


def device(serial_number: str) -> Optional[PowerStrip]:
    """The known power strip with this serial number (USB) or MAC address (network), or None."""
    native = _call(_sokketter.device, serial_number)
    return None if native is None else PowerStrip(native)


def forget_device(strip: PowerStrip) -> None:
    """Removes a power strip from the stored list; the strip reports FORGOTTEN afterwards.

    Raises:
        NotSavedError: the list could not be saved; the strip is forgotten until the process ends.
    """
    if not isinstance(strip, PowerStrip):
        raise TypeError(f"strip must be a PowerStrip, not {type(strip).__name__}")
    _check(_call(_sokketter.forget_device, strip._native))
