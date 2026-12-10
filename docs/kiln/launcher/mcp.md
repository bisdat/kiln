# AI assistants: the launcher's MCP server

The Kiln Launcher can let an AI assistant on the same computer (Claude Code, Claude Desktop, or any other MCP client)
work with Kiln the way its own pages do: read the status of each game, the mod profiles and library, the logs and crash
reports, what the support report finds, the servers on this PC, the save slots and the mod updates. It is an MCP server
(Model Context Protocol) inside the launcher, off by default, and it runs only while the launcher is open.

This is not the modding MCP server (`kiln mcp`, [../modding/mcp.md](../modding/mcp.md)), which answers questions about
Kiln's API for agents that write mods. This one works with the player's own installation.

## Turning it on

Settings > Advanced > AI assistants > **Let AI assistants manage Kiln**. That one switch turns on every tool the launcher
offers; off (the default), nothing listens. While it is on, the group also shows:

- **Access token**: hidden until Show, with Copy and **Rotate**. Rotate makes a new token at once; the old one is refused
  from the next request. Assistants set up with the buttons below need nothing new after a Rotate.
- **Connect an assistant**: **Copy for Claude Code** and **Copy for Claude Desktop** copy the setup to paste.

Switching it off closes the server and forgets the token. The next time it is switched on there is a new token.

## Connecting an assistant

Both buttons set the assistant up to start the launcher's program with `--mcp`. That process opens no window: it relays
the assistant's messages to the open launcher, reading the port and token from the endpoint file each time. The setup
holds no token, and it keeps working after a Rotate or a launcher restart.

**Claude Code** (the button copies this, with the launcher's real path):

```sh
claude mcp add --scope user kiln-launcher -- "C:\Users\you\AppData\Local\Kiln Launcher\kiln-launcher.exe" --mcp
claude mcp add --scope user kiln-launcher -- '/home/you/Applications/Kiln Launcher.AppImage' --mcp
```

**Claude Desktop**: add the copied entry to `claude_desktop_config.json` (Settings > Developer > Edit Config in Claude
Desktop), then restart Claude Desktop:

```json
{
  "mcpServers": {
    "kiln-launcher": {
      "command": "C:\\Users\\you\\AppData\\Local\\Kiln Launcher\\kiln-launcher.exe",
      "args": ["--mcp"]
    }
  }
}
```

**Other MCP clients**: a client that starts a program uses the same command and `--mcp`. A client that speaks Streamable
HTTP can use the address and token instead (they are in the endpoint file below):

```sh
claude mcp add --transport http kiln-launcher http://127.0.0.1:<port>/mcp --header "Authorization: Bearer <token>"
```

That setup holds the token, so it needs updating after a Rotate, and the port can change when it is taken at the next
start.

While the launcher is closed, or the switch is off, every request answers with an error that says so; the assistant
works again as soon as the launcher is open with the switch on.

## What it can do

Every tool calls the same code the launcher's buttons call. All of them only read in this version.

| Tool | What it answers |
|---|---|
| `status` | Start here: the launcher (version, data folder), each game (id, folder, build, running, Kiln and its version, the active profile, a Steam update), the servers on this PC, running tasks. With `game_id`: that game's whole status |
| `profiles_list` | The mod profiles |
| `profile_get` | One profile (`profile_id`): its mods in load order, on/off, versions |
| `mods_list` | The mod library, all kinds or one (`kind`) |
| `logs_list` | A game's or local server's logs (`game_id` or `server_id`), and launcher.log |
| `logs_read` | The end of one log, redacted: `file` from `logs_list`, `max_bytes` (default 32 KiB, at most 256 KiB), `lines`, `contains`, or `offset` to page |
| `crash_reports` | Kiln's crash reports of a game or local server, newest first |
| `diagnose` | What the support report finds (summary, findings, what to do) for a game, a local server, or the launcher and system; `full` adds the whole summary. Nothing is written or sent |
| `servers_list` | The servers the launcher knows; remote and rented ones are listed but stay in the launcher's own pages |
| `server_status`, `server_mods`, `server_backups` | A server on this PC (`server_id`): its state, its mods, its world backups |
| `saves_list` | A game's save slots |
| `updates_check` | Newer versions of the installed mods at their sources (GitHub, Nexus Mods), as Check for updates does; nothing is downloaded. `offline`: only what is remembered |
| `task_get` | A launcher task's progress and result (`task_id`, `wait_s` up to 60) |

Each answer is at most 200 KiB, each tool call at most 90 seconds. Tools that would change something (install, remove,
start a server) come in a later version under the same switch; see [Safety](#safety) for the rules they follow.

## What it never does

- Start the game.
- Hand out or use the Nexus Mods account or API key, web panel sign-ins, server passwords, or any secret setting.
- Send raw admin commands to a server.
- Accept a connection from another computer or from a web page.

## Safety

- **Off by default**, one switch, and only while the launcher runs.
- **This computer only.** The server listens on `127.0.0.1`, never on the network. A request whose `Host` header is not
  `127.0.0.1:<port>` or `localhost:<port>` is refused (this blocks DNS rebinding), and so is any request with an
  `Origin` header (a web browser), so a web page cannot reach it.
- **A token on every request** (`Authorization: Bearer <token>`). Without it, or with an old one, the answer is 401.
- **The endpoint file**, `state/mcp-endpoint.json` in the launcher's data folder (Windows
  `%LOCALAPPDATA%\Kiln\state\`, Linux `~/.local/share/kiln/state/`), holds the address, port and token. Only your user
  can read it (on Windows a protected access list with your account alone, on Linux mode 0600). Switching off deletes
  it; quitting the launcher keeps it, so the next start uses the same port and token.
- **Logs are redacted** as the support report redacts them ([support-report.md](support-report.md)): your user name,
  home folder, computer name, Steam ids, IP and mail addresses, player names and secret values (passwords, tokens, keys)
  are replaced before an assistant sees them. The same goes for every other answer.
- **Changes are logged**: every call that changes something is written to launcher.log with its (redacted) arguments and
  outcome; refused connections are logged too, at most once a minute per reason.
- **Destructive changes ask you** (for the change tools of a later version): the assistant has to pass `confirm: true`,
  and then the launcher asks you in a popup. If you say no, or nobody answers within 2 minutes, nothing happens.
  Packages built on another PC also need your click in the launcher; the assistant's word is enough only for packages
  built on this PC.

Anything running as your user on this computer can read the endpoint file, as it can read the rest of your files; the
token keeps out other users of the computer and web pages, not programs you run yourself.

## For developers

The server is `launcher/src-tauri/src/mcp/` (contracts.md section 9 lists its three commands): `http.rs` (Streamable
HTTP with rmcp, stateless, JSON answers; the token, Host and Origin checks), `endpoint.rs` (the file), `bridge.rs`
(`--mcp`), `tools.rs` (the tool registry: read-only and destructive annotations, the data folder gate, redaction, the
audit line, the confirm rule), `read.rs` (the read tools), `confirm.rs` (the popup hook: `kiln://mcp-confirm` events,
answered with `mcp_confirm_answer`), `audit.rs`. Tests: `launcher/src-tauri/tests/mcp.rs` (a fixture data folder;
the token, Host and Origin checks, the switch, the file's permissions, every tool's redacted answer, the confirm hook,
`--mcp` as the real program) and `launcher/unit/mcp-setting.test.ts` (the Settings group).
