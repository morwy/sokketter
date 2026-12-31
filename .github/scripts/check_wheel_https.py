"""Checks that the installed sokketter package can make an HTTPS request (the update check).

Passes when the TLS connection works: the update check finished, or the server answered with an
HTTP status code (GitHub's API often answers 403 to shared CI runners, which are rate limited).
Fails on a TLS or connection error (curl reports "failed with error <text> [<code>]"), or when
nothing happens within the time limit.
"""

import re
import sys
import threading
import time
from typing import List

import sokketter
from sokketter import LoggingLevel, LogMessage, Settings

TIMEOUT_SECONDS = 30
ANSWERED = re.compile(r"failed with status code \d+")
FAILED = re.compile(r"failed with error .* \[\d+\]")


def main() -> int:
    messages: List[str] = []
    changed = threading.Event()

    def keep(message: LogMessage) -> None:
        messages.append(message.message)
        changed.set()

    sokketter.set_settings(Settings(LoggingLevel.ERR, keep))
    with sokketter.session():
        sokketter.check_for_update_async()
        deadline = time.monotonic() + TIMEOUT_SECONDS
        while time.monotonic() < deadline:
            status = sokketter.last_update_check_status()
            if status.checked_at:
                print(f"update check finished: {status}")
                return 0
            for text in messages:
                if FAILED.search(text):
                    print(f"HTTPS failed: {text}")
                    return 1
                if ANSWERED.search(text):
                    print(f"the server answered, so TLS works: {text}")
                    return 0
            changed.wait(0.5)
            changed.clear()

    print(f"no answer within {TIMEOUT_SECONDS} s; library errors: {messages}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
