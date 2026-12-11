// SPDX-License-Identifier: MIT
//! Where a mod is installed in the active game, for the launcher's "Open folder" (0.2.0-dev.32.37; HTR: a player
//! could not find Building Tools' `BuildingTools.ini` through Open folder, which showed the Library copy).
//!
//! A mod's own folder in the game is wherever activation puts it for its engine's plugin to read:
//! - ShroudForge and SET: their mods folder ([`engine_mods::placed_folder_routed`]);
//! - Greeneye, Flame, Enshrouded ModLoader, EMF Lua mods, and EML mods a native DLL reads: the folder
//!   [`engine_mods::game_path_of`] names (Kiln's copy, or the player's own folder of the same mod);
//! - Copy mode (a Flatpak or Snap Steam, or a missing `Z:`): every kind's copy `<game>/kiln/profiles/<pid>/<kind>/<id>`.
//!
//! A Kiln or native mod in Z or native mode has no folder in the game: the game loads it from its Library folder, so the
//! launcher says so and opens the Library copy. A folder is named only when it is there: a real folder (no link, none on
//! the way from its root) below the root Kiln itself decided on (the game folder, or ShroudForge's mods folder, which
//! its own config may put elsewhere). The mod's id is a name in the Library, never a path, and must be a folder name
//! Windows can hold, so a manifest cannot point the answer anywhere else. ShroudForge's own folder may be named relative to
//! the game (`..\SFMods`): its `..` are taken by name, as Windows takes them, before the check.
//!
//! The answer is a hint for the window, not a permission: "Open folder" shows a folder in the desktop's file manager
//! (`app_open_path`, never runs anything), so a folder swapped for a link after this check only shows another folder. On
//! Windows a junction or any other reparse point counts as a link; names are compared as Kiln wrote them (every path here
//! starts from the game folder's own spelling, so case never differs).
//!
//! [`writes_game_root`]: the kinds whose mods write settings and ini files next to `enshrouded.exe` (ShroudForge's
//! `BuildingTools.ini`), so their menu offers "Open game folder".

use crate::engine_mods;
use crate::game::{GameInstall, PathMode};
use crate::manifest::ModKind;
use crate::paths::DataDirs;
use crate::profile::{Profile, ProfileMod};
use serde::{Deserialize, Serialize};
use std::path::{Component, Path, PathBuf};

/// One mod of the profile and where it is in the game.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModFolder {
    pub kind: ModKind,
    pub id: String,
    /// The mod's own folder in the game (a host path), when it is there now. None: the game loads it from the Library, or
    /// it is not placed (switched off, not activated yet).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub installed: Option<String>,
}

/// [`folders`]' answer.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModFolders {
    /// The profile's mods, in the profile's order.
    pub mods: Vec<ModFolder>,
    /// The kinds whose mods write files into the game folder itself ([`writes_game_root`]).
    pub game_root_kinds: Vec<ModKind>,
}

/// Do mods of this kind write their settings and ini files into the game folder itself, next to `enshrouded.exe`?
/// ShroudForge's mods do (Building Tools' `BuildingTools.ini` and log), EML packs' DLL halves do, and a native DLL mod
/// runs with the game folder as its working directory. A mod's files cannot be read for it (the files a mod writes are
/// whatever its code does), so the kind decides.
pub fn writes_game_root(kind: ModKind) -> bool {
    matches!(kind, ModKind::ShroudForge | ModKind::Eml | ModKind::Native)
}

/// `path` as a folder to open: a real folder (not a link, none on the way) strictly below `root`, reached by plain
/// names only. None for anything else.
fn contained_dir(root: &Path, path: &Path) -> Option<PathBuf> {
    let rel = path.strip_prefix(root).ok()?;
    if rel.as_os_str().is_empty() || rel.components().any(|c| !matches!(c, Component::Normal(_))) {
        return None;
    }
    engine_mods::refuse_symlink_path(root, path).ok()?;
    std::fs::symlink_metadata(path).ok()?.is_dir().then(|| path.to_path_buf())
}

