//! (0.2.0-dev.32.37) Reset world: a local server's world deleted so that its next start makes a fresh one (modpack
//! testing, Pawz's ask). Never without a backup: the world goes into a kilnctl tarball first (backup.rs, the Backups
//! tab lists and restores it), the tarball is checked to hold every file that is then deleted, and only then are the
//! savegame folder's contents and Kiln's world records (crate::saves::server_backup_dirs) removed.
//!
//! Only with the server stopped (the launcher's flow stops it first), only for a server whose folder is on this
//! machine: a rented server is reset from the host's panel (the launcher may write only inside kiln/ and mods/ there),
//! a remote one on its own machine. A savegame folder that is the server folder, one of its parents, or holds the
//! server's own files is refused: a server folder is never deleted.

use super::backup::ServerBackup;
use super::instance::{ServerInstance, ServerRunner};
use crate::task::Progress;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::HashSet;
use std::path::{Path, PathBuf};

/// What [`reset_world`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WorldReset {
    /// The backup of the world, made first (source `kilnctl`, on the Backups list).
    pub backup: ServerBackup,
    /// What was emptied, as crate::saves::server_backup_dirs labels it: `savegame`, `kiln-worlds`, `kiln-worldtables`,
    /// `kiln-build-regions`, `kiln-terrain` (only those that had something in them).
    pub removed: Vec<String>,
    /// Files deleted.
    pub files: u64,
}

/// The words of a refusal for a server whose world the launcher cannot reset (None: it can, its folder is here).
pub fn unsupported(instance: &ServerInstance) -> Option<&'static str> {
    match instance.runner {
        ServerRunner::Rented => Some("a rented server's world is reset from the host's panel (the launcher may change only \
                                      kiln/ and mods/ there)"),
        ServerRunner::Remote => Some("a remote server's world is reset on that machine"),
        _ if instance.dir.is_none() => Some("this server's folder is not on this PC"),
        _ => None,
    }
}

/// Backs the world up (a tarball, checked), then deletes it: the savegame folder's contents and Kiln's world records.
/// Refused while the server runs (Conflict), for a rented or remote server (Unsupported), without a world (NotFound),
/// and for a savegame folder that is (or holds) the server folder (Invalid). Nothing is deleted when the backup fails.
pub fn reset_world(instance: &ServerInstance, progress: &mut dyn Progress) -> Result<WorldReset> {
    if let Some(why) = unsupported(instance) {
        return Err(Error::new(ErrorCode::Unsupported, why));
    }
    let server = instance.local_dir()?.to_path_buf();
    running(instance)?;
    let save = super::run::save_dir(instance)?;
    check_save_dir(&server, &save)?;
    let dirs = crate::saves::server_backup_dirs(&server, &save);
    let mut files: Vec<(String, Vec<PathBuf>)> = Vec::new();
    for d in &dirs {
        files.push((d.label.clone(), walk(&d.path)));
    }
    let entries = |label: &str| files.iter().find(|(l, _)| l == label).map(|(_, f)| f.len()).unwrap_or(0);
    let has = |p: &Path| p.read_dir().is_ok_and(|mut r| r.next().is_some());
    if !dirs.iter().any(|d| has(&d.path)) {
        return Err(Error::not_found(format!("no world yet: the savegame folder {} is empty, so there is nothing to reset",
                                            save.display())));
    }
    if !save.is_dir() {
        // Kiln's records of a world without its save: the tarball needs the folder, the game makes it anyway
        std::fs::create_dir_all(&save).map_err(crate::util::io_at(&save, "creating"))?;
    }
    progress.report(Some(0.05), &format!("backing up the world first ({} save files, {} files of Kiln's world records)",
                                         entries("savegame"), files.iter().filter(|(l, _)| l != "savegame").map(|(_, f)| f.len()).sum::<usize>()));
    let backup = super::backup::tarball(instance, progress)?;
    let file = instance.backups().ok_or_else(|| Error::new(ErrorCode::Unsupported, "this server has no backup folder"))?
        .join(&backup.name);
    check_backup(&file, &server, &save, &files)?;
    progress.report(Some(0.7), &format!("backup {} checked: it holds the whole world", backup.name));
    // the server may have been started meanwhile (another window, a supervisor): never delete under a running game
    running(instance)?;
    let mut removed = Vec::new();
    let mut count = 0u64;
    for d in &dirs {
        if !has(&d.path) {
            continue;
        }
        progress.report(None, &format!("deleting {} ({})", d.label, d.path.display()));
        count += empty_dir(&d.path).map_err(|e| Error::new(e.code, format!(
            "{}; the world is backed up in {} (restore it from the Backups tab)", e.message, backup.name)))?;
        removed.push(d.label.clone());
    }
    progress.report(Some(1.0), &format!("world reset: {count} files deleted; the old world is in the backup {}; the next start \
                                         makes a fresh one", backup.name));
    Ok(WorldReset { backup, removed, files: count })
}

