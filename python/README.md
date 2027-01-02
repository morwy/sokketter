# sokketter for Python

Python bindings of [libsokketter](https://github.com/morwy/sokketter): find Energenie and Gembird
power strips on USB and the network, and switch their sockets.

```
pip install sokketter
```

Wheels exist for CPython 3.8 to 3.15 on Windows (x86_64; ARM64 from 3.11), macOS 15 and later
(Intel and Apple silicon) and Linux with glibc 2.28 or later (x86_64, aarch64). Nothing else is
needed: no Qt and no compiler.

## Example

```python
import sokketter

with sokketter.session():
    for strip in sokketter.devices():
        print(strip.info().settings.name, strip.info().id)
        strip.power(0, True)          # sockets are counted from 0
        print(strip.power_state(0))   # True
```

- `sokketter.session()` starts the library and stops it again; `initialize()` and
  `deinitialize()` do the same by hand. Use the library inside a session. Only one session is
  open at a time: starting a second one raises `RuntimeError`.
- An operation that does not succeed raises `sokketter.OperationError`; its `result` is a
  `sokketter.OperationResult`. A change that took effect but could not be saved raises
  `sokketter.NotSavedError`.
- `strip.info()` reads a snapshot: identity, connection, authentication and settings. Changing
  the snapshot does not change the strip; change the settings with `strip.apply()`:

  ```python
  settings = strip.info().settings
  settings.sockets[0].name = "Lamp"
  strip.apply(settings)
  ```

- Network strips that need a password: `strip.log_in("password")`. The password is stored by the
  library, and never logged.

## Searching in the background

```python
def on_devices(strips):
    print([strip.info().settings.name for strip in strips])

def on_status(status):
    print(status)                      # e.g. "Looking for the new USB devices"

with sokketter.session():
    sokketter.start_device_search(sokketter.DeviceFilter(), on_devices, on_status)
    ...
```

The callbacks run on the library's search thread. An exception they raise is logged to the
`sokketter` logger. Do not call `deinitialize()` or leave `session()` from inside a callback: that
raises `RuntimeError`, as it would wait for the search that runs the callback.

## Logging

```python
import logging

logging.basicConfig(level=logging.DEBUG)
sokketter.set_settings(sokketter.Settings(
    logging_level=sokketter.LoggingLevel.DEBUG,
    logging_callback=sokketter.forward_to_logging(),
))
```

Library messages reach the callback on a thread named `sokketter-log`, and only those at or above
the level currently set: after a change, messages that were logged before it and still wait are
filtered by the new level. If more than 10 000
messages wait at once, newer ones are dropped, and a message says how many.

## Linux

USB access needs the udev rules from
[udev-rules/](https://github.com/morwy/sokketter/tree/main/udev-rules). HTTPS (the update check)
uses the system's CA certificates. The wheels bring their own OpenSSL, so on import the package
sets `SSL_CERT_FILE` to the system's certificate bundle (for example
`/etc/ssl/certs/ca-certificates.crt`), unless `SSL_CERT_FILE` or `SSL_CERT_DIR` is already set.
The variable applies to the whole Python process; set one of them yourself if your certificates
are in an unusual place.

## Leaving the interpreter

At exit, the package starts no further search callbacks and waits up to 5 seconds for search
callbacks and library calls that are still running, then stops the library, which waits for a
device search that is running (a network search can take tens of seconds). If they are still
running after 5 seconds:

- on Windows, the library is left running and the process exits without waiting for them;
- on Linux and macOS, the process waits for the search callbacks however long they take, so a
  callback that never returns keeps it from exiting.

Either way, a library call that is still running is not waited for, and the library is not stopped
while it runs. While a session is open, the package logs a warning about the callbacks or calls
that are still running; on Linux and macOS it also does so for callbacks without a session.

Stop using the library from daemon threads before the interpreter exits, and do not let a search
callback wait for something that only the main program would do.