/// `path` with its `.` and `..` taken by name (Windows' rule, and ShroudForge's: a `..` above the root stays at the root).
fn by_name(path: &Path) -> PathBuf {
    let mut out = PathBuf::new();
    for c in path.components() {
        match c {
            Component::CurDir => {}
            Component::ParentDir => {
                if matches!(out.components().next_back(), Some(Component::Normal(_))) {
                    out.pop();
                }
            }
            c => out.push(c.as_os_str()),
        }
    }
    out
}

/// What every mod of one answer shares: ShroudForge's route (kiln.json, read once and only when a ShroudForge or SET mod
/// asks) and whether the game runs Copy mode.
struct Ctx<'a> {
    dirs: &'a DataDirs,
    game: &'a GameInstall,
    profile: &'a Profile,
    route: std::cell::OnceCell<crate::sfi_routing::Route>,
    copy: bool,
}

impl<'a> Ctx<'a> {
    fn new(dirs: &'a DataDirs, game: &'a GameInstall, profile: &'a Profile) -> Self {
        let copy = crate::game::path_mode(game, dirs).is_ok_and(|mode| mode == PathMode::Copy);
        Ctx { dirs, game, profile, route: std::cell::OnceCell::new(), copy }
    }

    fn installed(&self, kind: ModKind, m: &ProfileMod) -> Option<PathBuf> {
        // an id Windows cannot hold as a folder name is no folder of the game's
        if !engine_mods::is_game_folder_name(&m.id) {
            return None;
        }
        let game_dir = self.game.path.as_path();
        // the folder the engine's plugin reads: Kiln's copy there, or the player's own of the same mod
        if let Some(found) = engine_mods::game_path_of(self.dirs, kind, m, game_dir).and_then(|p| contained_dir(game_dir, &p)) {
            return Some(found);
        }
        // ShroudForge's and SET's mods folders: ShroudForge's own config may name one outside the game
        if matches!(kind, ModKind::ShroudForge | ModKind::Set) {
            let route = self.route.get_or_init(|| crate::sfi_routing::route_of(game_dir));
            if let Some(p) = engine_mods::placed_folder_routed(kind, game_dir, &m.id, route) {
                let root = if kind == ModKind::ShroudForge { by_name(&route.sf_mods(game_dir)) } else { game_dir.to_path_buf() };
                if let Some(found) = contained_dir(&root, &by_name(&p)) {
                    return Some(found);
                }
            }
        }
        // Copy mode: the game runs a copy of every enabled mod under kiln/profiles
        if self.copy {
            let copy = game_dir.join(crate::paths::game::COPY_PROFILES).join(&self.profile.id).join(kind.as_str()).join(&m.id);
            return contained_dir(game_dir, &copy);
        }
        None
    }
}

/// The mod's own folder in the game, when there is one ([module docs](self)); `profile`: the one the mod is in.
pub fn installed(dirs: &DataDirs, game: &GameInstall, profile: &Profile, kind: ModKind, m: &ProfileMod) -> Option<PathBuf> {
    Ctx::new(dirs, game, profile).installed(kind, m)
}

/// Where each mod of `profile` is in `game` (the launcher asks every few seconds while the Mods page shows: kiln.json and
/// the prefix are read once per answer, then a few stat calls per mod).
pub fn folders(dirs: &DataDirs, game: &GameInstall, profile: &Profile) -> ModFolders {
    let ctx = Ctx::new(dirs, game, profile);
    let mods = ModKind::ALL.into_iter()
        .flat_map(|k| profile.mods.list(k).iter().map(move |m| (k, m)))
        .map(|(kind, m)| ModFolder {
            kind,
            id: m.id.clone(),
            installed: ctx.installed(kind, m).map(|p| p.to_string_lossy().into_owned()),
        })
        .collect();
    ModFolders { mods, game_root_kinds: ModKind::ALL.into_iter().filter(|k| writes_game_root(*k)).collect() }
}