fn running(instance: &ServerInstance) -> Result<()> {
    match super::run::pid(instance) {
        Some(p) => Err(Error::new(ErrorCode::Conflict, format!("stop the server to reset its world (it runs, pid {p})"))),
        None => Ok(()),
    }
}

fn real(p: &Path) -> PathBuf {
    std::fs::canonicalize(p).unwrap_or_else(|_| crate::util::clean(p))
}

/// The savegame folder may not be the server folder, one of its parents, the home folder, or hold the server's files.
pub(crate) fn check_save_dir(server: &Path, save: &Path) -> Result<()> {
    let (srv, sv) = (real(server), real(save));
    let refuse = |why: &str| Err(Error::invalid(format!(
        "the savegame folder {} {why}, so the world is not reset there (never a server folder): set saveDirectory in \
         enshrouded_server.json to a folder of its own", save.display())));
    if srv == sv {
        return refuse("is the server folder");
    }
    if srv.starts_with(&sv) {
        return refuse("holds the server folder");
    }
    for home in [std::env::var_os("HOME"), std::env::var_os("USERPROFILE")].into_iter().flatten() {
        if real(Path::new(&home)) == sv {
            return refuse("is the home folder");
        }
    }
    for name in [super::game::EXE, super::game::CONFIG, "kiln"] {
        if sv.join(name).exists() {
            return refuse(&format!("holds {name}"));
        }
    }
    Ok(())
}

/// Every file (and symlink) under `dir`, not following links; nothing when it is missing.
fn walk(dir: &Path) -> Vec<PathBuf> {
    let mut out = Vec::new();
    for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
        let p = e.path();
        match e.file_type() {
            Ok(t) if t.is_dir() => out.extend(walk(&p)),
            _ => out.push(p),
        }
    }
    out
}

/// A file's name in the tarball: `<savegame folder name>/...` or `kiln/data/...` (tar's own form, '/').
fn archive_name(server: &Path, save: &Path, label: &str, file: &Path) -> Option<String> {
    let rel = |base: &Path, prefix: &str| -> Option<String> {
        let r = file.strip_prefix(base).ok()?;
        let mut s = prefix.to_string();
        for c in r.components() {
            s.push('/');
            s.push_str(&c.as_os_str().to_string_lossy());
        }
        Some(s)
    };
    if label == "savegame" {
        rel(save, &save.file_name()?.to_string_lossy())
    } else {
        rel(&server.join("kiln").join("data"), "kiln/data")
    }
}

/// The tarball is there, not empty, and lists every file about to be deleted (but tar's own `*.tmp-*` exclusion).
fn check_backup(file: &Path, server: &Path, save: &Path, files: &[(String, Vec<PathBuf>)]) -> Result<()> {
    let bad = |why: String| Err(Error::new(ErrorCode::Io, format!("the backup {} {why}, so nothing was deleted", file.display())));
    match std::fs::metadata(file) {
        Ok(m) if m.len() > 0 => {}
        Ok(_) => return bad("is empty".into()),
        Err(e) => return bad(format!("is missing ({e})")),
    }
    let out = crate::hostenv::command("tar").arg("-tzf").arg(file).output()
        .map_err(|e| Error::new(ErrorCode::Io, format!("running tar -tzf: {e}; nothing was deleted")))?;
    if !out.status.success() {
        return bad(format!("cannot be read back (tar -tzf: {})", out.status));
    }
    let listed: HashSet<String> = String::from_utf8_lossy(&out.stdout).lines()
        .map(|l| l.trim_end().replace('\\', "/").trim_start_matches("./").trim_end_matches('/').to_string()).collect();
    for (label, list) in files {
        for f in list {
            if f.file_name().is_some_and(|n| n.to_string_lossy().contains(".tmp-")) {
                continue;
            }
            let Some(name) = archive_name(server, save, label, f) else { continue };
            if !listed.contains(&name) {
                return bad(format!("does not hold {name}"));
            }
        }
    }
    Ok(())
}

/// Deletes what is in `dir` (the folder stays); the number of files deleted.
fn empty_dir(dir: &Path) -> Result<u64> {
    let mut n = 0u64;
    for e in std::fs::read_dir(dir).map_err(crate::util::io_at(dir, "reading"))?.flatten() {
        let p = e.path();
        if e.file_type().is_ok_and(|t| t.is_dir()) {
            n += walk(&p).len() as u64;
            std::fs::remove_dir_all(&p).map_err(crate::util::io_at(&p, "deleting"))?;
        } else {
            // a link to a folder is a folder to Windows' remove calls
            std::fs::remove_file(&p).or_else(|e| std::fs::remove_dir(&p).map_err(|_| e)).map_err(crate::util::io_at(&p, "deleting"))?;
            n += 1;
        }
    }
    Ok(n)
}
