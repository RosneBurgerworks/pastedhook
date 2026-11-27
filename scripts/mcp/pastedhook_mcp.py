#!/usr/bin/env python3
"""MCP server bridging stdio to a running pastedhook debug socket.

Hand-rolled JSON-RPC rather than the `mcp` SDK so there is nothing to pip
install. Everything it exposes is read-only; the cheat refuses anything else.
"""

import glob
import json
import os
import socket
import sys

PROTOCOL_VERSION = "2024-11-05"
SOCKET_TIMEOUT_S = 5.0


def candidate_sockets():
    paths = []
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime:
        paths += glob.glob(os.path.join(runtime, "pastedhook-debug-*.sock"))
    paths += glob.glob("/tmp/pastedhook-debug-*.sock")
    return sorted(set(paths))


class Client:
    def __init__(self):
        self.path = None

    def resolve(self):
        if self.path and os.path.exists(self.path):
            return self.path
        found = candidate_sockets()
        if not found:
            raise RuntimeError(
                "no running pastedhook with the debug server found. "
                "Build with ./install-all --debug-server and inject it."
            )
        # With several injected processes, the caller picks with select_process.
        self.path = found[0]
        return self.path

    def call(self, method, params):
        path = self.resolve()
        request = json.dumps({"id": 1, "method": method, "params": params}) + "\n"
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                sock.settimeout(SOCKET_TIMEOUT_S)
                sock.connect(path)
                sock.sendall(request.encode())
                buffer = b""
                while b"\n" not in buffer:
                    chunk = sock.recv(65536)
                    if not chunk:
                        break
                    buffer += chunk
        except OSError as exc:
            self.path = None
            raise RuntimeError(f"cannot reach {path}: {exc}") from exc

        if not buffer.strip():
            raise RuntimeError("debug server closed the connection without replying")

        reply = json.loads(buffer.split(b"\n")[0].decode())
        if not reply.get("ok"):
            # Surfaced verbatim: the timeout text names its own likely cause.
            raise RuntimeError(reply.get("error", "unknown error"))
        return reply.get("result", {})


CLIENT = Client()

ADDRESS = {"type": "string", "description": "Address, decimal or 0x-prefixed"}

TOOLS = [
    ("ping", "Liveness, pid, current map, and whether the hack is active.", {}),
    ("list_settings", "Every registered setting with its type, value and default.", {}),
    ("get_setting", "One setting by name.",
     {"name": {"type": "string", "description": "Setting name, e.g. visual.render-local-zoomed"}}),
    ("list_commands", "Every registered cat command with its help text.", {}),
    ("module_info", "Loaded modules with base address and size.", {}),
    ("log_tail", "Last N lines of this process's cathook log.",
     {"lines": {"type": "integer", "description": "How many lines (default 100, max 1000)"}}),
    ("read_memory", "Read up to 4096 bytes, returned as hex.",
     {"address": ADDRESS, "length": {"type": "integer", "description": "Bytes to read (default 64, max 4096)"}}),
    ("read_vtable_slot", "Read one vtable slot. By default treats `pointer` as an object and dereferences it first.",
     {"pointer": ADDRESS,
      "slot": {"type": "integer", "description": "Slot index"},
      "dereference": {"type": "boolean", "description": "False if `pointer` is already a vtable"}}),
    ("local_player", "Local player state including its raw entity pointer.", {}),
    ("list_entities", "All valid cached entities with their raw pointers.", {}),
    ("entity_info", "One entity in detail, including its vtable pointer.",
     {"index": {"type": "integer", "description": "Entity index"}}),
    ("player_list", "All cached players with name, steamid, team, health and pointer.", {}),
    ("weapon_info", "Active weapon: ids, clip, next attack time and whether it can fire.", {}),
    ("get_convar", "Read a game convar as string, float and int.",
     {"name": {"type": "string", "description": "Convar name, e.g. sv_gravity"}}),
    ("resolve_address", "Which module an address is in, and its offset. Inverse of module_info.",
     {"address": ADDRESS}),
    ("find_pattern", "Masked byte-pattern search in a module's executable pages. "
                     "Costs tens of ms, so it is metered to one per frame.",
     {"module": {"type": "string", "description": "Substring of the module path, e.g. client.so"},
      "pattern": {"type": "string", "description": 'Hex bytes with ? wildcards, e.g. "48 8B ? ? 48 85 C0"'},
      "limit": {"type": "integer", "description": "Max matches (default 16, max 256)"}}),
]


def tool_schemas():
    schemas = []
    for name, description, properties in TOOLS:
        schemas.append({
            "name": name,
            "description": description,
            "inputSchema": {"type": "object", "properties": properties},
        })
    schemas.append({
        "name": "select_process",
        "description": "List debug sockets, or pick one when several pastedhook processes are injected.",
        "inputSchema": {"type": "object", "properties": {
            "path": {"type": "string", "description": "Socket path to use; omit to list"}}},
    })
    return schemas


def call_tool(name, arguments):
    if name == "select_process":
        path = arguments.get("path")
        if path:
            CLIENT.path = path
            return {"selected": path}
        return {"available": candidate_sockets(), "current": CLIENT.path}
    if name not in {tool[0] for tool in TOOLS}:
        raise RuntimeError(f"unknown tool: {name}")
    return CLIENT.call(name, arguments)


def respond(message_id, result=None, error=None):
    message = {"jsonrpc": "2.0", "id": message_id}
    if error is not None:
        message["error"] = {"code": -32000, "message": error}
    else:
        message["result"] = result
    sys.stdout.write(json.dumps(message) + "\n")
    sys.stdout.flush()


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            continue

        method = message.get("method")
        message_id = message.get("id")

        if method == "initialize":
            respond(message_id, {
                "protocolVersion": PROTOCOL_VERSION,
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "pastedhook", "version": "1.0.0"},
            })
        elif method == "tools/list":
            respond(message_id, {"tools": tool_schemas()})
        elif method == "tools/call":
            params = message.get("params", {})
            try:
                result = call_tool(params.get("name"), params.get("arguments") or {})
                respond(message_id, {
                    "content": [{"type": "text", "text": json.dumps(result, indent=2)}]
                })
            except Exception as exc:  # surfaced to the model as a tool error
                respond(message_id, {
                    "content": [{"type": "text", "text": f"error: {exc}"}],
                    "isError": True,
                })
        elif message_id is not None:
            respond(message_id, error=f"unknown method: {method}")
        # notifications (no id) need no reply


if __name__ == "__main__":
    main()
