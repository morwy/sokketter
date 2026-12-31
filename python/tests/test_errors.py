"""The mapping of every operation result to a return or an exception."""

import pytest

import sokketter
from sokketter import NotSavedError, OperationError, OperationResult, SokketterError
from sokketter._errors import _check


def test_ok_returns() -> None:
    assert _check(OperationResult.OK) is None


@pytest.mark.parametrize(
    "result", [result for result in OperationResult if result != OperationResult.OK]
)
def test_every_other_result_raises(result: OperationResult) -> None:
    with pytest.raises(OperationError) as raised:
        _check(result)

    assert raised.value.result is result
    assert raised.value.message == sokketter.operation_result_to_string(result)
    assert str(raised.value) == raised.value.message
    assert isinstance(raised.value, SokketterError)
    expected = NotSavedError if result == OperationResult.NOT_SAVED else OperationError
    assert type(raised.value) is expected


def test_unknown_result_raises() -> None:
    with pytest.raises(OperationError) as raised:
        _check(200)

    assert raised.value.result == 200


def test_succeeded_matches_the_library() -> None:
    assert sokketter.succeeded(OperationResult.OK)
    assert sokketter.succeeded(OperationResult.NOT_SAVED)
    assert not sokketter.succeeded(OperationResult.INVALID_SOCKET)