/// [`folders`] by ids (the launcher's command).
pub fn folders_ids(dirs: &DataDirs, game: &GameInstall, profile_id: &str) -> crate::Result<ModFolders> {
    let p = crate::profile::get(dirs, profile_id)?;
    Ok(folders(dirs, game, &p))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(tag: &str) -> PathBuf {
        let p = std::env::temp_dir().join(format!("km-mod-folder-unit-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&p);
        std::fs::create_dir_all(&p).unwrap();
        p.canonicalize().unwrap()
    }

    #[test]
    fn dots_are_taken_by_name_and_never_climb_above_the_root() {
        assert_eq!(by_name(Path::new("/g/game/../SFMods/./x")), PathBuf::from("/g/SFMods/x"));
        assert_eq!(by_name(Path::new("/../../x")), PathBuf::from("/x"));
        assert_eq!(by_name(Path::new("/g/game")), PathBuf::from("/g/game"));
    }

    #[test]
    fn only_a_real_folder_strictly_below_the_root_is_named() {
        let t = tmp("contained");
        let root = t.join("game");
        std::fs::create_dir_all(root.join("mods/a")).unwrap();
        std::fs::write(root.join("mods/file"), b"x").unwrap();
        std::fs::create_dir_all(t.join("outside")).unwrap();
        assert_eq!(contained_dir(&root, &root.join("mods/a")), Some(root.join("mods/a")));
        // the root itself, a file, a missing folder, a climb out, a path elsewhere (an absolute id replaces the root on join)
        assert_eq!(contained_dir(&root, &root), None);
        assert_eq!(contained_dir(&root, &root.join("mods/file")), None);
        assert_eq!(contained_dir(&root, &root.join("mods/missing")), None);
        assert_eq!(contained_dir(&root, &root.join("mods/../../outside")), None);
        assert_eq!(contained_dir(&root, &root.join(t.join("outside"))), None);
        assert_eq!(contained_dir(&root, &t.join("outside")), None);
        let _ = std::fs::remove_dir_all(&t);
    }

    #[cfg(unix)]
    #[test]
    fn a_link_at_or_above_the_folder_is_never_named() {
        let t = tmp("unix-link");
        let root = t.join("game");
        std::fs::create_dir_all(root.join("mods")).unwrap();
        std::fs::create_dir_all(t.join("outside/a")).unwrap();
        std::os::unix::fs::symlink(t.join("outside/a"), root.join("mods/a")).unwrap();
        std::os::unix::fs::symlink(t.join("outside"), root.join("linked")).unwrap();
        assert_eq!(contained_dir(&root, &root.join("mods/a")), None);
        assert_eq!(contained_dir(&root, &root.join("linked/a")), None);
        let _ = std::fs::remove_dir_all(&t);
    }

    #[cfg(windows)]
    fn junction_at(junction: &Path, target: &Path) {
        use std::os::windows::process::CommandExt;
        let output = std::process::Command::new("cmd").args(["/D", "/V:OFF", "/C"])
            .raw_arg(r#"mklink /J "%KILN_PATH_JUNCTION%" "%KILN_PATH_TARGET%""#)
            .env("KILN_PATH_JUNCTION", junction).env("KILN_PATH_TARGET", target).output().unwrap();
        assert!(output.status.success(), "mklink: {output:?}");
    }

    #[cfg(windows)]
    #[test]
    fn a_windows_junction_at_or_above_the_folder_is_never_named() {
        let t = tmp("junction");
        let root = t.join("game");
        std::fs::create_dir_all(root.join("mods/real")).unwrap();
        std::fs::create_dir_all(t.join("outside/a")).unwrap();
        junction_at(&root.join("mods/a"), &t.join("outside/a"));
        junction_at(&root.join("linked"), &t.join("outside"));
        assert_eq!(contained_dir(&root, &root.join("mods/real")), Some(root.join("mods/real")));
        assert_eq!(contained_dir(&root, &root.join("mods/a")), None);
        assert_eq!(contained_dir(&root, &root.join("linked/a")), None);
        // a drive-absolute or rooted path is elsewhere, whatever its case
        assert_eq!(contained_dir(&root, Path::new(r"C:\Windows")), None);
        assert_eq!(contained_dir(&root, Path::new(r"\\?\C:\Windows")), None);
        let _ = std::fs::remove_dir_all(&t);
    }
}
