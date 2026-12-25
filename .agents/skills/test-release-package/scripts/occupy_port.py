"""Holds a TCP port on the IPv4 and IPv6 loopback interfaces, so that the GUI's MCP server cannot
listen on it (TESTING.md UI-FUN-12).

Usage:
    python -I occupy_port.py <port> <seconds>
"""

import socket
import sys
import time

if len(sys.argv) != 3:
    print(__doc__)
    sys.exit(2)

port = int(sys.argv[1])
ipv4 = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
ipv4.bind(("127.0.0.1", port))
ipv4.listen()
ipv6 = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
ipv6.bind(("::1", port))
ipv6.listen()
print("occupying", port, flush=True)
time.sleep(int(sys.argv[2]))
