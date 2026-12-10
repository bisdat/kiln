//! "Let AI assistants manage Kiln" (0.2.0-dev.32.35; docs/kiln/launcher/mcp.md): an MCP server inside the launcher, so
//! the player's own AI assistant (Claude Code, Claude Desktop, any MCP client) works the launcher through the same code
//! its buttons use. Off by default; one switch in Settings (settings.json `mcpEnabled`) turns it on, and it runs only
//! while the launcher runs.
//! - Streamable HTTP on `http://127.0.0.1:<port>/mcp` ([`http`]): never on the LAN, a token on every request, foreign
//!   Host headers and browser Origins refused.
//! - The port and token in a file only the user can read ([`endpoint`]); Rotate gives a new token.
//! - `kiln-launcher --mcp` ([`bridge`]): a stdio MCP server for clients that start a program; it relays to the running
//!   launcher with the file's token, so a client's setup holds no token.
//! - The tools ([`tools`]; [`read`], [`change`], [`package`], [`destructive`]): each one calls the function its Tauri
//!   command calls; answers carry the launcher's data as it is, only credentials blanked ([`redact`]), and at most
//!   200 KiB of it, shortened as JSON ([`fit`]; a server's status: [`summary`]); destructive
//!   tools need `confirm: true` and the player's Yes in a
//!   launcher popup ([`confirm`]), as does a package not built on this PC; state-changing calls and the server's own
//!   events go into launcher.log ([`audit`]).
//! - Never: the raw admin calls, Nexus Mods' account or key, web panel sign-ins, secret settings, launching the game.

pub mod audit;
pub mod bridge;
pub mod change;
pub mod confirm;
pub mod destructive;
pub mod endpoint;
pub mod fit;
pub mod host;
pub mod http;
pub mod package;
pub mod read;
pub mod redact;
pub mod server;
pub mod summary;
pub mod tools;

pub use host::{AppHost, Host};

use kiln_manage::paths::DataDirs;
use kiln_manage::{Error, ErrorCode};
use serde::Serialize;
use std::path::PathBuf;
use std::sync::{Arc, Mutex, RwLock};
use std::time::Duration;
use tokio_util::sync::CancellationToken;

struct Running {
    ct: CancellationToken,
    port: u16,
    token: http::Token,
    file: PathBuf,
    /// Gets a message when the server has closed its socket.
    ended: std::sync::mpsc::Receiver<()>,
}

static RUNNING: Mutex<Option<Running>> = Mutex::new(None);
static LAST_ERROR: Mutex<Option<String>> = Mutex::new(None);

fn running() -> std::sync::MutexGuard<'static, Option<Running>> {
    RUNNING.lock().unwrap_or_else(|e| e.into_inner())
}

fn set_error(e: Option<String>) {
    *LAST_ERROR.lock().unwrap_or_else(|e| e.into_inner()) = e;
}

/// What Settings > AI assistants shows (`mcp_status`).
#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct McpStatus {
    /// The switch (settings.json `mcpEnabled`).
    pub enabled: bool,
    /// The server listens now.
    pub listening: bool,
    pub url: Option<String>,
    pub port: Option<u16>,
    /// The token (the player's own Settings show it, for a client that talks HTTP itself).
    pub token: Option<String>,
    pub endpoint_file: String,
    /// What an MCP client starts: this launcher with `--mcp` (the stdio bridge).
    pub command: String,
    pub args: Vec<String>,
    /// Why the server is not listening although the switch is on.
    pub error: Option<String>,
    /// The tools it offers.
    pub tools: Vec<String>,
    /// Questions waiting for the player (a page reloaded while one waited shows them again).
    pub pending: Vec<confirm::Ask>,
}

/// The program an MCP client starts for the stdio bridge: the AppImage itself (its mount point changes with every
/// start), else this executable.
pub fn bridge_program() -> String {
    let appimage = if cfg!(target_os = "linux") { std::env::var_os("APPIMAGE").filter(|a| !a.is_empty()).map(PathBuf::from) } else { None };
    appimage.or_else(|| std::env::current_exe().ok()).map(|p| p.display().to_string()).unwrap_or_else(|| "kiln-launcher".into())
}

/// Starts the server with every tool, when it does not run yet; the port it listens on.
pub fn start(host: Arc<dyn Host>, dirs: &DataDirs) -> Result<u16, Error> {
    start_with(host, dirs, tools::all())
}

/// [`start`] with these tools (tests add their own).
pub fn start_with(host: Arc<dyn Host>, dirs: &DataDirs, defs: Vec<tools::ToolDef>) -> Result<u16, Error> {
    let mut g = running();
    if let Some(r) = g.as_ref() {
        return Ok(r.port);
    }
    let file = endpoint::path(dirs);
    let old = endpoint::read(&file);
    let token = match &old {
        Some(e) => e.token.clone(),
        None => endpoint::new_token()?,
    };
    let io = |e: std::io::Error| Error::new(ErrorCode::Io, format!("The AI assistants' server could not listen on 127.0.0.1: {e}"));
    // the port of the last start when it is free (a client set up with the URL keeps working), else any free one
    let listener = match old.as_ref().and_then(|e| std::net::TcpListener::bind(("127.0.0.1", e.port)).ok()) {
        Some(l) => l,
        None => std::net::TcpListener::bind(("127.0.0.1", 0)).map_err(io)?,
    };
    listener.set_nonblocking(true).map_err(io)?;
    let port = listener.local_addr().map_err(io)?.port();
    endpoint::write(&file, &endpoint::Endpoint::new(port, token.clone(), &host.version()))?;
    let n = defs.len();
    let token: http::Token = Arc::new(RwLock::new(token));
    let ct = CancellationToken::new();
    let mcp = server::LauncherMcp { ctx: Arc::new(tools::Ctx { host, cancel: CancellationToken::new() }), tools: Arc::new(defs) };
    let front = http::Front::new(mcp, port, token.clone(), ct.child_token());
    let (tx, ended) = std::sync::mpsc::channel();
    let serve_ct = ct.clone();
    tauri::async_runtime::spawn(async move {
        http::serve(listener, front, serve_ct).await;
        let _ = tx.send(());
    });
    *g = Some(Running { ct, port, token, file, ended });
    drop(g);
    set_error(None);
    audit::event(&format!("AI assistants' server listening on {} ({n} tools)", endpoint::url(port)));
    Ok(port)
}

