"""Blocking library calls release the GIL, so other Python threads run while they wait.

The interpreter's switch interval is set so long that the main thread gives up the GIL only when
a call releases it; a counter thread can then advance during a call only if the call released it.
"""

import os
import subprocess
import sys
import textwrap

import pytest

SCRIPT = """
import sys, threading, time
import sokketter
from sokketter import DeviceFilter, EnumerationStatus

USB_ONLY = DeviceFilter(usb=True, ethernet=False)
count = 0
running = True

def counter():
    global count
    while running:
        count += 1
        time.sleep(0)

def measure(call):
    before = count
    started = time.perf_counter()
    call()
    return count - before, time.perf_counter() - started

sokketter.initialize()
thread = threading.Thread(target=counter, daemon=True)
thread.start()
while count == 0:
    time.sleep(0.001)
sys.setswitchinterval(30)
# The counter thread may still wait for the GIL under the old interval; this lets it run once, so
# that its next wait uses the long one.
time.sleep(0.05)

ticks, seconds = measure(lambda: sokketter.devices(USB_ONLY))
print("devices", ticks, seconds)

# Measured once the search runs: deinitialize() drops a search that has not started yet.
running_search = threading.Event()
sokketter.start_device_search(USB_ONLY, None, lambda status: running_search.set())
running_search.wait(10)
ticks, seconds = measure(sokketter.deinitialize)
print("deinitialize", ticks, seconds)

sys.setswitchinterval(0.005)
running = False
"""

# Shorter calls may end before the counter thread is scheduled at all.
MINIMUM_SECONDS = 0.02


def _measurements() -> dict:
    environment = dict(os.environ)
    environment.pop("LIBSOKKETTER_TEST_DEVICE_NUMBER", None)
    process = subprocess.run(
        [sys.executable, "-c", textwrap.dedent(SCRIPT)],
        env=environment,
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert process.returncode == 0, process.stdout + process.stderr

    measurements = {}
    for line in process.stdout.splitlines():
        name, ticks, seconds = line.split()
        measurements[name] = (int(ticks), float(seconds))
    return measurements


@pytest.fixture
def measurements() -> dict:
    # Function scope: it must run after the autouse fixture points the storage at a temporary
    # folder, never at the real one.
    return _measurements()


@pytest.mark.parametrize("call", ["devices", "deinitialize"])
def test_other_threads_run_during_the_call(measurements: dict, call: str) -> None:
    ticks, seconds = measurements[call]
    if seconds < MINIMUM_SECONDS:
        pytest.skip(f"{call}() took only {seconds * 1000:.1f} ms")

    assert ticks > 0, f"{call}() held the GIL for {seconds * 1000:.1f} ms"
