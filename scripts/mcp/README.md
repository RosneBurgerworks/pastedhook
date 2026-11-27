# pastedhook debug MCP server

Read-only access to a running pastedhook's live state, so debugging questions
stop costing a rebuild-test-read-logs cycle.

Everything it exposes is read-only. It cannot change a setting, run a command,
write memory, or call a game function.

## Build

The server is compiled out by default. Enable it:

```sh
./install-all --debug-server
```

Without the flag the build is unchanged, and the flag is passed to CMake
explicitly either way, so a previous `--debug-server` build cannot linger in the
CMake cache.

## Register the adapter

```sh
claude mcp add pastedhook -- python3 /home/sunny/pastedhook/scripts/mcp/pastedhook_mcp.py
```

No pip install: the adapter speaks JSON-RPC over stdio directly.

## Use

Inject pastedhook as usual. On startup the log records the socket:

```
debugserver: listening on /tmp/pastedhook-debug-1000-12345.sock
```

The socket is per-process and mode `0600`. With several injected processes, the
`select_process` tool lists them and picks one.

It lives in `/tmp` on purpose. The game runs inside the Steam Linux Runtime
container, whose `$XDG_RUNTIME_DIR` is the same path string as the host's but a
different mount — a socket created there is invisible outside the container.
`/tmp` is bind-mounted from the host, which is also why the cathook log is
readable from outside.

## Tools

| Tool | What it answers |
|---|---|
| `ping` | pid, current map, whether the hack is active |
| `list_settings` / `get_setting` | every rvar with type, value and default |
| `list_commands` | every cat command and its help |
| `module_info` | loaded modules with base address and size |
| `read_memory` | up to 4096 bytes as hex |
| `read_vtable_slot` | one vtable slot, dereferencing an object pointer by default |
| `local_player` | class, team, health, origin, conditions, zoom, thirdperson, raw pointer |
| `list_entities` | every cached entity with its raw pointer |
| `entity_info` | one entity in detail, including its vtable pointer |
| `player_list` | all players with name, steamid, team, health, pointer |
| `weapon_info` | active weapon ids, clip, next attack time, whether it can fire |
| `get_convar` | read a game convar as string, float and int |
| `resolve_address` | which module an address is in, and its offset |
| `find_pattern` | masked byte-pattern search in a module's executable pages |
| `log_tail` | last N lines of this process's cathook log |
| `select_process` | list or choose among several injected processes |

`local_player` and `list_entities` return raw entity pointers so they compose
with `read_memory` and `read_vtable_slot` — reading an entity's vtable slot is
the query that cracked the scoped-body bug, and it needs the pointer.

`find_pattern` scans the module's already-mapped executable pages directly
rather than going through `gSignatures`. That is deliberate: the existing helper
logs `THIS IS SERIOUS: Could not locate signature` on every miss, so probing
patterns through it would fill the cathook log with fabricated alarms — the same
log used to audit signatures after a game update — and it shares a lazily
initialised mmap cache with the game thread's own lookups.

A scan costs tens of milliseconds, so it is metered to one per frame.

It scans **live memory**, which differs from the file wherever cathook has
hooked something: a detour replaces the first bytes of a function with
`E9 <rel32>`, so a signature anchored on a hooked prologue will not match. The
address is still right — read a little past the patch to confirm.

Two things it gets right that are easy to get wrong: a module's own
`MAP_SHARED` scratch mapping (CSignature makes one per module, often *below*
the real ELF load) is excluded when computing the base, and adjacent executable
mappings are merged before scanning, since a module's text arrives as dozens of
separate mappings and a match could otherwise straddle a seam.

## Not implemented yet

`get_netvar`. `netvar_tree::get_offset` inserts a null node for an unknown table
name, so a read-only query would mutate shared state, and proxy-backed props
need the displacement-decoded offset the cheat actually uses rather than
`m_Offset`. Reporting a different number from the one the cheat uses would be
worse than reporting none.

## If a query times out

```
game thread not servicing requests - hack enabled and in a map?
```

In a graphics build the queue is drained from `EC::Paint`, which only runs while
`isHackActive()`. With the hack disabled, during level load, or outside a map,
nothing drains and requests time out after 2s. A textmode build drains on a
50 ms timer regardless.