/// Stops the server (the socket is closed when this returns, or within 3 s). `forget`: the switch went off, so the
/// endpoint file (its token) goes too; at the launcher's exit it stays for the next start.
pub fn stop(dirs: Option<&DataDirs>, forget: bool) {
    let r = running().take();
    if let Some(r) = r {
        r.ct.cancel();
        let _ = r.ended.recv_timeout(Duration::from_secs(3));
        audit::event(if forget { "AI assistants' server stopped (switched off; the token is forgotten)" } else { "AI assistants' server stopped" });
        if forget {
            endpoint::remove(&r.file);
        }
    } else if forget && let Some(d) = dirs {
        endpoint::remove(&endpoint::path(d));
    }
}

/// The switch: on starts the server (an error stays in the status), off stops it and forgets the token.
pub fn apply(host: Arc<dyn Host>, dirs: &DataDirs, on: bool) -> McpStatus {
    if on {
        if let Err(e) = start(host, dirs) {
            audit::event(&format!("AI assistants' server could not start: {}", e.message));
            set_error(Some(e.message));
        }
    } else {
        stop(Some(dirs), true);
        set_error(None);
    }
    status(dirs, on)
}

/// A new token (Settings' Rotate): the old one is refused from now on.
pub fn rotate(dirs: &DataDirs) -> Result<McpStatus, Error> {
    let g = running();
    let Some(r) = g.as_ref() else {
        return Err(Error::new(ErrorCode::Unsupported, "Turn on \"Let AI assistants manage Kiln\" first."));
    };
    let token = endpoint::new_token()?;
    let version = endpoint::read(&r.file).map(|e| e.version).unwrap_or_default();
    endpoint::write(&r.file, &endpoint::Endpoint::new(r.port, token.clone(), &version))?;
    *r.token.write().unwrap_or_else(|e| e.into_inner()) = token;
    drop(g);
    audit::event("AI assistants' token rotated: the old one is refused from now on");
    Ok(status(dirs, true))
}

/// What Settings shows; `enabled` is the switch as saved.
pub fn status(dirs: &DataDirs, enabled: bool) -> McpStatus {
    let file = endpoint::path(dirs);
    let g = running();
    let (listening, port, token) = match g.as_ref() {
        Some(r) => (true, Some(r.port), Some(r.token.read().unwrap_or_else(|e| e.into_inner()).clone())),
        None => (false, None, None),
    };
    drop(g);
    McpStatus {
        enabled,
        listening,
        url: port.map(endpoint::url),
        port,
        token,
        endpoint_file: file.display().to_string(),
        command: bridge_program(),
        args: vec![bridge::ARG.into()],
        error: if enabled && !listening { LAST_ERROR.lock().unwrap_or_else(|e| e.into_inner()).clone() } else { None },
        tools: tools::all().iter().map(|t| t.name.to_string()).collect(),
        pending: confirm::pending(),
    }
}

/// The port it listens on now.
pub fn port() -> Option<u16> {
    running().as_ref().map(|r| r.port)
}

/// The data folder moved, or the launcher switched to another one (data_folder.rs, once the pointer names the new
/// place). Until the restart the server keeps listening (every tool answers that the launcher needs the restart), and
/// its endpoint file follows to the new folder, where `--mcp` and the next start look: the same port and token, readable
/// by the user alone, and the old folder's file goes. The new folder's switch off: the server stops and neither folder
/// keeps an endpoint file (the restart follows that folder's switch).
pub fn moved(new_root: &std::path::Path) {
    let dirs = DataDirs::at(new_root);
    let new_file = endpoint::path(&dirs);
    let on = kiln_manage::util::read_json::<crate::commands::app::LauncherSettings>(&dirs.settings()).ok().flatten().is_some_and(|s| s.mcp_enabled);
    if !on {
        if running().is_some() {
            audit::event(&format!("AI assistants' server: the data folder is now {}, where the switch is off", new_root.display()));
        }
        stop(None, true);
        endpoint::remove(&new_file);
        return;
    }
    let mut g = running();
    let Some(r) = g.as_mut() else { return };
    if r.file == new_file {
        return;
    }
    let token = r.token.read().unwrap_or_else(|e| e.into_inner()).clone();
    let version = endpoint::read(&r.file).map(|e| e.version).unwrap_or_default();
    match endpoint::write(&new_file, &endpoint::Endpoint::new(r.port, token, &version)) {
        Ok(()) => {
            endpoint::remove(&r.file);
            r.file = new_file;
            drop(g);
            audit::event(&format!("AI assistants' server: its endpoint file moved with the data folder to {}", new_root.display()));
        }
        Err(e) => {
            drop(g);
            audit::event(&format!("AI assistants' server: its endpoint file could not follow the data folder: {}", e.message));
        }
    }
}
