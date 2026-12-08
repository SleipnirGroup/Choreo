import ctypes
import json
import subprocess
import sys

if sys.platform == "win32":
    ctypes.windll.kernel32.SetErrorMode(0x8003)


def frame(message):
    body = json.dumps(message, separators=(",", ":")).encode("utf-8")
    return b"Content-Length: " + str(len(body)).encode("ascii") + b"\r\n\r\n" + body


mode = sys.argv[2] if len(sys.argv) > 2 else "round-trip"
if mode == "invalid-frame":
    process = subprocess.run(
        [sys.argv[1]],
        input=b"Content-Length: 1048577\r\n\r\n",
        capture_output=True,
        timeout=30,
        check=False,
    )
    assert process.returncode != 0, "Oversized messages must be rejected"
    assert b"Content-Length" in process.stderr, "Framing errors must be reported"
    sys.exit(0)
if mode == "invalid-json":
    process = subprocess.run(
        [sys.argv[1]],
        input=b"content-length: 1\r\n\r\n{",
        capture_output=True,
        timeout=30,
        check=False,
    )
    assert process.returncode == 0, "Malformed JSON should not crash the server"
    _, separator, body = process.stdout.partition(b"\r\n\r\n")
    assert separator and json.loads(body)["error"]["code"] == -32700, (
        "Malformed JSON must return a JSON-RPC parse error"
    )
    sys.exit(0)
if mode != "round-trip":
    raise ValueError(f"Unknown test mode: {mode}")


messages = [
    {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}},
    {
        "jsonrpc": "2.0",
        "id": 2,
        "method": "expression/setVariables",
        "params": {
            "variables": [{"id": "distance", "name": "distance", "expression": "2 m"}]
        },
    },
    {
        "jsonrpc": "2.0",
        "id": 3,
        "method": "expression/analyze",
        "params": {"expression": "distance + 1 m"},
    },
    {"jsonrpc": "2.0", "id": 4, "method": "shutdown", "params": {}},
    {"jsonrpc": "2.0", "method": "exit", "params": {}},
]
process = subprocess.run(
    [sys.argv[1]],
    input=b"".join(map(frame, messages)),
    capture_output=True,
    timeout=30,
    check=False,
)
if process.returncode:
    raise AssertionError(
        f"Expression server failed: {process.stderr.decode(errors='replace')}"
    )
output = process.stdout
responses = []
while output:
    header, separator, output = output.partition(b"\r\n\r\n")
    if not separator or not header.startswith(b"Content-Length: "):
        raise AssertionError("Invalid LSP response framing")
    length = int(header[len(b"Content-Length: ") :])
    if len(output) < length:
        raise AssertionError("Truncated LSP response")
    responses.append(json.loads(output[:length]))
    output = output[length:]
by_id = {response["id"]: response for response in responses}
assert by_id[3]["result"]["preview"]["value"] == 3, (
    "Analysis should use the configured variables"
)
