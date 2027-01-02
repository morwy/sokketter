"""Exceptions of the sokketter package, and the mapping of operation results to them."""

from typing import Union

from . import _sokketter
from ._sokketter import OperationResult


class SokketterError(Exception):
    """Base class of every error the sokketter package raises."""


class OperationError(SokketterError):
    """An operation on a power strip did not succeed.

    Attributes:
        result: the library's outcome, an OperationResult (or a plain int for a value this
            version of the package does not know).
        message: the library's description of the outcome.
    """

    def __init__(self, result: Union[OperationResult, int], message: str) -> None:
        super().__init__(message)
        self.result = result
        self.message = message

    def __repr__(self) -> str:
        return f"{type(self).__name__}({self.result!r}, {self.message!r})"


class NotSavedError(OperationError):
    """The change took effect, but could not be written to the storage.

    The library keeps it only until the process ends, unless a later change is saved.
    """


def _check(result: Union[OperationResult, int]) -> None:
    """Returns if result is OK, otherwise raises the matching OperationError."""
    if result == OperationResult.OK:
        return

    try:
        result = OperationResult(result)
    except ValueError:
        raise OperationError(int(result), "unknown result") from None

    message = _sokketter.operation_result_to_string(result)
    if result == OperationResult.NOT_SAVED:
        raise NotSavedError(result, message)

    raise OperationError(result, message)
