// SPDX-License-Identifier: MIT
//! Opt-in per-profile worlds & characters (`Profile::isolated_saves`, default false).
//!
//! When a profile opts in, switching profiles snapshots the outgoing save owner's managed world/character files and Kiln
//! sidecars into a verified stash, writes a safety backup (`BackupReason::ProfileSwap`), commits a durable swap journal
//! (`<data>/installs/<gameId>.saves-swap.journal.json`), and atomically swaps in the incoming owner's verified stash.
//! Settings files (`global.ksd`, `user_settings.json`, local settings) always stay shared and untouched.
//! If a crash or interruption occurs mid-swap, recovery runs on the next launcher start or save/profile call and
//! restores a consistent save set with zero data loss.

use super::archive::is_managed_save_file;
use super::{
    BackupReason, SaveDir, active_profile, backup_into, backup_lock, backup_relative, client_store, copy_verified,
    files_of, kiln_restore_folder, new_build_lock, prune_in, restore_path, rfc3339, with_kiln_world_dirs,
};
use crate::game::{GameInstall, GameKind};
use crate::hash;
use crate::paths::DataDirs;
use crate::profile::{self, Profile};
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeSet;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

pub const SET_JSON: &str = "set.json";

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case", tag = "kind")]
pub enum SaveOwner {
    Shared,
    #[serde(rename_all = "camelCase")]
    Profile { profile_id: String },
}

