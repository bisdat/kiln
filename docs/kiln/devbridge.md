# kiln-devbridge (a developer tool, never shipped)

`native/spikes/devbridge/`. A plugin that lets a script talk to a running game over a named pipe, in the line protocol of
EMF's debug bridge (protocol 1): `hello`, `state`, `wait`, `log`, `mods`, `console`, `quit`. It is for people who build
and test Kiln and its mods. It is **not** part of any release, a player never gets it, and it is off unless two switches
are set.

It uses only what Kiln already offers: `KilnApi`, the any-thread calls of `kiln.client`, `kiln.players` and `kiln.time`,
Kiln's own files under `kiln/`. It reads and writes no game memory and adds no service, no ABI slot and no hook.

## Build and place it
Not built by default, not in `bin/plugins/`, so `tools/package/stage.sh`, `tools/deploy-server.sh` and
`tools/release` never pick it up. (It lives in `native/spikes/`, not `native/plugins/`, because stage.sh fails a release
build for any folder under `native/plugins/` without a `bin/plugins/kiln-<name>.dll`.)

```sh
native/build.sh kiln-devbridge          # or: cmake --build <build> --target kiln-devbridge
# -> <build>/bin/tests/devbridge/kiln-devbridge.dll
```
Copy the DLL to `<game>/kiln/plugins/` by hand (a drop-in; Kiln loads it with the other plugins). Remove it when you are
done. Tests: `native/spikes/devbridge/tests/run.sh` (Linux, no game) and the Windows executables below.

## The two switches
Nothing at all happens (no thread, no pipe, no file) unless **both** hold:
1. `<game>/kiln/kiln.json` has `"developer_debugging": true` (read as the core reads it: the top level, then the
   `"client"` or `"server"` section of this process replaces it; comments are allowed; a value that is not true or false is
   ignored). The same key makes the core write `kiln/state/debug/<pid>.json` for `kiln debug`
   ([modding/debugging.md](modding/debugging.md)).
2. The file `<game>/kiln/control/devbridge.on` exists and is a plain file (a folder, a symlink, a junction or a dangling
   link does not switch it on).

With one of them missing, kiln.log has one line that says which (`dev bridge: off (...)`), and the capability row
`devbridge.bridge` (`kiln.caps`) is unavailable for `policy` with the same words. When it runs, the row is available and
kiln.log says `dev bridge: on, pipe ...` as a warning, so a log never hides that it was on.

## The pipe and the info file
- Pipe: `\\.\pipe\kiln-bridge-<pid>`, the game's process id.
- Info file: `<game>/kiln/state/devbridge.txt` (`KILN_PATH_STATE`), written when the bridge starts and removed at a clean
  unload and at a normal exit of the process (`std::atexit`): lines `pipe=<name>`, `pid=<pid>`, `protocol=1`. A killed game leaves it behind: a client checks that `pid`
  runs and that the pipe's server process is that pid.
- One JSON object per line, UTF-8. Request `{"id": 1, "cmd": "hello", ...}` (`id` a number or a string up to 200 bytes).
  Reply `{"id": 1, "ok": true, ...}` or `{"id": 1, "ok": false, "code": "...", "error": "plain words"}`. Codes:
  `timeout`, `busy`, `unavailable`, `bad_request`, `unknown_command`, `refused`. Pushed events are `{"event": "log", ...}`.

## Commands
`hello` lists exactly these; any other command (`screenshot`, `mod_key`, `events`, `load_world`, `join`) is
`unknown_command`.

| cmd | request | reply (besides `id`, `ok`) |
|---|---|---|
| `hello` | | `emf` and `kiln` (Kiln's version; `emf` keeps EMF's field name), `bridge`, `api` (ABI version), `game_build` (`"sha256:<16 hex>"` of the exe, `"unknown"` without one), `exe_sha256`, `verified`, `hooks_enabled`, `process` (`client` or `dedicated server`), `pid`, `protocol` 1, `commands`, `events` (always `[]`), `max_clients` 8 |
| `state` | | `side`, `world{status, kind, tick, generation, time_of_day_h}`, `character{storage: "unknown"}`, `player{id, position{x,y,z}}` or `null`, `ticks{server{steps}, client{steps}}`, `log_seq`. Fields Kiln cannot answer are left out, never guessed |
| `wait` | `for`: `world`, `player` or `log`; `timeout_ms` (default 30000, up to 600000); for `log`: `match` (text), `since` (a line number; default: only lines from now on) | `{}`; for `log` also `seq`, `line`. Error `timeout` |
| `log` | `since` (line number), `max` (1-5000; 100, or 1000 with `since`), `follow` (true/false) | `lines[{seq, line}]`, `last`, `more`, `missed` (lines that fell out of the ring), `following`. With `follow`, `{"event":"log","seq":N,"line":"..."}` lines are pushed |
| `mods` | | `mods[{id, name, version, status, enabled, reason, source, engine, side}]`, `sources{"mods.json", "emf.json"}` |
| `console` | `text` (one line, up to 2000 bytes), `timeout_ms` (default 10000, up to 120000) | `status` (`ran`, `unknown`, `refused`, `needs_world`, `crashed`), `output[]`, `command_ok`, `error`, `running`, `truncated`, `log_seq`. Error `timeout` |
| `quit` | | `quitting: true`; then `WM_CLOSE` to the game's window 300 ms later. Refused on a dedicated server |

