"""Minimal MCP client for the sokketter GUI's built-in MCP server.

Usage:
    python -I mcp_client.py init                       # initialize, print server info
    python -I mcp_client.py tools                      # list tools and their input schemas
    python -I mcp_client.py <tool> '<json arguments>'  # call a tool, print its text content
Options:
    --port N        server port (default 48765)
    --png FILE      save an image result (screenshot tool) to FILE

Exit code: 0 on success, 1 when the tool reports an error, 2 on a JSON-RPC error.
"""

import base64
import json
import sys
import urllib.request

port = 48765
png = None
args = sys.argv[1:]
if "--port" in args:
    i = args.index("--port")
    port = int(args[i + 1])
    del args[i : i + 2]
if "--png" in args:
    i = args.index("--png")
    png = args[i + 1]
    del args[i : i + 2]

if not args:
    print(__doc__)
    sys.exit(2)

URL = f"http://127.0.0.1:{port}/mcp"


def post(payload):
    request = urllib.request.Request(
        URL,
        data=json.dumps(payload).encode(),
        headers={
            "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream",
        },
    )
    with urllib.request.urlopen(request, timeout=120) as response:
        body = response.read().decode()
    return json.loads(body) if body else None


def initialize():
    result = post(
        {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "test-release-package", "version": "1"},
            },
        }
    )
    post({"jsonrpc": "2.0", "method": "notifications/initialized"})
    return result


if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

if args[0] == "init":
    print(json.dumps(initialize(), indent=1))
    sys.exit(0)

initialize()

if args[0] == "tools":
    tools = post({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})["result"]["tools"]
    for tool in tools:
        print(tool["name"], json.dumps(tool["inputSchema"].get("properties", {})))
    sys.exit(0)

arguments = json.loads(args[1]) if len(args) > 1 else {}
response = post(
    {
        "jsonrpc": "2.0",
        "id": 3,
        "method": "tools/call",
        "params": {"name": args[0], "arguments": arguments},
    }
)
if "error" in response:
    print("ERROR", json.dumps(response["error"]))
    sys.exit(2)

result = response["result"]
for content in result.get("content", []):
    if content.get("type") == "text":
        print(content["text"])
    elif content.get("type") == "image" and png:
        with open(png, "wb") as file:
            file.write(base64.b64decode(content["data"]))
        print("saved", png)
sys.exit(1 if result.get("isError") else 0)