impl SaveOwner {
    pub fn label(&self) -> String {
        match self {
            SaveOwner::Shared => "shared".into(),
            SaveOwner::Profile { profile_id } => format!("profile:{profile_id}"),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum SeedMode {
    CopyCurrent,
    Empty,
    KeepExisting,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SavesOwnerState {
    pub format: u32,
    pub game_id: String,
    pub active: SaveOwner,
    pub updated: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub last_backup_id: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum SwapPhase {
    Swapping,
    Committed,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SwapJournal {
    pub format: u32,
    pub game_id: String,
    pub from: SaveOwner,
    pub to: SaveOwner,
    pub from_stash_dir: String,
    pub to_stash_dir: String,
    pub backup_id: String,
    pub phase: SwapPhase,
    pub started: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SaveSetEntry {
    pub dir: String,
    pub rel: String,
    pub size: u64,
    pub sha256: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SaveSetManifest {
    pub format: u32,
    pub game_id: String,
    pub owner: SaveOwner,
    pub updated: String,
    pub files: u32,
    pub bytes: u64,
    pub manifest_sha256: String,
    pub entries: Vec<SaveSetEntry>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StashedProfileInfo {
    pub profile_id: String,
    pub profile_name: String,
    pub files: u32,
    pub bytes: u64,
    pub updated: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ProfileSavesStatus {
    pub game_id: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub active_profile_id: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub active_profile_name: Option<String>,
    pub isolated: bool,
    pub live_owner: SaveOwner,
    pub steam_cloud: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub recovery_note: Option<String>,
    pub pending_recovery: bool,
    #[serde(default)]
    pub stashed_profiles: Vec<StashedProfileInfo>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SetIsolationResult {
    pub profile: Profile,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub status: Option<ProfileSavesStatus>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub backup_id: Option<String>,
    pub steam_cloud_warning: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SwapReport {
    pub swapped: bool,
    pub from: SaveOwner,
    pub to: SaveOwner,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub backup_id: Option<String>,
    pub steam_cloud_warning: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub recovery_note: Option<String>,
}

// ---- paths & helpers ----

pub fn owner_state_path(dirs: &DataDirs, game_id: &str) -> PathBuf {
    dirs.installs().join(format!("{game_id}.saves-owner.json"))
}

pub fn journal_path(dirs: &DataDirs, game_id: &str) -> PathBuf {
    dirs.installs().join(format!("{game_id}.saves-swap.journal.json"))
}

pub fn stash_dir(dirs: &DataDirs, game_id: &str, owner: &SaveOwner) -> PathBuf {
    match owner {
        SaveOwner::Shared => dirs.backups().join("save-sets").join(game_id).join("shared"),
        SaveOwner::Profile { profile_id } => dirs.profile(profile_id).join("saves").join(game_id),
    }
}

pub fn owner_for_profile(profile: Option<&Profile>) -> SaveOwner {
    match profile {
        Some(p) if p.isolated_saves => SaveOwner::Profile { profile_id: p.id.clone() },
        _ => SaveOwner::Shared,
    }
}

pub fn read_owner_state(dirs: &DataDirs, game_id: &str) -> Result<SavesOwnerState> {
    let p = owner_state_path(dirs, game_id);
    match crate::util::read_json::<SavesOwnerState>(&p)? {
        Some(st) if st.format == 1 => Ok(st),
        Some(st) => Err(Error::new(
            ErrorCode::Unsupported,
            format!("saves-owner format {} (this Kiln reads format 1)", st.format),
        )),
        None => Ok(SavesOwnerState {
            format: 1,
            game_id: game_id.to_string(),
            active: SaveOwner::Shared,
            updated: String::new(),
            last_backup_id: None,
        }),
    }
}

fn write_owner_state(dirs: &DataDirs, state: &SavesOwnerState) -> Result<()> {
    let p = owner_state_path(dirs, &state.game_id);
    if let Some(parent) = p.parent() {
        crate::durable::ensure_dir(parent)?;
    }
    let mut bytes = serde_json::to_vec_pretty(state)?;
    bytes.push(b'\n');
    crate::durable::replace(&p, &bytes)
}

fn read_journal(dirs: &DataDirs, game_id: &str) -> Result<Option<SwapJournal>> {
    let p = journal_path(dirs, game_id);
    match crate::util::read_json::<SwapJournal>(&p)? {
        Some(j) if j.format == 1 => Ok(Some(j)),
        Some(j) => Err(Error::new(
            ErrorCode::Unsupported,
            format!("saves-swap journal format {} (this Kiln reads format 1)", j.format),
        )),
        None => Ok(None),
    }
}

fn write_journal(dirs: &DataDirs, journal: &SwapJournal) -> Result<()> {
    let p = journal_path(dirs, &journal.game_id);
    if let Some(parent) = p.parent() {
        crate::durable::ensure_dir(parent)?;
    }
    let mut bytes = serde_json::to_vec_pretty(journal)?;
    bytes.push(b'\n');
    crate::durable::replace(&p, &bytes)
}

fn remove_journal(dirs: &DataDirs, game_id: &str) -> Result<()> {
    let p = journal_path(dirs, game_id);
    match std::fs::remove_file(&p) {
        Ok(()) => {
            if let Some(parent) = p.parent() {
                let _ = crate::durable::flush_dir(parent);
            }
            Ok(())
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(e.into()),
    }
}

fn game_is_running(install: &GameInstall) -> Result<bool> {
    Ok(crate::proc::find_game(install)?.is_some())
}

fn compute_set_sha256(entries: &[SaveSetEntry]) -> String {
    let mut rows: Vec<(&str, &str, u64, &str)> = entries
        .iter()
        .map(|e| (e.dir.as_str(), e.rel.as_str(), e.size, e.sha256.as_str()))
        .collect();
    rows.sort();
    let mut buf = String::new();
    for (dir, rel, size, sha) in rows {
        buf.push_str(&format!("{dir}|{rel}|{size}|{sha}\n"));
    }
    hash::sha256_hex(buf.as_bytes())
}

/// Lists every managed world/character save file and Kiln sidecar across `all_dirs` (`with_kiln_world_dirs`).
/// Non-world/non-character files in Steam/local folders (`global.ksd`, `user_settings.json`, etc.) stay untouched.
fn collect_managed_files(install: &GameInstall, saves: &[SaveDir]) -> Result<Vec<(String, String, PathBuf)>> {
    let all_dirs = with_kiln_world_dirs(install, saves);
    let mut out = Vec::new();
    for d in &all_dirs {
        let is_kiln = kiln_restore_folder(&d.label).is_some();
        for (rel, abs) in files_of(d)? {
            let basename = rel.rsplit('/').next().unwrap_or(&rel);
            if is_kiln || is_managed_save_file(basename) {
                out.push((d.label.clone(), rel, abs));
            }
        }
    }
    out.sort();
    Ok(out)
}

fn verify_set_dir(dir: &Path) -> Result<SaveSetManifest> {
    let text = std::fs::read_to_string(dir.join(SET_JSON))?;
    let m: SaveSetManifest = serde_json::from_str(&text)?;
    if m.format != 1 {
        return Err(Error::new(
            ErrorCode::Unsupported,
            format!("save set format {} (this Kiln reads format 1)", m.format),
        ));
    }
    let want = compute_set_sha256(&m.entries);
    if !m.manifest_sha256.eq_ignore_ascii_case(&want) {
        return Err(Error::new(
            ErrorCode::HashMismatch,
            format!("stashed save set at {} failed manifest checksum", dir.display()),
        ));
    }
    for e in &m.entries {
        backup_relative(&e.dir)?;
        if e.dir.contains('/') {
            return Err(Error::new(ErrorCode::Schema, "bad save set folder label"));
        }
        backup_relative(&e.rel)?;
        let p = restore_path(dir, &format!("{}/{}", e.dir, e.rel))?;
        let md = std::fs::symlink_metadata(&p)?;
        if !md.file_type().is_file() {
            return Err(Error::new(ErrorCode::Refused, format!("stashed entry is not a regular file: {}", e.rel)));
        }
        let (got_sha, got_size) = hash::sha256_file(&p)?;
        if got_size != e.size || !got_sha.eq_ignore_ascii_case(&e.sha256) {
            return Err(Error::new(
                ErrorCode::HashMismatch,
                format!("stashed save set entry {}/{} is damaged", e.dir, e.rel),
            ));
        }
    }
    Ok(m)
}

fn publish_staged_dir(staging: &Path, dst: &Path) -> Result<()> {
    let parent = dst.parent().ok_or_else(|| Error::invalid("stash dir has no parent"))?;
    let leaf = dst.file_name().ok_or_else(|| Error::invalid("stash dir has no name"))?.to_string_lossy();
    let tag = hash::hex(&crate::util::random_bytes::<8>()?);
    let old = parent.join(format!(".{leaf}.old.{tag}"));
    let had_old = dst.exists();
    if had_old {
        crate::durable::rename_dir(dst, &old)?;
    }
    if let Err(e) = crate::durable::rename_dir(staging, dst) {
        if had_old {
            let _ = crate::durable::rename_dir(&old, dst);
        }
        return Err(e);
    }
    if had_old {
        let _ = std::fs::remove_dir_all(&old);
    }
    Ok(())
}

/// Atomically snapshots all live managed saves into `dst` (verified before and after publishing).
fn stash_live_saves(
    install: &GameInstall,
    saves: &[SaveDir],
    owner: &SaveOwner,
    dst: &Path,
) -> Result<SaveSetManifest> {
    let parent = dst.parent().ok_or_else(|| Error::invalid("stash dir has no parent"))?;
    let leaf = dst.file_name().ok_or_else(|| Error::invalid("stash dir has no name"))?.to_string_lossy();
    crate::durable::ensure_dir(parent)?;
    let tag = hash::hex(&crate::util::random_bytes::<8>()?);
    let staging = parent.join(format!(".{leaf}.staging.{tag}"));
    std::fs::create_dir_all(&staging)?;

    let mut entries = Vec::new();
    let copy_res = (|| -> Result<()> {
        for (label, rel, abs) in collect_managed_files(install, saves)? {
            backup_relative(&label)?;
            backup_relative(&rel)?;
            let out_path = staging.join(&label).join(&rel);
            let (size, sha256) = copy_verified(&abs, &out_path)?;
            crate::durable::flush_file(&out_path)?;
            entries.push(SaveSetEntry { dir: label, rel, size, sha256 });
        }
        Ok(())
    })();
    if let Err(e) = copy_res {
        let _ = std::fs::remove_dir_all(&staging);
        return Err(e);
    }

    let manifest = SaveSetManifest {
        format: 1,
        game_id: install.id.clone(),
        owner: owner.clone(),
        updated: rfc3339(SystemTime::now()),
        files: entries.len() as u32,
        bytes: entries.iter().map(|e| e.size).sum(),
        manifest_sha256: compute_set_sha256(&entries),
        entries,
    };
    let mut json = serde_json::to_vec_pretty(&manifest)?;
    json.push(b'\n');

    let finish = (|| -> Result<SaveSetManifest> {
        crate::durable::replace(&staging.join(SET_JSON), &json)?;
        crate::durable::flush_tree(&staging)?;
        verify_set_dir(&staging)?;
        publish_staged_dir(&staging, dst)?;
        verify_set_dir(dst)
    })();
    if finish.is_err() {
        let _ = std::fs::remove_dir_all(&staging);
    }
    finish
}

fn write_empty_stash(game_id: &str, owner: &SaveOwner, dst: &Path) -> Result<SaveSetManifest> {
    let parent = dst.parent().ok_or_else(|| Error::invalid("stash dir has no parent"))?;
    let leaf = dst.file_name().ok_or_else(|| Error::invalid("stash dir has no name"))?.to_string_lossy();
    crate::durable::ensure_dir(parent)?;
    let tag = hash::hex(&crate::util::random_bytes::<8>()?);
    let staging = parent.join(format!(".{leaf}.staging.{tag}"));
    std::fs::create_dir_all(&staging)?;

    let manifest = SaveSetManifest {
        format: 1,
        game_id: game_id.to_string(),
        owner: owner.clone(),
        updated: rfc3339(SystemTime::now()),
        files: 0,
        bytes: 0,
        manifest_sha256: compute_set_sha256(&[]),
        entries: Vec::new(),
    };
    let mut json = serde_json::to_vec_pretty(&manifest)?;
    json.push(b'\n');

    let finish = (|| -> Result<SaveSetManifest> {
        crate::durable::replace(&staging.join(SET_JSON), &json)?;
        crate::durable::flush_tree(&staging)?;
        publish_staged_dir(&staging, dst)?;
        verify_set_dir(dst)
    })();
    if finish.is_err() {
        let _ = std::fs::remove_dir_all(&staging);
    }
    finish
}

/// Removes any leftover `.kiln-swap-*.kiln-tmp` files left by a hard crash in `all_dirs`.
fn cleanup_swap_temps(install: &GameInstall, saves: &[SaveDir]) {
    fn sweep(dir: &Path, recursive: bool) {
        let Ok(rd) = std::fs::read_dir(dir) else { return };
        for e in rd.flatten() {
            let p = e.path();
            let Ok(ft) = std::fs::symlink_metadata(&p).map(|m| m.file_type()) else { continue };
            let name = e.file_name().to_string_lossy().into_owned();
            if ft.is_file() && name.starts_with(".kiln-swap-") && name.ends_with(".kiln-tmp") {
                let _ = std::fs::remove_file(&p);
            } else if ft.is_dir() && recursive {
                sweep(&p, true);
            }
        }
    }
    for d in with_kiln_world_dirs(install, saves) {
        sweep(&d.path, d.recursive);
    }
}

fn prune_empty_subdirs(root: &Path) {
    let Ok(rd) = std::fs::read_dir(root) else { return };
    for e in rd.flatten() {
        let p = e.path();
        if std::fs::symlink_metadata(&p).is_ok_and(|m| m.file_type().is_dir()) {
            prune_empty_subdirs(&p);
            let _ = std::fs::remove_dir(&p);
        }
    }
}

struct StagedSwapFile {
    target: PathBuf,
    staged: PathBuf,
    original: PathBuf,
    moved: bool,
    installed: bool,
}

struct RemovedLiveFile {
    target: PathBuf,
    backup: PathBuf,
    moved: bool,
}

/// Replaces all live managed save files with the exact verified contents of `to_manifest` (or empty if `to_manifest`
/// has 0 entries). Stages and hashes all incoming files BEFORE renaming/moving any live file; rolls back on I/O error.
fn apply_set_to_live(
    install: &GameInstall,
    saves: &[SaveDir],
    to_stash_dir: Option<&Path>,
    to_manifest: Option<&SaveSetManifest>,
) -> Result<()> {
    let mut plan: Vec<(PathBuf, PathBuf, String, u64)> = Vec::new();
    let mut target_keys = BTreeSet::new();

    if let (Some(stash), Some(m)) = (to_stash_dir, to_manifest) {
        for e in &m.entries {
            let src = restore_path(stash, &format!("{}/{}", e.dir, e.rel))?;
            let target = if let Some(kiln_rel) = kiln_restore_folder(&e.dir) {
                restore_path(&install.path, &format!("{kiln_rel}/{}", e.rel))?
            } else {
                let d = saves
                    .iter()
                    .find(|d| d.label == e.dir)
                    .ok_or_else(|| {
                        Error::new(
                            ErrorCode::Refused,
                            format!("stashed save folder {} has no current save folder", e.dir),
                        )
                    })?;
                restore_path(&d.path, &e.rel)?
            };
            let key = path_key(&target);
            if !target_keys.insert(key) {
                return Err(Error::new(ErrorCode::Schema, "duplicate swap target path"));
            }
            plan.push((src, target, e.sha256.clone(), e.size));
        }
    }

    // Collect currently live managed files that are NOT overwritten by `plan` (they must be removed so the incoming
    // profile doesn't see the outgoing profile's worlds/characters).
    let live = collect_managed_files(install, saves)?;
    let to_remove: Vec<PathBuf> = live
        .into_iter()
        .map(|(_, _, abs)| abs)
        .filter(|abs| !target_keys.contains(&path_key(abs)))
        .collect();

    let tag = hash::hex(&crate::util::random_bytes::<12>()?);
    let mut staged_files: Vec<StagedSwapFile> = Vec::new();
    let mut removed_files: Vec<RemovedLiveFile> = Vec::new();
    let mut created_dirs: Vec<PathBuf> = Vec::new();
    let mut touched_parents: BTreeSet<PathBuf> = BTreeSet::new();

    let run = (|| -> Result<()> {
        // 1. Stage + fsync + SHA-256 verify ALL incoming files before touching a single live file.
        for (i, (src, target, sha, size)) in plan.iter().enumerate() {
            let parent = target.parent().ok_or_else(|| Error::invalid("swap target has no parent"))?;
            let mut missing = Vec::new();
            let mut p = parent;
            while !p.exists() {
                missing.push(p.to_path_buf());
                p = p.parent().ok_or_else(|| Error::invalid("swap target has no root"))?;
            }
            for d in missing.into_iter().rev() {
                std::fs::create_dir(&d)?;
                created_dirs.push(d);
            }
            let staged = parent.join(format!(".kiln-swap-{tag}-{i}.kiln-tmp"));
            let original = parent.join(format!(".kiln-swap-{tag}-{i}.orig.kiln-tmp"));
            let mut out = std::fs::OpenOptions::new().write(true).create_new(true).open(&staged)?;
            staged_files.push(StagedSwapFile {
                target: target.clone(),
                staged: staged.clone(),
                original,
                moved: false,
                installed: false,
            });
            std::io::copy(&mut std::fs::File::open(src)?, &mut out)?;
            out.sync_all()?;
            drop(out);
            let (got_sha, got_size) = hash::sha256_file(&staged)?;
            if got_size != *size || !got_sha.eq_ignore_ascii_case(sha) {
                return Err(Error::new(
                    ErrorCode::HashMismatch,
                    "staged save swap file differs from stashed manifest",
                ));
            }
        }

        // 2. Move aside outgoing-only live files.
        for (i, target) in to_remove.iter().enumerate() {
            let parent = target.parent().ok_or_else(|| Error::invalid("live file has no parent"))?;
            let backup = parent.join(format!(".kiln-swap-{tag}-rm-{i}.kiln-tmp"));
            removed_files.push(RemovedLiveFile { target: target.clone(), backup: backup.clone(), moved: false });
            if std::fs::symlink_metadata(target).is_ok_and(|m| m.is_file()) {
                std::fs::rename(target, &backup)?;
                removed_files.last_mut().unwrap().moved = true;
                touched_parents.insert(parent.to_path_buf());
            }
        }

        #[cfg(test)]
        if tests::consume_mid_swap_crash() {
            // Simulate hard process kill mid-swap (leave moved/temp files & journal on disk without rollback!).
            return Err(Error::new(ErrorCode::Io, "SIMULATED_MID_SWAP_CRASH"));
        }

        // 3. Rename incoming staged files into place.
        for f in &mut staged_files {
            if let Some(p) = f.target.parent() {
                touched_parents.insert(p.to_path_buf());
            }
            match std::fs::symlink_metadata(&f.target) {
                Ok(m) if m.is_file() => {
                    std::fs::rename(&f.target, &f.original)?;
                    f.moved = true;
                }
                Ok(_) => return Err(Error::new(ErrorCode::Refused, "swap target is not a regular file")),
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
                Err(e) => return Err(e.into()),
            }
            std::fs::rename(&f.staged, &f.target)?;
            f.installed = true;
        }
        Ok(())
    })();

    #[cfg(test)]
    if run.as_ref().is_err_and(|e| e.message == "SIMULATED_MID_SWAP_CRASH") {
        // Hard crash: do NOT roll back so the test can exercise journal crash recovery on next open!
        return run;
    }

    let mut rollback_err = None;
    if run.is_err() {
        for f in staged_files.iter().rev() {
            let undo = if f.moved {
                std::fs::rename(&f.original, &f.target)
            } else if f.installed {
                std::fs::remove_file(&f.target)
            } else {
                Ok(())
            };
            if let Err(e) = undo {
                rollback_err = Some(e);
            }
        }
        for r in removed_files.iter().rev() {
            if r.moved
                && let Err(e) = std::fs::rename(&r.backup, &r.target)
            {
                rollback_err = Some(e);
            }
        }
    }

    for f in &staged_files {
        let _ = std::fs::remove_file(&f.staged);
        if run.is_ok() {
            let _ = std::fs::remove_file(&f.original);
        }
    }
    if run.is_ok() {
        for r in &removed_files {
            if r.moved {
                let _ = std::fs::remove_file(&r.backup);
            }
        }
        for p in touched_parents {
            let _ = crate::durable::flush_dir(&p);
        }
        for label in ["kiln-worlds", "kiln-terrain"] {
            if let Some(rel) = kiln_restore_folder(label) {
                let dir = install.path.join(rel);
                if dir.is_dir() {
                    prune_empty_subdirs(&dir);
                }
            }
        }
    } else {
        for d in created_dirs.iter().rev() {
            let _ = std::fs::remove_dir(d);
        }
    }

    if let Some(e) = rollback_err {
        return Err(Error::new(
            ErrorCode::Io,
            format!("save swap failed and rollback needs recovery: {e}"),
        ));
    }
    run
}

fn path_key(p: &Path) -> String {
    if cfg!(windows) {
        p.to_string_lossy().to_lowercase()
    } else {
        p.to_string_lossy().into_owned()
    }
}

// ---- crash recovery ----

fn recover_pending_locked(
    dirs: &DataDirs,
    install: &GameInstall,
    saves: &[SaveDir],
    running: &dyn Fn() -> Result<bool>,
) -> Result<Option<String>> {
    let Some(journal) = read_journal(dirs, &install.id)? else {
        return Ok(None);
    };
    if running()? {
        return Err(Error::new(
            ErrorCode::GameRunning,
            "An earlier profile save switch was interrupted. Close Enshrouded so Kiln can finish recovering your saves.",
        ));
    }

    cleanup_swap_temps(install, saves);

    if journal.phase == SwapPhase::Committed {
        let state = SavesOwnerState {
            format: 1,
            game_id: install.id.clone(),
            active: journal.to.clone(),
            updated: rfc3339(SystemTime::now()),
            last_backup_id: Some(journal.backup_id.clone()),
        };
        write_owner_state(dirs, &state)?;
        remove_journal(dirs, &install.id)?;
        return Ok(Some(format!(
            "Finished committing an interrupted save switch to {} (safety backup: {}).",
            journal.to.label(),
            journal.backup_id
        )));
    }

    // Phase::Swapping: decide whether to roll forward (if profile.json already points to `journal.to`)
    // or roll back cleanly to `journal.from` (default, safest).
    let active_game_owner = active_profile(dirs, install)
        .and_then(|pid| profile::get(dirs, &pid).ok())
        .map(|p| owner_for_profile(Some(&p)))
        .unwrap_or(SaveOwner::Shared);

    let to_path = PathBuf::from(&journal.to_stash_dir);
    let from_path = PathBuf::from(&journal.from_stash_dir);

    let (chosen_owner, chosen_dir, chosen_manifest, direction) = if active_game_owner == journal.to {
        if to_path.join(SET_JSON).is_file() {
            let m = verify_set_dir(&to_path)?;
            (journal.to.clone(), Some(to_path), Some(m), "completed")
        } else {
            (journal.to.clone(), None, None, "completed")
        }
    } else {
        let m = verify_set_dir(&from_path)?;
        (journal.from.clone(), Some(from_path), Some(m), "restored")
    };

    apply_set_to_live(install, saves, chosen_dir.as_deref(), chosen_manifest.as_ref())?;
    let state = SavesOwnerState {
        format: 1,
        game_id: install.id.clone(),
        active: chosen_owner.clone(),
        updated: rfc3339(SystemTime::now()),
        last_backup_id: Some(journal.backup_id.clone()),
    };
    write_owner_state(dirs, &state)?;
    remove_journal(dirs, &install.id)?;

    Ok(Some(format!(
        "Recovered an interrupted profile save switch and {direction} {} saves cleanly (safety backup: {}).",
        chosen_owner.label(),
        journal.backup_id
    )))
}

pub fn recover_pending_in(
    dirs: &DataDirs,
    install: &GameInstall,
    saves: &[SaveDir],
    running: &dyn Fn() -> Result<bool>,
) -> Result<Option<String>> {
    if install.kind != GameKind::Client || !journal_path(dirs, &install.id).is_file() {
        return Ok(None);
    }
    let _lock = backup_lock(dirs, install)?;
    let _core = new_build_lock(&install.path)?;
    recover_pending_locked(dirs, install, saves, running)
}

pub fn recover_pending(dirs: &DataDirs, install: &GameInstall) -> Result<Option<String>> {
    if install.kind != GameKind::Client || !journal_path(dirs, &install.id).is_file() {
        return Ok(None);
    }
    let saves = super::save_dirs(install)?;
    recover_pending_in(dirs, install, &saves, &|| game_is_running(install))
}

/// Runs at launcher startup across all known client installs so any interrupted swap is settled before the player plays.
pub fn recover_all(dirs: &DataDirs) -> Vec<String> {
    let mut notes = Vec::new();
    for g in crate::game::known(dirs).unwrap_or_default() {
        if g.kind != GameKind::Client {
            continue;
        }
        match recover_pending(dirs, &g) {
            Ok(Some(note)) => notes.push(format!("{}: {note}", g.id)),
            Ok(None) => {}
            Err(e) => notes.push(format!("{}: save recovery deferred: {}", g.id, e.message)),
        }
    }
    notes
}

// ---- core journaled swap ----

fn execute_swap_locked(
    dirs: &DataDirs,
    install: &GameInstall,
    saves: &[SaveDir],
    from: &SaveOwner,
    to: &SaveOwner,
    running: &dyn Fn() -> Result<bool>,
) -> Result<SwapReport> {
    if running()? {
        return Err(Error::new(
            ErrorCode::GameRunning,
            "Quit Enshrouded before switching to a profile with its own worlds and characters.",
        ));
    }

    let from_stash = stash_dir(dirs, &install.id, from);
    let to_stash = stash_dir(dirs, &install.id, to);

    // Verify incoming stash BEFORE touching anything!
    let to_manifest = if to_stash.join(SET_JSON).is_file() {
        Some(verify_set_dir(&to_stash)?)
    } else {
        None
    };

    // Phase 1: Automatic pre-swap safety backup (never lost even if disk fails mid-swap).
    let store = client_store(dirs, install, active_profile(dirs, install));
    let all_backup_dirs = with_kiln_world_dirs(install, saves);
    let note = format!("before switching saves from {} to {}", from.label(), to.label());
    let backup = backup_into(&store, &all_backup_dirs, BackupReason::ProfileSwap, Some(&note), None, None)?;
    let _ = prune_in(&store, Some(&backup.id));

    // Phase 2: Snapshot & verify outgoing owner's live saves into `from_stash` BEFORE mutating live folders.
    stash_live_saves(install, saves, from, &from_stash)?;

    // Re-check game didn't start while we were backing up & stashing.
    if running()? {
        return Err(Error::new(
            ErrorCode::GameRunning,
            "Enshrouded started during profile save preparation; active saves were not changed.",
        ));
    }

    // Phase 3: Write durable swap journal (from & to stashes + backup are all complete and verified on disk).
    let mut journal = SwapJournal {
        format: 1,
        game_id: install.id.clone(),
        from: from.clone(),
        to: to.clone(),
        from_stash_dir: from_stash.display().to_string(),
        to_stash_dir: to_stash.display().to_string(),
        backup_id: backup.id.clone(),
        phase: SwapPhase::Swapping,
        started: rfc3339(SystemTime::now()),
    };
    write_journal(dirs, &journal)?;

    // Phase 4: Atomically apply incoming save set to live save folders.
    let apply_res = apply_set_to_live(
        install,
        saves,
        to_manifest.as_ref().map(|_| to_stash.as_path()),
        to_manifest.as_ref(),
    );
    if let Err(e) = apply_res {
        #[cfg(test)]
        if e.message == "SIMULATED_MID_SWAP_CRASH" {
            return Err(e);
        }
        // Ordinary error was rolled back inside apply_set_to_live: clear journal and report safety backup.
        let _ = remove_journal(dirs, &install.id);
        return Err(Error::new(
            e.code,
            format!("{}; safety backup: {}", e.message, backup.id),
        ));
    }

    // Phase 5: Mark committed, update live owner pointer durably, then remove journal.
    journal.phase = SwapPhase::Committed;
    write_journal(dirs, &journal)?;
    let next_state = SavesOwnerState {
        format: 1,
        game_id: install.id.clone(),
        active: to.clone(),
        updated: rfc3339(SystemTime::now()),
        last_backup_id: Some(backup.id.clone()),
    };
    write_owner_state(dirs, &next_state)?;
    remove_journal(dirs, &install.id)?;

    Ok(SwapReport {
        swapped: true,
        from: from.clone(),
        to: to.clone(),
        backup_id: Some(backup.id),
        steam_cloud_warning: saves.iter().any(|d| d.steam_id.is_some()),
        recovery_note: None,
    })
}

pub fn sync_for_owner_in(
    dirs: &DataDirs,
    install: &GameInstall,
    saves: &[SaveDir],
    target: &SaveOwner,
    running: &dyn Fn() -> Result<bool>,
) -> Result<SwapReport> {
    if install.kind != GameKind::Client {
        return Ok(SwapReport {
            swapped: false,
            from: SaveOwner::Shared,
            to: target.clone(),
            backup_id: None,
            steam_cloud_warning: false,
            recovery_note: None,
        });
    }

    // Fast path for default shared profiles: when no journal exists, live owner is Shared, and target is Shared,
    // do zero save I/O.
    if *target == SaveOwner::Shared
        && !journal_path(dirs, &install.id).is_file()
        && read_owner_state(dirs, &install.id)?.active == SaveOwner::Shared
    {
        return Ok(SwapReport {
            swapped: false,
            from: SaveOwner::Shared,
            to: SaveOwner::Shared,
            backup_id: None,
            steam_cloud_warning: false,
            recovery_note: None,
        });
    }

    let _lock = backup_lock(dirs, install)?;
    let _core = new_build_lock(&install.path)?;
    let recovery_note = recover_pending_locked(dirs, install, saves, running)?;
    let current = read_owner_state(dirs, &install.id)?.active;
    if current == *target {
        return Ok(SwapReport {
            swapped: false,
            from: current,
            to: target.clone(),
            backup_id: None,
            steam_cloud_warning: false,
            recovery_note,
        });
    }
    let mut report = execute_swap_locked(dirs, install, saves, &current, target, running)?;
    report.recovery_note = recovery_note;
    Ok(report)
}

pub fn sync_for_owner(dirs: &DataDirs, install: &GameInstall, target: &SaveOwner) -> Result<SwapReport> {
    if install.kind != GameKind::Client {
        return Ok(SwapReport {
            swapped: false,
            from: SaveOwner::Shared,
            to: target.clone(),
            backup_id: None,
            steam_cloud_warning: false,
            recovery_note: None,
        });
    }
    if *target == SaveOwner::Shared
        && !journal_path(dirs, &install.id).is_file()
        && read_owner_state(dirs, &install.id)?.active == SaveOwner::Shared
    {
        return Ok(SwapReport {
            swapped: false,
            from: SaveOwner::Shared,
            to: SaveOwner::Shared,
            backup_id: None,
            steam_cloud_warning: false,
            recovery_note: None,
        });
    }
    let saves = super::save_dirs(install)?;
    sync_for_owner_in(dirs, install, &saves, target, &|| game_is_running(install))
}

/// Called from `profile::activate_inner` / `sfi::activate` right before committing `profile.json`.
pub(crate) fn sync_for_profile_activation(
    dirs: &DataDirs,
    install: &GameInstall,
    profile: &Profile,
) -> Result<Vec<String>> {
    if install.kind != GameKind::Client {
        return Ok(Vec::new());
    }
    let target = owner_for_profile(Some(profile));
    let report = sync_for_owner(dirs, install, &target)?;
    let mut notes = Vec::new();
    if let Some(rec) = report.recovery_note {
        notes.push(rec);
    }
    if report.swapped && report.steam_cloud_warning {
        notes.push(
            "Switched isolated worlds and characters in a Steam Cloud folder. If Steam asks about a cloud conflict on next launch, choose Local."
                .into(),
        );
    }
    Ok(notes)
}

/// True if `profile_id` currently owns live saves on any known install (blocks `profile::delete`).
pub fn is_live_owner(dirs: &DataDirs, profile_id: &str) -> Result<bool> {
    let want = SaveOwner::Profile { profile_id: profile_id.to_string() };
    for g in crate::game::known(dirs).unwrap_or_default() {
        if g.kind == GameKind::Client && read_owner_state(dirs, &g.id)?.active == want {
            return Ok(true);
        }
    }
    // Also inspect any `*.saves-owner.json` files directly (in case an install isn't registered in `known()`).
    for e in std::fs::read_dir(dirs.installs()).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if let Some(gid) = name.strip_suffix(".saves-owner.json")
            && read_owner_state(dirs, gid).is_ok_and(|st| st.active == want)
        {
            return Ok(true);
        }
    }
    Ok(false)
}

// ---- status & toggling isolation ----

fn list_stashed_profiles(dirs: &DataDirs, game_id: &str) -> Vec<StashedProfileInfo> {
    let mut out = Vec::new();
    for e in std::fs::read_dir(dirs.profiles()).into_iter().flatten().flatten() {
        let pid = e.file_name().to_string_lossy().into_owned();
        let Ok(p) = profile::get(dirs, &pid) else { continue };
        let set_file = stash_dir(dirs, game_id, &SaveOwner::Profile { profile_id: pid.clone() }).join(SET_JSON);
        let Ok(text) = std::fs::read_to_string(&set_file) else { continue };
        let Ok(m) = serde_json::from_str::<SaveSetManifest>(&text) else { continue };
        out.push(StashedProfileInfo {
            profile_id: p.id,
            profile_name: p.name,
            files: m.files,
            bytes: m.bytes,
            updated: m.updated,
        });
    }
    out.sort_by(|a, b| a.profile_name.to_lowercase().cmp(&b.profile_name.to_lowercase()));
    out
}

pub fn status_in(
    dirs: &DataDirs,
    install: &GameInstall,
    saves: &[SaveDir],
    running: &dyn Fn() -> Result<bool>,
) -> Result<ProfileSavesStatus> {
    let mut recovery_note = None;
    let mut pending_recovery = false;
    if install.kind == GameKind::Client && journal_path(dirs, &install.id).is_file() {
        if running()? {
            pending_recovery = true;
        } else {
            recovery_note = recover_pending_in(dirs, install, saves, running)?;
        }
    }
    let active_id = active_profile(dirs, install);
    let active_prof = active_id.as_deref().and_then(|id| profile::get(dirs, id).ok());
    let live_owner = read_owner_state(dirs, &install.id)?.active;
    Ok(ProfileSavesStatus {
        game_id: install.id.clone(),
        active_profile_id: active_id,
        active_profile_name: active_prof.as_ref().map(|p| p.name.clone()),
        isolated: active_prof.as_ref().is_some_and(|p| p.isolated_saves),
        live_owner,
        steam_cloud: saves.iter().any(|d| d.steam_id.is_some()),
        recovery_note,
        pending_recovery,
        stashed_profiles: list_stashed_profiles(dirs, &install.id),
    })
}

pub fn status(dirs: &DataDirs, install: &GameInstall) -> Result<ProfileSavesStatus> {
    let saves = super::save_dirs(install)?;
    status_in(dirs, install, &saves, &|| game_is_running(install))
}

pub fn set_profile_isolation(
    dirs: &DataDirs,
    profile_id: &str,
    install: Option<&GameInstall>,
    isolated: bool,
    seed_mode: Option<SeedMode>,
) -> Result<SetIsolationResult> {
    match install {
        Some(inst) => {
            let saves = super::save_dirs(inst)?;
            set_profile_isolation_in(
                dirs,
                profile_id,
                Some((inst, saves.as_slice())),
                isolated,
                seed_mode,
                &|| game_is_running(inst),
            )
        }
        None => set_profile_isolation_in(dirs, profile_id, None, isolated, seed_mode, &|| Ok(false)),
    }
}

pub fn set_profile_isolation_in(
    dirs: &DataDirs,
    profile_id: &str,
    install: Option<(&GameInstall, &[SaveDir])>,
    isolated: bool,
    seed_mode: Option<SeedMode>,
    running: &dyn Fn() -> Result<bool>,
) -> Result<SetIsolationResult> {
    let mut prof = profile::get(dirs, profile_id)?;
    let prof_owner = SaveOwner::Profile { profile_id: prof.id.clone() };
    let mut backup_id = None;
    let mut steam_cloud_warning = false;

    if let Some((inst, saves)) = install
        && inst.kind == GameKind::Client
    {
        steam_cloud_warning = saves.iter().any(|d| d.steam_id.is_some());
        let _lock = backup_lock(dirs, inst)?;
        let _core = new_build_lock(&inst.path)?;
        let _ = recover_pending_locked(dirs, inst, saves, running)?;

        let active_here = active_profile(dirs, inst).as_deref() == Some(prof.id.as_str());
        let live = read_owner_state(dirs, &inst.id)?.active;
        let p_stash = stash_dir(dirs, &inst.id, &prof_owner);

        if isolated && !prof.isolated_saves {
            let seed = seed_mode.unwrap_or_else(|| {
                if p_stash.join(SET_JSON).is_file() {
                    SeedMode::KeepExisting
                } else {
                    SeedMode::CopyCurrent
                }
            });

            if active_here {
                if running()? {
                    return Err(Error::new(
                        ErrorCode::GameRunning,
                        "Quit Enshrouded before enabling isolated saves on the active profile.",
                    ));
                }
                match seed {
                    SeedMode::CopyCurrent => {
                        // Safety backup + stash Shared (so switching back to shared keeps a verified copy),
                        // while current live saves remain in place and become owned by this profile!
                        let store = client_store(dirs, inst, Some(prof.id.clone()));
                        let all_dirs = with_kiln_world_dirs(inst, saves);
                        let note = format!("before isolating saves for profile \"{}\"", prof.name);
                        let bk = backup_into(&store, &all_dirs, BackupReason::ProfileSwap, Some(&note), None, None)?;
                        let _ = prune_in(&store, Some(&bk.id));
                        backup_id = Some(bk.id.clone());

                        let prev_stash = stash_dir(dirs, &inst.id, &live);
                        stash_live_saves(inst, saves, &live, &prev_stash)?;
                        stash_live_saves(inst, saves, &prof_owner, &p_stash)?;
                        write_owner_state(
                            dirs,
                            &SavesOwnerState {
                                format: 1,
                                game_id: inst.id.clone(),
                                active: prof_owner.clone(),
                                updated: rfc3339(SystemTime::now()),
                                last_backup_id: Some(bk.id),
                            },
                        )?;
                    }
                    SeedMode::Empty => {
                        write_empty_stash(&inst.id, &prof_owner, &p_stash)?;
                        let rep = execute_swap_locked(dirs, inst, saves, &live, &prof_owner, running)?;
                        backup_id = rep.backup_id;
                    }
                    SeedMode::KeepExisting => {
                        if !p_stash.join(SET_JSON).is_file() {
                            write_empty_stash(&inst.id, &prof_owner, &p_stash)?;
                        }
                        let rep = execute_swap_locked(dirs, inst, saves, &live, &prof_owner, running)?;
                        backup_id = rep.backup_id;
                    }
                }
            } else {
                // Inactive profile: prepare its stash without touching live saves.
                match seed {
                    SeedMode::CopyCurrent => {
                        if running()? {
                            return Err(Error::new(
                                ErrorCode::GameRunning,
                                "Quit Enshrouded before copying active saves into another profile.",
                            ));
                        }
                        stash_live_saves(inst, saves, &prof_owner, &p_stash)?;
                    }
                    SeedMode::Empty => {
                        write_empty_stash(&inst.id, &prof_owner, &p_stash)?;
                    }
                    SeedMode::KeepExisting => {
                        if p_stash.join(SET_JSON).is_file() {
                            verify_set_dir(&p_stash)?;
                        } else {
                            write_empty_stash(&inst.id, &prof_owner, &p_stash)?;
                        }
                    }
                }
            }
        } else if !isolated && prof.isolated_saves && live == prof_owner {
            if running()? {
                return Err(Error::new(
                    ErrorCode::GameRunning,
                    "Quit Enshrouded before switching this profile back to shared saves.",
                ));
            }
            // Stashes this profile's live saves (never deletes them!) and restores Shared.
            let rep = execute_swap_locked(dirs, inst, saves, &prof_owner, &SaveOwner::Shared, running)?;
            backup_id = rep.backup_id;
        }
    }

    if prof.isolated_saves != isolated {
        prof.isolated_saves = isolated;
        prof = profile::save(dirs, &prof)?;
    }

    let status = match install {
        Some((inst, saves)) => Some(status_in(dirs, inst, saves, running)?),
        None => None,
    };

    Ok(SetIsolationResult {
        profile: prof,
        status,
        backup_id,
        steam_cloud_warning,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::game::{PathMode, Platform};
    use std::cell::Cell;
    use std::sync::atomic::{AtomicU64, Ordering};

    thread_local! {
        static CRASH_MID_SWAP: Cell<bool> = const { Cell::new(false) };
    }

    pub(super) fn consume_mid_swap_crash() -> bool {
        CRASH_MID_SWAP.with(|c| c.replace(false))
    }

    struct TempEnv {
        root: PathBuf,
        dirs: DataDirs,
        install: GameInstall,
        remote: PathBuf,
        saves: Vec<SaveDir>,
    }

    impl TempEnv {
        fn new(name: &str) -> Self {
            static NEXT: AtomicU64 = AtomicU64::new(0);
            let root = std::env::temp_dir().join(format!(
                "kiln-prof-saves-unit-{name}-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            let _ = std::fs::remove_dir_all(&root);
            let dirs = DataDirs::at(root.join("data"));
            let game = root.join("game");
            let remote = root.join("steam/userdata/12345/1203620/remote");
            std::fs::create_dir_all(game.join("kiln")).unwrap();
            std::fs::write(game.join("enshrouded.exe"), b"MZ").unwrap();
            std::fs::create_dir_all(&remote).unwrap();
            let install = GameInstall {
                id: format!("ps-{name}"),
                kind: GameKind::Client,
                path: game,
                exe: "enshrouded.exe".into(),
                app_id: crate::CLIENT_APP_ID,
                library: None,
                platform: Platform::Proton,
                prefix: None,
                build_id: None,
                exe_sha256: None,
                steam_flavor: None,
                path_mode: PathMode::Copy,
                source: "manual".into(),
            };
            let saves = vec![SaveDir {
                label: "steam-12345".into(),
                path: remote.clone(),
                steam_id: Some("12345".into()),
                recursive: false,
            }];
            Self { root, dirs, install, remote, saves }
        }
    }

    impl Drop for TempEnv {
        fn drop(&mut self) {
            crate::saves::set_test_save_dirs(None);
            let _ = std::fs::remove_dir_all(&self.root);
        }
    }

    #[test]
    fn simulated_mid_swap_crash_recovers_all_files_on_next_open() {
        let env = TempEnv::new("mid-crash");
        let creative = profile::create(&env.dirs, "Creative", None).unwrap();
        let regular = profile::create(&env.dirs, "Regular", None).unwrap();
        profile::activate(&env.dirs, &regular.id, &env.install).unwrap();

        std::fs::write(env.remote.join("world0.ksd"), b"SV2C-shared-world-bytes").unwrap();
        std::fs::write(env.remote.join("character0.ksd"), b"SV2C-shared-char-bytes").unwrap();
        std::fs::write(env.remote.join("user_settings.json"), b"{\"keep\":true}").unwrap();

        // Seed creative (inactive) with empty saves
        set_profile_isolation_in(
            &env.dirs, &creative.id, Some((&env.install, &env.saves)), true, Some(SeedMode::Empty), &|| Ok(false),
        ).unwrap();

        // Inject hard crash mid-swap from Shared -> Creative
        CRASH_MID_SWAP.with(|c| c.set(true));
        let err = sync_for_owner_in(
            &env.dirs, &env.install, &env.saves,
            &SaveOwner::Profile { profile_id: creative.id.clone() }, &|| Ok(false),
        ).unwrap_err();
        assert_eq!(err.message, "SIMULATED_MID_SWAP_CRASH");
        // Live saves were moved away mid-crash and journal stays on disk!
        assert!(!env.remote.join("world0.ksd").exists());
        assert!(journal_path(&env.dirs, &env.install.id).is_file());

        // Recovery on next open restores EVERY shared save file byte-identically!
        let note = recover_pending_in(&env.dirs, &env.install, &env.saves, &|| Ok(false))
            .unwrap()
            .expect("recovery note");
        assert!(note.contains("restored"));
        assert!(!journal_path(&env.dirs, &env.install.id).exists());
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-shared-world-bytes");
        assert_eq!(std::fs::read(env.remote.join("character0.ksd")).unwrap(), b"SV2C-shared-char-bytes");
        assert_eq!(std::fs::read(env.remote.join("user_settings.json")).unwrap(), b"{\"keep\":true}");
    }

    #[test]
    fn corrupted_target_stash_refuses_before_mutating_live_saves() {
        let env = TempEnv::new("corrupt-stash");
        let creative = profile::create(&env.dirs, "Creative", None).unwrap();
        std::fs::write(env.remote.join("world0.ksd"), b"SV2C-live-shared").unwrap();

        set_profile_isolation_in(
            &env.dirs, &creative.id, Some((&env.install, &env.saves)), true, Some(SeedMode::CopyCurrent), &|| Ok(false),
        ).unwrap();
        let stashed = stash_dir(&env.dirs, &env.install.id, &SaveOwner::Profile { profile_id: creative.id.clone() })
            .join("steam-12345/world0.ksd");
        std::fs::write(&stashed, b"CORRUPTED").unwrap();

        let err = sync_for_owner_in(
            &env.dirs, &env.install, &env.saves,
            &SaveOwner::Profile { profile_id: creative.id.clone() }, &|| Ok(false),
        ).unwrap_err();
        assert_eq!(err.code, ErrorCode::HashMismatch);
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-live-shared");
        assert!(!journal_path(&env.dirs, &env.install.id).exists());
    }

    #[test]
    fn profile_activate_and_deactivate_swap_isolated_saves_end_to_end() {
        let env = TempEnv::new("activate-swap");
        crate::saves::set_test_save_dirs(Some(env.saves.clone()));

        let regular = profile::create(&env.dirs, "Regular", None).unwrap();
        let creative = profile::create(&env.dirs, "Creative", None).unwrap();
        std::fs::write(env.remote.join("world0.ksd"), b"SV2C-regular-world").unwrap();

        profile::activate(&env.dirs, &regular.id, &env.install).unwrap();
        // Enable isolated saves on inactive Creative with SeedMode::CopyCurrent -> then switch to Creative!
        set_profile_isolation(&env.dirs, &creative.id, Some(&env.install), true, Some(SeedMode::CopyCurrent)).unwrap();
        // Verify ProfileSummary exposes isolated_saves
        let summaries = profile::list(&env.dirs).unwrap();
        assert!(summaries.iter().find(|s| s.id == creative.id).unwrap().isolated_saves);
        assert!(!summaries.iter().find(|s| s.id == regular.id).unwrap().isolated_saves);

        // Activate Creative via profile::activate -> live owner switches to Creative!
        let act = profile::activate(&env.dirs, &creative.id, &env.install).unwrap();
        assert!(act.warnings.iter().any(|w| w.contains("Steam Cloud")), "Steam Cloud reminder in activation notes: {:?}", act.warnings);
        assert_eq!(read_owner_state(&env.dirs, &env.install.id).unwrap().active, SaveOwner::Profile { profile_id: creative.id.clone() });
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-regular-world");

        // Player edits Creative's world
        std::fs::write(env.remote.join("world0.ksd"), b"SV2C-creative-castle").unwrap();

        // Activate Regular -> Creative stashed, Regular restored!
        profile::activate(&env.dirs, &regular.id, &env.install).unwrap();
        assert_eq!(read_owner_state(&env.dirs, &env.install.id).unwrap().active, SaveOwner::Shared);
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-regular-world");

        // Activate Creative again -> Creative castle comes back!
        profile::activate(&env.dirs, &creative.id, &env.install).unwrap();
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-creative-castle");

        // Deactivate ("No profile") -> Creative stashed, Shared restored!
        profile::deactivate(&env.dirs, &env.install).unwrap();
        assert_eq!(read_owner_state(&env.dirs, &env.install.id).unwrap().active, SaveOwner::Shared);
        assert_eq!(std::fs::read(env.remote.join("world0.ksd")).unwrap(), b"SV2C-regular-world");
    }
}
