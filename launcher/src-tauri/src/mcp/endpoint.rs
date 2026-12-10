//! The endpoint file, `<data>/state/mcp-endpoint.json`: where the launcher's MCP server listens and the token it wants.
//! Only the user can read it (0600 on Linux and macOS, a protected DACL with the user alone on Windows:
//! kiln_manage::community::session::write_private). Written when the server starts, kept while the switch stays on (the
//! next start listens on the same port with the same token, so a client set up with them keeps working), new token on
//! Rotate, removed when the player turns the switch off. `kiln-launcher --mcp` (mcp/bridge.rs) reads it.

use kiln_manage::paths::DataDirs;
use kiln_manage::{Error, ErrorCode};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// The file's name under `<data>/state/`.
pub const FILE: &str = "mcp-endpoint.json";
/// The path the server answers on.
pub const PATH: &str = "/mcp";

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Endpoint {
    pub format: u32,
    /// `http://127.0.0.1:<port>/mcp`
    pub url: String,
    pub port: u16,
    /// `Authorization: Bearer <token>` on every request.
    pub token: String,
    /// The launcher that wrote it (it may have ended since).
    pub pid: u32,
    pub version: String,
}

impl Endpoint {
    pub fn new(port: u16, token: String, version: &str) -> Endpoint {
        Endpoint { format: 1, url: url(port), port, token, pid: std::process::id(), version: version.to_string() }
    }
}

pub fn url(port: u16) -> String {
    format!("http://127.0.0.1:{port}{PATH}")
}

pub fn path(dirs: &DataDirs) -> PathBuf {
    dirs.root.join("state").join(FILE)
}

/// A new token: 32 random bytes from the system's generator, as hex.
pub fn new_token() -> Result<String, Error> {
    Ok(format!("kiln-mcp-{}", kiln_manage::hash::hex(&kiln_manage::util::random_bytes::<32>()?)))
}

/// The file's endpoint; None when there is none, or it is not one this launcher wrote: a file someone changed by hand,
/// a token that is not a plain `kiln-mcp-<hex>` word (it goes into an HTTP header), or a file that is not the user's
/// alone ([`private`]). A launcher start then makes a new token, and `--mcp` sends none.
pub fn read(path: &Path) -> Option<Endpoint> {
    if !private(path) {
        return None;
    }
    kiln_manage::util::read_json::<Endpoint>(path).ok().flatten().filter(|e| {
        e.format == 1 && e.port != 0 && (32..=256).contains(&e.token.len()) && e.token.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
    })
}

/// The endpoint file is a regular file (not a link), and on Unix this user's, which no one else may read or write: a
/// file another user of the computer put into a data folder they can write into (a shared drive) is never trusted, its
/// token never taken nor sent. On Windows the access list [`write`] set is not read back (a link is still refused).
pub fn private(path: &Path) -> bool {
    let Ok(m) = std::fs::symlink_metadata(path) else { return false };
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        // SAFETY: getuid cannot fail.
        let me = unsafe { libc::getuid() };
        m.is_file() && m.uid() == me && m.mode() & 0o077 == 0
    }
    #[cfg(not(unix))]
    {
        m.is_file()
    }
}

/// Writes it, readable by the user alone.
pub fn write(path: &Path, e: &Endpoint) -> Result<(), Error> {
    let text = serde_json::to_vec_pretty(e).map_err(|x| Error::new(ErrorCode::Internal, x.to_string()))?;
    kiln_manage::community::session::write_private(path, &text)
}

pub fn remove(path: &Path) {
    let _ = std::fs::remove_file(path);
}
