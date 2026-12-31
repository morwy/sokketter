"""Shared fixtures: every test runs against fake power strips with a private storage folder.

The tests import the package built by Build.py (PYTHONPATH points at its python/ output) or an
installed wheel; they never import python/sokketter from the source tree, which has no native
module.
"""

import os
import pathlib

import pytest

FAKE_STRIP_COUNT = 3


@pytest.fixture(autouse=True)
def fake_environment(tmp_path: pathlib.Path, monkeypatch: pytest.MonkeyPatch) -> pathlib.Path:
    """Fake strips, a temporary storage folder and no update check over the network."""
    storage = tmp_path / "storage"
    storage.mkdir()
    monkeypatch.setenv("LIBSOKKETTER_TEST_DEVICE_NUMBER", str(FAKE_STRIP_COUNT))
    monkeypatch.setenv("LIBSOKKETTER_TEST_STORAGE_PATH", str(storage))
    monkeypatch.setenv("LIBSOKKETTER_TEST_UPDATE_CHECK_PATH", str(storage / "update_check.json"))
    monkeypatch.setenv("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK", "1")
    for name in ("LIBSOKKETTER_TEST_DEVICE_SAVE_FAILS", "LIBSOKKETTER_TEST_DEVICE_PASSWORD"):
        monkeypatch.delenv(name, raising=False)
    return storage


@pytest.fixture
def open_session():
    """An open library session, closed after the test."""
    import sokketter

    with sokketter.session():
        yield


def repository_root() -> pathlib.Path:
    """The repository root, for tests that read project files."""
    return pathlib.Path(os.path.dirname(os.path.abspath(__file__))).parent.parent