**state** comes from `KilnApi.session()` and from `kiln.client` (the local player), `kiln.players` (the position of the
last scan) and `kiln.time` (the clock; the client's own on a game client). `world.status` is `none` (booting, menu,
loading) or `running`; Kiln cannot tell "loading" from "menu". `world.kind` is `server` (this game hosts), `client`
(joined another machine) or `dedicated`. `tick` is the server world's steps since boot (the client world's, without one).
`wait for player` is the local player on a client, any player in game on a server.

**log** follows `kiln/logs/kiln.log` (Kiln's own lines, mods' lines and the game's) with the plugin's worker: every
100 ms it reads what was added, into a ring of the last 5000 lines with numbers 1, 2, 3 ... for this process. A last line
that is not finished waits for its newline; a line over 16 KiB is cut and says so; bytes that are not UTF-8 go out as
U+FFFD. The core renames `kiln.log` to `kiln.prev.log` and starts a new file at every start: when the file is replaced
or gets shorter, the new one is read from its start and the numbers go on. A log over 4 MiB at the time the bridge
starts is read from its last 4 MiB. (`KilnApi.subscribe_log` would give only the game's lines.)

**mods** reads `kiln/state/mods.json` (managed mods: `status` is its `state`) and `kiln/state/emf.json` (kiln-emf's mods).
A file that is missing, half written, not JSON or over 4 MiB adds nothing and is named in `sources`.

**console** is the console folder ([commands.md](commands.md#console-folder-and-kilnctl-cmd)): the plugin writes
`kiln/control/console/devbridge-<pid>-<n>.cmd` (through a temporary file and a rename), Kiln.Chat reads and deletes it on
its service tick and writes `devbridge-<pid>-<n>.result.json`, the plugin reads it, deletes it and answers. Lines run as the
console, and as the host's character in a hosted game once it is in the world. A line that starts with `//` (a comment for
the folder) or `#` (a directive) is refused with `bad_request`. Statuses, as far as the result file lets the plugin tell:

| status | when |
|---|---|
| `ran` | the command ran; `command_ok` says whether it ended without an error (`error` then says why not), `running: true` when an async handler had not finished |
| `unknown` | no such command (`found: false`) |
| `refused` | denied, canceled by an event handler, or the arguments did not parse |
| `crashed` | the folder caught an exception from the command |
| `needs_world` | no world steps: there is none (answered at once, no file is written) or the folder was not read within `timeout_ms` (a paused game does not step; the file is taken back, so it cannot run later) |

A line Kiln took but did not answer in time is a `timeout` error; its result file is deleted when it appears (for 10
minutes). Files `devbridge-*` left by an earlier run are removed at start. Eight console lines per client may wait.

## Limits (EMF's, unchanged)
A request line up to 64 KiB, a reply or event line up to 1 MiB, 8 clients, 8 requests waiting per client, 5 bad lines in a
row (a line over the limit counts) or a line left unfinished for 30 s end the connection. A client that does not read is
dropped from events at 2 MiB waiting and disconnected at 8 MiB. 5000 log lines in the ring.

## Security (the same code as EMF's pipe server)
- The pipe's security descriptor `D:P(D;;GA;;;NU)(A;;GA;;;<your SID>)(A;;GA;;;SY)S:(ML;;NWNR;;;<your integrity level>)`:
  network logons denied, only this Windows user and SYSTEM allowed, nothing inherited, and a mandatory label that keeps a
  lower-integrity process of the same user out.
- `PIPE_REJECT_REMOTE_CLIENTS`; the first instance is created with `FILE_FLAG_FIRST_PIPE_INSTANCE`, so the bridge does not
  start if another process holds the name, and when the last instance is gone the next one is again a first instance (if
  another process took the name meanwhile, the bridge stops instead of joining it).
- Each connecting client's process token is checked again: the same user, an integrity level at least the game's.
- The thread catches C++ exceptions and hardware faults: a fault stops the bridge, never the game.
- Fail closed, Kiln's additions to the ported code: if Kiln cannot name a folder the bridge needs (`kiln`, `kiln/control`,
  `kiln/logs`), or names a relative path, the bridge stays off and kiln.log says so; it never falls back to the game's current
  directory. If this process's integrity level cannot be read, the pipe is not created (it would have no mandatory label) and
  a connecting client is refused. kiln.json, the state files, `kiln.log`, the console result files and the files the plugin
  writes (`devbridge.txt` and the console `.cmd` files, with their `.tmp`) are opened without following links and refused
  when what is open is a folder or a reparse point; the console folder itself must not be a link; the start-up sweep skips
  folders and links named like stale files.
- It is a developer tool: it can run console commands and ask the game to close. Do not leave the marker file in a
  folder you give to anyone.

## What differs from EMF's bridge
- No `screenshot`, `mod_key`, `events`, `load_world`, `join`; `events` in `hello` is empty.
- `state` has no health, HUD, hooks or overlay; `character.storage` is `"unknown"`; `world.status` has no `loading`.
- `console` has no `settle_ms` (a request that sends it is not refused, it is ignored) and answers only while a world steps.
- `game_build` is a string (`sha256:<16 hex>`), not EMF's build number; `emf` carries Kiln's version.
- The log is `kiln.log` with the plugin's own numbers, not EMF's ring.
- The pipe is `kiln-bridge-<pid>` and the info file `kiln/state/devbridge.txt`.

## Using EMF's `tools/bridge/emf_bridge.py`
The client looks for `<game>\emf\bridge.txt` and the pipe `emf-bridge-<pid>`, so its own discovery (`Bridge()`,
`--game`, `--pid`) does not find this bridge, and it needs no change to talk to it: its `Bridge.from_file` takes a pipe
opened elsewhere and skips the discovery and the server check, so check the server yourself:

```python
import ctypes, msvcrt, emf_bridge as eb
from ctypes import wintypes
info = dict(l.split("=", 1) for l in open(r"<game>\kiln\state\devbridge.txt").read().splitlines() if "=" in l)
f = eb._open_pipe(info["pipe"], 10)
server = wintypes.ULONG(0)
ok = eb._k32.GetNamedPipeServerProcessId(wintypes.HANDLE(msvcrt.get_osfhandle(f.fileno())), ctypes.byref(server))
assert ok and server.value == int(info["pid"]), "not served by the game"
b = eb.Bridge.from_file(f, info["pipe"])
print(b.hello(), b.state(), b.console("time"), b.log(since=0))
```
`hello`, `state`, `console`, `mods`, `log`, `wait` and `quit` work as in EMF's client (`b.wait(...)`, `b.follow_log()`, ...);
its `shot`, `key`, `events` and `load_world` get `unknown_command`. A client change to find `kiln-bridge-<pid>` (a
`--bridge kiln` switch that reads `devbridge.txt`) would be a small patch in the EMF repo; none is made here.

## Tests
- `native/spikes/devbridge/tests/run.sh`: Linux host tests (g++, ASan and UBSan; doctest): JSON reader and writer, protocol
  framing and limits, log ring and the `kiln.log` tailer (rotation, partial last line, long lines, bad UTF-8), the console
  file contract, the switch decision, state and mods shaping, and the service against fake sources.
- `devbridge-pipe-test.exe` (`--target devbridge-pipe-test`, Windows): the pipe server with a stub service: hello, one
  owner per pipe name, over-long lines and five bad lines, 8 clients, the security descriptor as text and as read back from the
  live pipe, a low-integrity process kept out, no pipe without an integrity level and no client when ours cannot be read (a
  test seam, `set_own_integrity_for_tests`, replaces the lookup; the plugin never sets it).
- `devbridge-plugin-test.exe` (`--target devbridge-plugin-test`, Windows, next to `kiln-devbridge.dll`): the DLL loaded
  against a fake `KilnApi` in a scratch game folder: both switches, the info file, every command through the pipe, the console
  folder (played by the test), a rotated `kiln.log`, the unload, folders Kiln cannot name (the current directory is not
  touched), the marker, `kiln.json`, `kiln.log`, the info file and the console folder as folders and links (junctions;
  a reparse-point file; symlinks only where the account may create them, else the case says it was skipped), the sweep, and the
  info file taken away at a normal exit (a child process of the test). `DEVBRIDGE_HOLD_MS=<ms>` keeps it up for a client.

Run in the game once (client 1317040, a build of `main`): `hello`, `state`, `mods`, `log` and `console` in the main menu and in a hosted world, and `quit`.
