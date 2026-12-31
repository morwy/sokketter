"""On Linux the package points OpenSSL at the system's CA certificates."""

from typing import Dict, Set

from sokketter._certificates import CERTIFICATE_FILES, use_system_certificates

DEBIAN = "/etc/ssl/certs/ca-certificates.crt"
FEDORA = "/etc/pki/tls/certs/ca-bundle.crt"


def _exists(files: Set[str]):
    return lambda path: path in files


def test_debian_and_ubuntu_get_their_bundle() -> None:
    environ: Dict[str, str] = {}

    chosen = use_system_certificates(environ, "linux", _exists({DEBIAN}))

    assert chosen == DEBIAN
    assert environ == {"SSL_CERT_FILE": DEBIAN}


def test_the_first_existing_file_wins() -> None:
    environ: Dict[str, str] = {}

    use_system_certificates(environ, "linux", _exists({FEDORA, CERTIFICATE_FILES[-1]}))

    assert environ == {"SSL_CERT_FILE": FEDORA}


def test_a_file_chosen_by_the_user_is_kept() -> None:
    environ = {"SSL_CERT_FILE": "/home/user/ca.pem"}

    assert use_system_certificates(environ, "linux", _exists({DEBIAN})) is None
    assert environ == {"SSL_CERT_FILE": "/home/user/ca.pem"}


def test_a_folder_chosen_by_the_user_is_kept() -> None:
    environ = {"SSL_CERT_DIR": "/home/user/certs"}

    assert use_system_certificates(environ, "linux", _exists({DEBIAN})) is None
    assert environ == {"SSL_CERT_DIR": "/home/user/certs"}


def test_nothing_is_set_without_a_known_file() -> None:
    environ: Dict[str, str] = {}

    assert use_system_certificates(environ, "linux", _exists(set())) is None
    assert environ == {}


def test_other_systems_are_left_alone() -> None:
    for platform in ("win32", "darwin"):
        environ: Dict[str, str] = {}

        assert use_system_certificates(environ, platform, _exists({DEBIAN})) is None
        assert environ == {}
