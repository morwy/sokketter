"""The package version is the library version from ProjectVersion.cmake."""

import re

import pytest

import sokketter
from conftest import repository_root


def _project_version() -> str:
    text = (repository_root() / "ProjectVersion.cmake").read_text(encoding="utf-8")
    parts = [
        re.search(rf"set\(SOKKETTER_VERSION_{part}\s+(\d+)\)", text).group(1)  # type: ignore
        for part in ("MAJOR", "MINOR", "MICRO", "NANO")
    ]
    return ".".join(parts)


def test_version_is_the_library_version() -> None:
    assert sokketter.__version__ == str(sokketter.version())


def test_version_is_the_project_version() -> None:
    project = repository_root() / "ProjectVersion.cmake"
    if not project.is_file():
        pytest.skip("not run from the source tree")

    assert sokketter.__version__ == _project_version()


def test_installed_metadata_matches() -> None:
    from importlib import metadata

    try:
        installed = metadata.version("sokketter")
    except metadata.PackageNotFoundError:
        pytest.skip("the package is not installed, only built")

    assert installed == sokketter.__version__
