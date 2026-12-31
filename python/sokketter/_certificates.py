"""Points OpenSSL at the system's CA certificates on Linux.

The Linux wheels are built on manylinux (AlmaLinux) and bundle its OpenSSL, which looks for
certificates under /etc/pki/tls. Other distributions keep them elsewhere (Debian and Ubuntu in
/etc/ssl/certs), so without this every HTTPS request of the library fails there. OpenSSL reads
SSL_CERT_FILE whenever it loads its default paths, so setting it before the first request is
enough.
"""

import os
import sys
from typing import Callable, MutableMapping, Optional

# The bundle of each major distribution family, most common first.
CERTIFICATE_FILES = (
    "/etc/ssl/certs/ca-certificates.crt",  # Debian, Ubuntu, Arch, Gentoo, Alpine
    "/etc/pki/tls/certs/ca-bundle.crt",  # Fedora, RHEL, AlmaLinux, Rocky
    "/etc/ssl/ca-bundle.pem",  # openSUSE, SLES
    "/etc/ssl/cert.pem",  # others
)


def use_system_certificates(
    environ: MutableMapping[str, str] = os.environ,
    platform: str = sys.platform,
    exists: Callable[[str], bool] = os.path.isfile,
) -> Optional[str]:
    """Sets SSL_CERT_FILE to the first existing system bundle, on Linux only and only when the
    user has set neither SSL_CERT_FILE nor SSL_CERT_DIR. Returns the file it set, if any."""
    if not platform.startswith("linux"):
        return None
    if "SSL_CERT_FILE" in environ or "SSL_CERT_DIR" in environ:
        return None

    for path in CERTIFICATE_FILES:
        if exists(path):
            environ["SSL_CERT_FILE"] = path
            return path
    return None
