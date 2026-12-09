//! "Remove replaced versions" (kiln_manage::replaced, 0.2.0-dev.32.17; `removeReplacedVersions` in the launcher's
//! settings.json, off by default): an update or import that replaces a mod's version in a profile removes the version it
//! left from the Library when Clean up would (no profile and no game's profile file lists it, no roll back keeps it).
//! Off, nothing changes; a version another profile uses, or one `keepVersions` keeps for a roll back, stays; a kept one
//! the update pushes out is removed when unused; while the game runs nothing goes and the add says so; Undo never puts back a version the
//! Library no longer has.

use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use kiln_manage::{kept, quick};
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    static NEXT: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
    let seq = NEXT.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let p = std::env::temp_dir().join(format!("km-replaced-{tag}-{}-{seq}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

/// A game with Kiln in it (copy mode, no prefix), known to the launcher, not running.
struct World {
    _t: Tmp,
    root: PathBuf,
    dirs: DataDirs,
    g: GameInstall,
}

fn world(tag: &str, settings: &str) -> World {
    let t = tmp(tag);
    let root = t.0.clone();
    let dirs = DataDirs::at(root.join("data"));
    let game = root.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let g = GameInstall {
        id: "g-replaced".into(), kind: GameKind::Client, path: game, exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: None, build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Copy, source: "manual".into(),
    };
    kiln_manage::game::write_record(&dirs, &g, None).unwrap();
    put(&dirs.root, "settings.json", settings.as_bytes());
    World { _t: t, root, dirs, g }
}

impl World {
    /// A Kiln mod folder, "Big Stacks" (id stacks) in `version`.
    fn stacks(&self, version: &str) -> PathBuf {
        let d = self.root.join(format!("src/stacks-{version}"));
        put(&d, "kiln.mod.json", format!(r#"{{ "id": "stacks", "name": "Big Stacks", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both" }}"#).as_bytes());
        put(&d, "M.dll", format!("stacks {version}").as_bytes());
        d
    }
    /// Drops it on the launcher (quick::add: import, into the active profile, profile.json written).
    fn drop_stacks(&self, version: &str, running: bool) -> quick::AddReport {
        quick::add_with(&self.dirs, &self.g, &[self.stacks(version)], running, &mut NoProgress).unwrap()
    }
    fn pid(&self) -> String {
        profile::read_game_profile(&self.g.path).unwrap().expect("profile.json").id
    }
    /// The Library's versions of Big Stacks: (version, kept for a roll back?), in the list's order.
    fn versions(&self) -> Vec<(String, bool)> {
        library::list(&self.dirs, Some(ModKind::Kiln)).unwrap().into_iter().find(|e| e.id == "stacks")
            .map(|e| e.versions.into_iter().map(|v| (v.version, v.kept.is_some())).collect()).unwrap_or_default()
    }
    fn in_profile(&self, profile_id: &str) -> Vec<String> {
        profile::get(&self.dirs, profile_id).unwrap().mods.kiln.iter().map(|m| m.version.clone()).collect()
    }
    fn entry(&self, version: &str) -> LibraryRef {
        library::list(&self.dirs, Some(ModKind::Kiln)).unwrap().into_iter().find(|e| e.id == "stacks").unwrap().versions.into_iter()
            .find(|v| v.version == version).map(|v| LibraryRef { kind: ModKind::Kiln, id: "stacks".into(), version: v.version, hash: v.hash })
            .expect("in the Library")
    }
}

fn v(s: &str, kept: bool) -> (String, bool) {
    (s.to_string(), kept)
}

#[test]
fn an_update_removes_the_version_it_replaced_when_nothing_uses_it() {
    let w = world("unused", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    let first = w.drop_stacks("1.0.0", false);
    assert!(first.removed_from_library.is_empty(), "a new mod replaces nothing");
    let r = w.drop_stacks("1.1.0", false);
    assert_eq!(r.removed_from_library.iter().map(|m| (m.name.as_str(), m.version.as_str())).collect::<Vec<_>>(), [("Big Stacks", "1.0.0")]);
    assert!(r.not_removed.is_empty() && r.notices.is_empty(), "{:?}", r.notices);
    assert_eq!(w.versions(), [v("1.1.0", false)]);
    // the game runs the new one, and Clean up finds nothing left to do
    assert_eq!(profile::read_game_profile(&w.g.path).unwrap().unwrap().mods.kiln[0].version.as_deref(), Some("1.1.0"));
    assert!(library::unused(&w.dirs).unwrap().is_empty());
}

#[test]
fn a_version_another_profile_uses_stays() {
    let w = world("other-profile", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    // a second profile, not loaded, lists 1.0.0 too
    let old = w.entry("1.0.0");
    let mut other = profile::create(&w.dirs, "Old run", None).unwrap();
    other.mods.kiln.push(ProfileMod { id: old.id.clone(), version: old.version.clone(), hash: old.hash.clone(), enabled: true });
    let other = profile::save(&w.dirs, &other).unwrap();
    let r = w.drop_stacks("1.1.0", false);
    assert!(r.removed_from_library.is_empty() && r.not_removed.is_empty() && r.notices.is_empty(), "{r:?}");
    assert_eq!(w.versions(), [v("1.1.0", false), v("1.0.0", false)]);
    assert_eq!(w.in_profile(&other.id), ["1.0.0"]);
    assert_eq!(w.in_profile(&w.pid()), ["1.1.0"]);
}

#[test]
fn with_the_setting_off_every_version_stays() {
    for settings in [r#"{ "keepVersions": 0 }"#, r#"{ "removeReplacedVersions": false, "keepVersions": 0 }"#, r#"{ "removeReplacedVersions": "yes", "keepVersions": 0 }"#] {
        let w = world("off", settings);
        w.drop_stacks("1.0.0", false);
        let r = w.drop_stacks("1.1.0", false);
        assert!(r.removed_from_library.is_empty() && r.not_removed.is_empty(), "{settings}: {r:?}");
        assert_eq!(w.versions(), [v("1.1.0", false), v("1.0.0", false)], "{settings}");
        // Clean up still offers it, as before
        assert_eq!(library::unused(&w.dirs).unwrap(), [w.entry("1.0.0")], "{settings}");
    }
}

/// `keepVersions` keeps its meaning: the version an update keeps for a roll back stays (with its settings, Roll back
/// still works); a later update removes the older copy it pushes past the count, only when unused.
#[test]
fn roll_back_copies_within_the_count_stay_and_the_pushed_past_copy_goes() {
    let w = world("kept", r#"{ "removeReplacedVersions": true, "keepVersions": 1 }"#);
    w.drop_stacks("1.0.0", false);
    let r = w.drop_stacks("1.1.0", false);
    assert!(r.removed_from_library.is_empty() && r.not_removed.is_empty(), "{r:?}");
    assert_eq!(w.versions(), [v("1.1.0", false), v("1.0.0", true)]);
    let r = w.drop_stacks("1.2.0", false);
    assert_eq!(r.removed_from_library.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"], "{r:?}");
    assert_eq!(w.versions(), [v("1.2.0", false), v("1.1.0", true)]);
    assert!(library::unused(&w.dirs).unwrap().is_empty());
    // the roll back copy works as before
    let back = kept::rollback(&w.dirs, Some(&w.g), &w.pid(), ModKind::Kiln, "stacks", None).unwrap();
    assert_eq!(back.to.version, "1.1.0");
    assert_eq!(w.in_profile(&w.pid()), ["1.1.0"]);
    // a roll back is no update: 1.2.0 is kept now, nothing was removed
    assert_eq!(w.versions(), [v("1.1.0", false), v("1.2.0", true)]);
}

/// The sweep removes only copies this update pushes past the retention count, never ones still kept.
#[test]
fn kept_versions_within_the_count_are_untouched() {
    let w = world("kept-two", r#"{ "removeReplacedVersions": true, "keepVersions": 2 }"#);
    for version in ["1.0.0", "1.1.0", "1.2.0"] {
        let r = w.drop_stacks(version, false);
        assert!(r.removed_from_library.is_empty(), "{version}: {r:?}");
    }
    assert_eq!(w.versions(), [v("1.2.0", false), v("1.1.0", true), v("1.0.0", true)]);
    let r = w.drop_stacks("1.3.0", false);
    assert_eq!(r.removed_from_library.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"]);
    assert_eq!(w.versions(), [v("1.3.0", false), v("1.2.0", true), v("1.1.0", true)]);
}

/// The toast's Undo after the old version went: the profile keeps the new one instead of naming a version the Library
/// does not have (the launcher says the earlier version is gone).
#[test]
fn undo_after_the_old_version_went_keeps_the_new_one() {
    let w = world("undo", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let r = w.drop_stacks("1.1.0", false);
    assert_eq!(r.removed_from_library.len(), 1);
    let p = quick::revert(&w.dirs, r.profile_id.as_deref().unwrap(), &r.changes).unwrap();
    assert_eq!(p.mods.kiln.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.1.0"]);
    // with the old version still there (setting off), Undo goes back to it as before
    let w = world("undo-off", r#"{ "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let r = w.drop_stacks("1.1.0", false);
    let p = quick::revert(&w.dirs, r.profile_id.as_deref().unwrap(), &r.changes).unwrap();
    assert_eq!(p.mods.kiln.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"]);
}

/// While the game runs, its profile.json still names the old version (Play writes it again): nothing goes, the add
/// stands and says the old version stays for now.
#[test]
fn while_the_game_runs_the_old_version_stays_and_the_add_says_so() {
    let w = world("running", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let r = w.drop_stacks("1.1.0", true);
    assert!(r.running && r.removed_from_library.is_empty(), "{r:?}");
    assert_eq!(r.not_removed.len(), 1);
    assert_eq!(r.not_removed[0].entry.version, "1.0.0");
    assert!(r.notices.iter().any(|n| n.contains("Big Stacks 1.0.0 stays in your Library for now: the game is running")), "{:?}", r.notices);
    assert_eq!(w.in_profile(&w.pid()), ["1.1.0"]);
    assert_eq!(w.versions(), [v("1.1.0", false), v("1.0.0", false)]);
}


#[test]
fn unreadable_reference_sources_hold_automatic_removal() {
    for rel in ["profiles/broken/meta.json", "profiles/broken/pack/undo/meta.json", "profiles/broken/pack/undo.new/meta.json",
                "snapshots/before-beta/profiles/broken/meta.json", "installs/broken.json", "installs/broken.active.json",
                "installs/broken.unknown.json", "installs/.launch.json", "installs/..launch.json",
                "installs/broken.bar.launch.json", "installs/..notices-seen.json",
                "servers/broken.json", "library/kiln-kept.json"] {
        let w = world(&format!("bad-{}", rel.replace('/', "-")), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        put(&w.dirs.root, rel, b"not json");
        let r = w.drop_stacks("1.1.0", false);
        assert!(r.removed_from_library.is_empty(), "{rel}: {r:?}");
        assert_eq!(w.entry("1.0.0").version, "1.0.0", "{rel}");
        assert!(!r.not_removed.is_empty() && !r.notices.is_empty(), "{rel}: {r:?}");
    }
}

fn write_realistic_install_sidecars(dirs: &DataDirs, game_id: &str, profile_id: &str, include_swap_journal: bool) {
    put(&dirs.root, &format!("installs/{game_id}.launch.json"), serde_json::to_string_pretty(&serde_json::json!({
        "fingerprint": "kms1:0000000000000000000000000000000000000000000000000000000000000000",
        "mode": "profile",
        "profileId": profile_id,
        "launched": "2026-12-09T17:00:00Z"
    })).unwrap().as_bytes());
    put(&dirs.root, &format!("installs/{game_id}.notices-seen.json"), serde_json::to_string_pretty(&serde_json::json!({
        "format": 1,
        "seen": ["aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"]
    })).unwrap().as_bytes());
    put(&dirs.root, &format!("installs/{game_id}.notices-seen.lock"), b"");
    put(&dirs.root, &format!("installs/{game_id}.saves-owner.json"), serde_json::to_string_pretty(&serde_json::json!({
        "format": 1,
        "gameId": game_id,
        "active": { "kind": "shared" },
        "updated": "2026-12-09T17:00:00Z"
    })).unwrap().as_bytes());
    if include_swap_journal {
        put(&dirs.root, &format!("installs/{game_id}.saves-swap.journal.json"), serde_json::to_string_pretty(&serde_json::json!({
            "format": 1,
            "gameId": game_id,
            "from": { "kind": "shared" },
            "to": { "kind": "profile", "profileId": profile_id },
            "fromStashDir": "/tmp/stash-from",
            "toStashDir": "/tmp/stash-to",
            "backupId": "20261209T170000Z",
            "phase": "swapping",
            "started": "2026-12-09T17:00:00Z"
        })).unwrap().as_bytes());
    }
    put(&dirs.root, &format!("installs/{game_id}.sfi.json"), serde_json::to_string_pretty(&serde_json::json!({
        "format": 1,
        "active": {
            "profileId": profile_id,
            "generation": 1,
            "outcome": "written"
        }
    })).unwrap().as_bytes());
}

#[test]
fn install_sidecars_do_not_block_remove_replaced_versions_or_cleanup() {
    let w = world("sidecars-replaced", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let pid = w.pid();
    // Write non-journal sidecars for the active game (so quick::add doesn't invoke save swap recovery against a fake
    // stash path), plus all 5 sidecars including *.saves-swap.journal.json for another install in installs/.
    write_realistic_install_sidecars(&w.dirs, &w.g.id, &pid, false);
    write_realistic_install_sidecars(&w.dirs, "other-game", &pid, true);
    // Case-insensitive sidecar suffix match (e.g. mixed-case Windows names) and notices '.'/'_' game ids also pass.
    put(&w.dirs.root, "installs/case-game.LAUNCH.JSON", br#"{"fingerprint":"kms1:0","mode":"vanilla","launched":"2026-12-09T17:00:00Z"}"#);
    put(&w.dirs.root, "installs/foo.bar.notices-seen.json", b"{broken");
    put(&w.dirs.root, "installs/foo_bar.notices-seen.json", b"{broken");
    // servers/rented subdir and non-JSON files in servers/ do not block removal.
    put(&w.dirs.root, "servers/rented/r1/connection.json", b"{broken");
    put(&w.dirs.root, "servers/readme.txt", b"ignored");

    let r = w.drop_stacks("1.1.0", false);
    assert_eq!(r.removed_from_library.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"], "{r:?}");
    assert!(r.not_removed.is_empty() && r.notices.is_empty(), "{r:?}");
    assert_eq!(w.versions(), [v("1.1.0", false)]);

    // Library Clean up (unused + remove_many_with) also succeeds with all 5 sidecars present on the game install itself.
    let w2 = world("sidecars-cleanup", r#"{ "removeReplacedVersions": false, "keepVersions": 0 }"#);
    w2.drop_stacks("1.0.0", false);
    w2.drop_stacks("1.1.0", false);
    write_realistic_install_sidecars(&w2.dirs, &w2.g.id, &w2.pid(), true);
    let unused = library::unused(&w2.dirs).unwrap();
    assert_eq!(unused, [w2.entry("1.0.0")]);
    let cleanup = library::remove_many_with(&w2.dirs, &unused, false, &mut |_, _| Ok(None)).unwrap();
    assert_eq!(cleanup.removed, unused);
    assert!(cleanup.failed.is_empty(), "{cleanup:?}");
    assert_eq!(w2.versions(), [v("1.1.0", false)]);
}

#[test]
fn malformed_install_sidecars_still_do_not_block_replaced_removal() {
    for suffix in ["launch.json", "notices-seen.json", "saves-owner.json", "saves-swap.journal.json", "sfi.json"] {
        let w = world(&format!("sidecar-bad-{suffix}"), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        // quick::add reads w.g.id's save-owner/swap-journal during profile activation before remove_unused_of runs;
        // use another install id for those two so Unused::checked exercises them in installs/.
        let id = if matches!(suffix, "saves-owner.json" | "saves-swap.journal.json") {
            "other-game"
        } else {
            w.g.id.as_str()
        };
        put(&w.dirs.root, &format!("installs/{id}.{suffix}"), b"{broken");
        let r = w.drop_stacks("1.1.0", false);
        assert_eq!(r.removed_from_library.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"], "{suffix}: {r:?}");
        assert!(r.not_removed.is_empty() && r.notices.is_empty(), "{suffix}: {r:?}");
    }
}

#[test]
fn corrupted_active_or_install_record_still_refuses_replaced_removal() {
    for target in ["install", "active"] {
        let w = world(&format!("corrupt-{target}"), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        // Corrupt a second install's record/activation so quick::add on w.g does not overwrite it before remove_unused_of runs.
        let rel = if target == "install" {
            "installs/other-game.json"
        } else {
            "installs/other-game.active.json"
        };
        put(&w.dirs.root, rel, b"{\"format\":1,\"broken\":true}");
        let r = w.drop_stacks("1.1.0", false);
        assert!(r.removed_from_library.is_empty(), "{target}: {r:?}");
        assert_eq!(w.entry("1.0.0").version, "1.0.0", "{target}");
        assert_eq!(r.not_removed.len(), 1, "{target}: {r:?}");
        assert!(!r.notices.is_empty(), "{target}: {r:?}");
    }
}

#[cfg(unix)]
#[test]
fn symlinked_install_sidecar_holds_replaced_removal() {
    let w = world("sym-sidecar", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let outside = w.root.join("outside.launch.json");
    std::fs::write(&outside, b"{}").unwrap();
    std::fs::create_dir_all(w.dirs.installs()).unwrap();
    std::os::unix::fs::symlink(&outside, w.dirs.installs().join("other-game.launch.json")).unwrap();
    let r = w.drop_stacks("1.1.0", false);
    assert!(r.removed_from_library.is_empty(), "{r:?}");
    assert_eq!(w.entry("1.0.0").version, "1.0.0");
    assert_eq!(r.not_removed.len(), 1, "{r:?}");
    assert!(!r.notices.is_empty(), "{r:?}");
}

#[test]
fn a_stopped_server_profile_not_in_installs_still_pins_the_old_version() {
    for name in ["local.json", "local.JSON"] {
        let w = world(&format!("server-profile-{name}"), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        let server = w.root.join("server");
        put(&server, "kiln/profile.json", &std::fs::read(w.g.path.join("kiln/profile.json")).unwrap());
        put(&w.dirs.root, &format!("servers/{name}"), serde_json::to_string(&serde_json::json!({"dir": server})).unwrap().as_bytes());
        let r = w.drop_stacks("1.1.0", false);
        assert!(r.removed_from_library.is_empty(), "{name}: {r:?}");
        assert_eq!(w.entry("1.0.0").version, "1.0.0", "{name}");
    }
}

#[test]
fn unreadable_other_game_profile_holds_removal() {
    let w = world("bad-game-profile", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let other = GameInstall { id: "other".into(), path: w.root.join("other-game"), ..w.g.clone() };
    put(&other.path, "kiln/profile.json", b"not json");
    kiln_manage::game::write_record(&w.dirs, &other, None).unwrap();
    let r = w.drop_stacks("1.1.0", false);
    assert!(r.removed_from_library.is_empty(), "{r:?}");
    assert_eq!(w.entry("1.0.0").version, "1.0.0");
    assert!(!r.notices.is_empty());
}

#[test]
fn a_stale_save_cannot_reintroduce_an_automatically_removed_version() {
    let w = world("stale-save", r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
    w.drop_stacks("1.0.0", false);
    let old = profile::get(&w.dirs, &w.pid()).unwrap().mods;
    let mut stale = profile::create(&w.dirs, "Other profile", None).unwrap();
    stale.mods = old;
    assert_eq!(w.drop_stacks("1.1.0", false).removed_from_library.len(), 1);
    let error = profile::save(&w.dirs, &stale).expect_err("a delayed UI save must not resurrect a deleted reference");
    assert_eq!(error.code, kiln_manage::ErrorCode::Conflict);
    assert!(profile::get(&w.dirs, &stale.id).unwrap().mods.kiln.is_empty());
}

#[test]
fn cleanup_extraction_matches_the_pre_lane_algorithm_on_fixtures() {
    // 780a6262 library::unused: list, exclude kept versions, then Usage::users (public library::users).
    fn compare(dirs: &DataDirs) {
        let mut before = Vec::new();
        for e in library::list(dirs, None).unwrap() {
            for v in e.versions.into_iter().filter(|v| v.kept.is_none()) {
                let r = LibraryRef { kind: e.kind, id: e.id.clone(), version: v.version, hash: v.hash };
                if library::users(dirs, &r).is_empty() { before.push(r); }
            }
        }
        assert_eq!(library::unused(dirs).unwrap(), before);
    }
    let w = world("cleanup-equivalence", r#"{ "keepVersions": 1 }"#);
    compare(&w.dirs);
    for version in ["1.0.0", "1.1.0", "1.2.0", "1.3.0"] {
        w.drop_stacks(version, false);
        compare(&w.dirs);
    }
    let mut pin = profile::get(&w.dirs, &w.pid()).unwrap();
    let old = w.entry("1.0.0");
    pin.mods.kiln = vec![ProfileMod { id: old.id, version: old.version, hash: old.hash, enabled: false }];
    for rel in ["profiles/pin/meta.json", "profiles/pin/pack/undo/meta.json", "snapshots/before-beta/profiles/pin/meta.json"] {
        put(&w.dirs.root, rel, &serde_json::to_vec(&pin).unwrap());
        compare(&w.dirs);
    }
    let mut file = profile::read_game_profile(&w.g.path).unwrap().unwrap();
    let old = w.entry("1.1.0");
    file.mods.kiln[0].version = Some(old.version);
    file.mods.kiln[0].hash = Some(old.hash);
    let other = GameInstall { id: "other".into(), path: w.root.join("other-game"), ..w.g.clone() };
    put(&other.path, "kiln/profile.json", &serde_json::to_vec(&file).unwrap());
    kiln_manage::game::write_record(&w.dirs, &other, None).unwrap();
    compare(&w.dirs);
    // Live play-once files pin; expired ones do not, exactly as before the extraction.
    std::fs::remove_file(other.path.join("kiln/profile.json")).unwrap();
    put(&other.path, "kiln/profile.once.json", &serde_json::to_vec(&file).unwrap());
    kiln_manage::playonce::write(&other.path, &kiln_manage::playonce::PlayOnce {
        mode: kiln_manage::playonce::PlayOnceMode::Profile, created: kiln_manage::util::now_unix(), nonce: "fixture".into(), profile: None,
    }).unwrap();
    compare(&w.dirs);
    std::fs::remove_file(other.path.join("kiln/play-once.ini")).unwrap();
    compare(&w.dirs);
}

#[test]
fn saved_profiles_and_other_install_files_pin_replaced_versions() {
    for source in ["undo", "staged", "beta", "game", "once"] {
        let w = world(&format!("pin-{source}"), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        let p = profile::get(&w.dirs, &w.pid()).unwrap();
        match source {
            "undo" => put(&w.dirs.root, &format!("profiles/{}/pack/undo/meta.json", p.id), &serde_json::to_vec(&p).unwrap()),
            "staged" => put(&w.dirs.root, &format!("profiles/{}/pack/undo.new/meta.json", p.id), &serde_json::to_vec(&p).unwrap()),
            "beta" => put(&w.dirs.root, "snapshots/before-beta/profiles/saved/meta.json", &serde_json::to_vec(&p).unwrap()),
            _ => {
                let other = GameInstall { id: "other".into(), path: w.root.join("other-game"), ..w.g.clone() };
                let rel = if source == "once" { "kiln/profile.once.json" } else { "kiln/profile.json" };
                put(&other.path, rel, &std::fs::read(w.g.path.join("kiln/profile.json")).unwrap());
                if source == "once" {
                    kiln_manage::playonce::write(&other.path, &kiln_manage::playonce::PlayOnce {
                        mode: kiln_manage::playonce::PlayOnceMode::Profile, created: kiln_manage::util::now_unix(), nonce: "fixture".into(), profile: None,
                    }).unwrap();
                }
                kiln_manage::game::write_record(&w.dirs, &other, None).unwrap();
            }
        }
        assert!(w.drop_stacks("1.1.0", false).removed_from_library.is_empty(), "{source}");
        assert_eq!(w.entry("1.0.0").version, "1.0.0");
    }
}

#[test]
fn unhashed_and_modified_library_files_are_not_automatically_deleted() {
    for file in ["personal-settings.json", ".personal-settings.json", "state/.personal-settings.json"] {
        let w = world(&format!("modified-{}", file.replace('/', "-")), r#"{ "removeReplacedVersions": true, "keepVersions": 0 }"#);
        w.drop_stacks("1.0.0", false);
        let folder = library::path_of(&w.dirs, &w.entry("1.0.0")).unwrap();
        put(&folder, file, br#"{"player":true}"#);
        let r = w.drop_stacks("1.1.0", false);
        assert!(r.removed_from_library.is_empty(), "{file}: {r:?}");
        assert!(folder.join(file).is_file());
        assert!(!r.notices.is_empty());
    }
}


#[test]
fn a_pushed_past_copy_another_profile_references_stays() {
    let w = world("sweep-other-profile", r#"{ "removeReplacedVersions": true, "keepVersions": 1 }"#);
    w.drop_stacks("1.0.0", false);
    w.drop_stacks("1.1.0", false);
    let mut other = profile::create(&w.dirs, "Keep the old version", None).unwrap();
    let old = w.entry("1.0.0");
    other.mods.kiln.push(ProfileMod { id: old.id, version: old.version, hash: old.hash, enabled: false });
    let other = profile::save(&w.dirs, &other).unwrap();
    let r = w.drop_stacks("1.2.0", false);
    assert!(r.removed_from_library.is_empty() && r.not_removed.is_empty(), "{r:?}");
    assert_eq!(w.versions(), [v("1.2.0", false), v("1.0.0", false), v("1.1.0", true)]);
    assert_eq!(w.in_profile(&other.id), ["1.0.0"]);
}

#[test]
fn with_the_toggle_off_pushed_past_copies_are_not_removed() {
    let w = world("sweep-off", r#"{ "removeReplacedVersions": false, "keepVersions": 1 }"#);
    for version in ["1.0.0", "1.1.0", "1.2.0"] {
        let r = w.drop_stacks(version, false);
        assert!(r.removed_from_library.is_empty() && r.not_removed.is_empty(), "{r:?}");
    }
    assert_eq!(w.versions(), [v("1.2.0", false), v("1.0.0", false), v("1.1.0", true)]);
}

#[test]
fn pushed_past_copies_use_the_same_safety_guards() {
    for guard in ["edited", "hidden", "unreadable", "running"] {
        let w = world(&format!("sweep-{guard}"), r#"{ "removeReplacedVersions": true, "keepVersions": 1 }"#);
        w.drop_stacks("1.0.0", false);
        w.drop_stacks("1.1.0", false);
        let folder = library::path_of(&w.dirs, &w.entry("1.0.0")).unwrap();
        match guard {
            "edited" => put(&folder, "personal.json", b"player data"),
            "hidden" => put(&folder, ".personal.json", b"player data"),
            "unreadable" => put(&w.dirs.root, "profiles/broken/meta.json", b"not json"),
            _ => {},
        }
        let r = w.drop_stacks("1.2.0", guard == "running");
        assert!(r.removed_from_library.is_empty(), "{guard}: {r:?}");
        assert!(r.not_removed.iter().any(|m| m.entry.version == "1.0.0"), "{guard}: {r:?}");
        assert!(!r.notices.is_empty(), "{guard}");
        assert_eq!(w.entry("1.0.0").version, "1.0.0");
        assert!(kept::is_kept(&w.dirs, &w.entry("1.1.0")));
    }
}


#[test]
fn undo_after_sweeping_an_expired_copy_restores_the_still_kept_version() {
    let w = world("sweep-undo", r#"{ "removeReplacedVersions": true, "keepVersions": 1 }"#);
    w.drop_stacks("1.0.0", false);
    w.drop_stacks("1.1.0", false);
    let r = w.drop_stacks("1.2.0", false);
    assert_eq!(r.removed_from_library.iter().map(|m| m.version.as_str()).collect::<Vec<_>>(), ["1.0.0"]);
    let p = quick::revert(&w.dirs, r.profile_id.as_deref().unwrap(), &r.changes).unwrap();
    assert_eq!(p.mods.kiln[0].version, "1.1.0");
    assert_eq!(w.versions(), [v("1.1.0", false), v("1.2.0", true)]);
}
