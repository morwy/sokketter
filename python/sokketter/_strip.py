"""The power strip class of the sokketter package."""

from . import _sokketter
from ._errors import _check
from ._session import _call
from ._sokketter import PowerStripInfo, PowerStripSettings


def _validate_socket(socket: int) -> int:
    """Returns socket if it is a valid socket index, otherwise raises."""
    if isinstance(socket, bool) or not isinstance(socket, int):
        raise TypeError(f"socket must be an int, not {type(socket).__name__}")
    if socket < 0:
        raise ValueError(f"socket must not be negative, got {socket}")
    return socket


class PowerStrip:
    """One power strip; sockets are counted from 0.

    Operations block on device I/O and raise OperationError when they do not succeed; a change that
    took effect but could not be saved raises NotSavedError. A strip that was forgotten, or whose
    library session ended, reports FORGOTTEN. Two PowerStrip objects are equal when they stand for
    the same strip (the same info.id).
    """

    __slots__ = ("_native",)

    def __init__(self, native: _sokketter.PowerStrip) -> None:
        self._native = native

    def info(self) -> PowerStripInfo:
        """Reads a snapshot of the strip's state: identity, connection, settings.

        Changing the snapshot does not change the strip; pass changed settings to apply().
        """
        return self._native.info()

    @property
    def is_connected(self) -> bool:
        """Whether the strip is reachable now."""
        return bool(self._native.is_connected())

    def apply(self, settings: PowerStripSettings) -> None:
        """Changes the strip's name, description and socket settings, and saves them."""
        _check(_call(self._native.apply, settings))

    def log_in(self, password: str) -> None:
        """Checks the password with the strip, then stores it for later operations."""
        _check(_call(self._native.log_in, password))

    def log_out(self) -> None:
        """Forgets the stored password."""
        _check(_call(self._native.log_out))

    def verify_login(self) -> None:
        """Checks the stored password with the strip."""
        _check(_call(self._native.verify_login))

    def power(self, socket: int, on: bool) -> None:
        """Switches a socket on or off."""
        _check(_call(self._native.power, _validate_socket(socket), bool(on)))

    def toggle(self, socket: int) -> None:
        """Switches a socket to the opposite state."""
        _check(_call(self._native.toggle, _validate_socket(socket)))

    def power_state(self, socket: int) -> bool:
        """Reads whether a socket is on."""
        result, is_on = _call(self._native.power_state, _validate_socket(socket))
        _check(result)
        return bool(is_on)

    def __str__(self) -> str:
        return str(_call(self._native.to_string))

    def __repr__(self) -> str:
        info = self.info()
        return f"<PowerStrip id={info.id!r} name={info.settings.name!r}>"

    def __eq__(self, other: object) -> bool:
        if not isinstance(other, PowerStrip):
            return NotImplemented
        return self.info().id == other.info().id

    def __hash__(self) -> int:
        return hash(self.info().id)
