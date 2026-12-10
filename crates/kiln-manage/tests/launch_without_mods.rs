//! (0.2.0-dev.32.8, idle-dataloss) A world loaded while Kiln's mods are off loses its Kiln content for good: the game has
//! no template for a Kiln block or item, drops it at the load and saves ~30 s later. So every launcher start where
//! Kiln's mods are or may be off backs the saves up first, whatever the last start was (the mod-set rule alone missed a
//! second Vanilla start after a Steam Play start with mods), and every backup carries Kiln's own world records, so a
//! restore brings a world's Kiln content back with it.

use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::launch::{self, LaunchMode, LaunchRequest};
use kiln_manage::paths::DataDirs;
use kiln_manage::saves::{self, SaveDir, WithoutMods};
use std::path::{Path, PathBuf};

const WORLD: &str = "6f1d3a52-8c1e-4f7a-9b23-0d4c5e6f7a81";

fn put(p: &Path, bytes: &[u8]) {
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, bytes).unwrap();
}

struct Fx {
    root: PathBuf,
    game: PathBuf,
    saves: Vec<SaveDir>,
    dirs: DataDirs,
    inst: GameInstall,
}

impl Drop for Fx {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.root);
    }
}

fn fixture(name: &str) -> Fx {
    let root = std::env::temp_dir().join(format!("km-nomods-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    let game = root.join("game");
    put(&game.join("enshrouded.exe"), b"MZ this game build");
    put(&game.join("kiln/mods/ledger/kiln.mod.json"), br#"{"id":"ledger","version":"1.0.0","apiVersion":"0.2","entryAssembly":"L.dll"}"#);
    let remote = root.join("remote");
    put(&remote.join("3ad85aea"), b"world with a ledger and relays");
    let saves = vec![SaveDir { label: "steam-1".into(), path: remote, steam_id: Some("1".into()), recursive: false }];
    let inst = GameInstall {
        id: "g-nomods".into(), kind: GameKind::Client, path: game.clone(), exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: None, build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Copy, source: "manual".into(),
    };
    Fx { dirs: DataDirs::at(root.join("data")), root, game, saves, inst }
}

/// Kiln's records of one world, as the services write them (docs/kiln/services/saves.md "Storage", worldtables.md,
/// build.md, terrain.md).
fn kiln_world_records(game: &Path) -> Vec<(String, &'static [u8])> {
    let d = |rel: String| format!("kiln/data/{rel}");
    vec![
        (d(format!("worlds/{WORLD}/manifests/0000003010-1793770110.json")), b"{\"bundles\":[\"9f3c\"]}" as &[u8]),
        (d(format!("worlds/{WORLD}/blobs/9f/9f3c.json")), b"{\"ledger\":{\"relays\":3}}"),
        (d(format!("worldtables/worlds/{WORLD}.json")), b"{\"materials\":[]}"),
        (d(format!("kiln.build/regions/{WORLD}.json")), b"{\"chunks\":[]}"),
        (d(format!("kiln.terrain/{WORLD}/terrain-mod.json")), b"{\"witness\":1}"),
        (d("characters/76561190000000001-0.json".into()), b"{\"carried\":{}}"),
    ]
    .into_iter()
    .inspect(|(rel, bytes)| put(&game.join(rel), bytes))
    .collect()
}

fn req(mode: LaunchMode) -> LaunchRequest {
    LaunchRequest { mode, profile_id: None, skip_backup: false, unverified_build: None }
}

fn play(fx: &Fx, r: &LaunchRequest) -> launch::LaunchResult {
    launch::play_with(&fx.dirs, &fx.inst, r, Some(&fx.saves), &|_| Ok(())).unwrap()
}

#[test]
fn every_start_without_mods_backs_up_the_saves_and_kiln_world_records() {
    let fx = fixture("modes");
    let records = kiln_world_records(&fx.game);
    // the modded session: its first start backs up as before (no earlier fingerprint), a second one does not
    let first = play(&fx, &req(LaunchMode::Profile));
    assert_eq!(first.backup.as_ref().map(|b| b.without_mods), Some(None), "{first:?}");
    assert!(play(&fx, &req(LaunchMode::Profile)).backup.is_none(), "the same mods again: no backup");
    // Vanilla, Vanilla again (a Steam Play start with mods may have been between them), without mods twice: each
    // one backs up first and says why
    for (mode, why) in [(LaunchMode::Vanilla, WithoutMods::Vanilla), (LaunchMode::Vanilla, WithoutMods::Vanilla),
                        (LaunchMode::NoMods, WithoutMods::NoMods), (LaunchMode::NoMods, WithoutMods::NoMods)] {
        let r = play(&fx, &req(mode));
        let b = r.backup.unwrap_or_else(|| panic!("{mode:?}: no backup before a start without mods"));
        assert_eq!((b.reason, b.without_mods), (saves::BackupReason::Launch, Some(why)), "{mode:?}");
        assert_eq!(b.files as usize, 1 + records.len(), "{mode:?}: the world file and Kiln's records of it");
        assert_eq!(launch::without_mods(&fx.inst, &req(mode)), Some(why));
    }
    // back with mods: the mod set changed, a plain launch backup; a start that asks for none still gets none
    let back = play(&fx, &req(LaunchMode::Profile)).backup.expect("the mod set changed");
    assert_eq!(back.without_mods, None);
    assert_eq!(launch::without_mods(&fx.inst, &req(LaunchMode::Profile)), None, "no build records: nothing says Kiln idles");
    assert!(play(&fx, &LaunchRequest { skip_backup: true, ..req(LaunchMode::Vanilla) }).backup.is_none(), "skipBackup is still the caller's");

    // the newest backup without mods holds Kiln's records beside the save, and a restore puts all of it back
    let all = saves::backups(&fx.dirs, &fx.inst).unwrap();
    let nomods = all.iter().find(|b| b.without_mods == Some(WithoutMods::NoMods)).unwrap();
    let folder = fx.dirs.backups().join("saves").join(&fx.inst.id).join(&nomods.id);
    for rel in [format!("kiln-worlds/{WORLD}/manifests/0000003010-1793770110.json"), format!("kiln-worlds/{WORLD}/blobs/9f/9f3c.json"),
                format!("kiln-worldtables/{WORLD}.json"), format!("kiln-build-regions/{WORLD}.json"),
                format!("kiln-terrain/{WORLD}/terrain-mod.json"), "kiln-characters/76561190000000001-0.json".into()] {
        assert!(folder.join(&rel).is_file(), "{rel} is not in the backup");
    }
    let manifest: serde_json::Value = serde_json::from_slice(&std::fs::read(folder.join("backup.json")).unwrap()).unwrap();
    assert_eq!(manifest["withoutMods"], "no-mods", "camelCase on disk and on the wire");
    // the damage: the save written without the Kiln blocks, Kiln.Saves' older generation pruned meanwhile
    put(&fx.saves[0].path.join("3ad85aea"), b"world without the ledger");
    std::fs::remove_dir_all(fx.game.join("kiln/data/worlds")).unwrap();
    std::fs::remove_dir_all(fx.game.join("kiln/data/kiln.terrain")).unwrap();
    std::fs::write(fx.game.join(format!("kiln/data/worldtables/worlds/{WORLD}.json")), b"{}").unwrap();
    // (saves::restore is restore_to with saves::backup_dirs: the install's save folders and these records; the fixture's
    // save folder stands in for Steam's here)
    let dirs = saves::with_kiln_world_dirs(&fx.inst, &fx.saves);
    assert!(!dirs.iter().any(|d| d.label == "kiln-worlds"), "gone: restored through the path the backup recorded");
    saves::restore_to(&fx.dirs, &fx.inst, &dirs, &nomods.id).unwrap_or_else(|e| panic!("{e}"));
    assert_eq!(std::fs::read(fx.saves[0].path.join("3ad85aea")).unwrap(), b"world with a ledger and relays".to_vec());
    for (rel, bytes) in &records {
        assert_eq!(std::fs::read(fx.game.join(rel)).unwrap(), bytes.to_vec(), "{rel} restored byte for byte");
    }
    // a backup of the state before the restore was made (reason restore), with Kiln's records too
    let before = saves::backups(&fx.dirs, &fx.inst).unwrap().into_iter().find(|b| b.reason == saves::BackupReason::Restore).unwrap();
    assert!(before.files >= 3, "{before:?}");
}

#[test]
fn kiln_world_records_are_backed_up_but_are_no_save_slots() {
    let fx = fixture("dirs");
    kiln_world_records(&fx.game);
    let labels: Vec<String> = saves::kiln_world_dirs(&fx.inst).into_iter().map(|d| d.label).collect();
    assert_eq!(labels, ["kiln-worlds", "kiln-worldtables", "kiln-build-regions", "kiln-terrain"]);
    // (on Windows the user's own Saved Games folder may add "local": only Kiln's folders are compared)
    let backup: Vec<String> = saves::backup_dirs_in(&fx.inst, &[]).into_iter().map(|d| d.label).filter(|l| l.starts_with("kiln-")).collect();
    assert_eq!(backup, ["kiln-characters", "kiln-worlds", "kiln-worldtables", "kiln-build-regions", "kiln-terrain"]);
    let with: Vec<String> = saves::with_kiln_world_dirs(&fx.inst, &fx.saves).into_iter().map(|d| d.label).collect();
    assert_eq!(with, ["steam-1", "kiln-characters", "kiln-worlds", "kiln-worldtables", "kiln-build-regions", "kiln-terrain"], "added once each");
    let twice: Vec<String> = saves::with_kiln_world_dirs(&fx.inst, &saves::with_kiln_world_dirs(&fx.inst, &fx.saves)).into_iter().map(|d| d.label).collect();
    assert_eq!(twice, with);
    // the Saves page lists save files, never Kiln's manifests and blobs
    let slots = saves::list_in(&saves::save_dirs_in(&fx.inst, &[])).unwrap();
    assert!(slots.iter().all(|s| !s.path.contains("kiln.terrain") && !s.path.contains("manifests")), "{slots:#?}");
    // a folder that is not there is left out; a server keeps none of these here
    std::fs::remove_dir_all(fx.game.join("kiln/data/kiln.build")).unwrap();
    assert!(!saves::kiln_world_dirs(&fx.inst).iter().any(|d| d.label == "kiln-build-regions"));
    let mut server = fx.inst.clone();
    server.kind = GameKind::Server;
    assert!(saves::kiln_world_dirs(&server).is_empty());
}

#[test]
fn an_unverified_build_backs_up_before_every_start_kiln_may_run_without_mods() {
    let fx = fixture("unverified");
    let (sha, _) = kiln_manage::hash::sha256_file(&fx.game.join("enshrouded.exe")).unwrap();
    // Kiln is in the game with its build records, none for this exe
    put(&fx.game.join("kiln/sigdb/builds/client/0000000000000000000000000000000000000000000000000000000000000000.json"), b"{}");
    play(&fx, &req(LaunchMode::Profile)); // the first start (no earlier fingerprint)

    // client policy verified-only: Kiln stays idle on this build, every start with mods is one without
    put(&fx.game.join("kiln/kiln.json"), br#"{ "policy": "ask", "client": { "policy": "verified-only" } }"#);
    for _ in 0..2 {
        let b = play(&fx, &req(LaunchMode::Profile)).backup.expect("verified-only on an unverified build: Kiln stays idle");
        assert_eq!(b.without_mods, Some(WithoutMods::Unverified));
    }
    let once = LaunchRequest { profile_id: Some("p".into()), ..req(LaunchMode::Once) };
    assert_eq!(launch::without_mods(&fx.inst, &once), Some(WithoutMods::Unverified), "a single start with another profile too");

    // policy ask: without the launcher's Continue the game asks, and its No starts it without mods
    put(&fx.game.join("kiln/kiln.json"), br#"{ "policy": "ask" }"#);
    let b = play(&fx, &req(LaunchMode::Profile)).backup.expect("the game will ask");
    assert_eq!(b.without_mods, Some(WithoutMods::Ask));
    // the player's Continue for this exe: mods load, the mod set is the same, no backup
    let yes = LaunchRequest { unverified_build: Some(sha.to_ascii_uppercase()), ..req(LaunchMode::Profile) };
    assert_eq!(launch::without_mods(&fx.inst, &yes), None);
    assert!(play(&fx, &yes).backup.is_none());
    // a Continue for another exe answers nothing for this one
    let other = LaunchRequest { unverified_build: Some("ab".repeat(32)), ..req(LaunchMode::Profile) };
    assert_eq!(launch::without_mods(&fx.inst, &other), Some(WithoutMods::Ask));

    // policy any: mods load
    put(&fx.game.join("kiln/kiln.json"), br#"{ "policy": "any" }"#);
    assert_eq!(launch::without_mods(&fx.inst, &req(LaunchMode::Profile)), None);
    assert!(play(&fx, &req(LaunchMode::Profile)).backup.is_none());

    // a verified build: mods load whatever the policy says
    put(&fx.game.join("kiln/kiln.json"), br#"{ "client": { "policy": "verified-only" } }"#);
    put(&fx.game.join(format!("kiln/sigdb/builds/client/{sha}.json")),
        serde_json::json!({ "sha256": sha, "side": "client", "verified": true }).to_string().as_bytes());
    assert_eq!(launch::without_mods(&fx.inst, &req(LaunchMode::Profile)), None);
    assert!(play(&fx, &req(LaunchMode::Profile)).backup.is_none());
    // Vanilla and without mods stay starts without mods on a verified build too
    assert_eq!(launch::without_mods(&fx.inst, &req(LaunchMode::Vanilla)), Some(WithoutMods::Vanilla));
    assert_eq!(launch::without_mods(&fx.inst, &req(LaunchMode::NoMods)), Some(WithoutMods::NoMods));
}

#[test]
fn older_backup_leaves_current_kiln_world_records_alone() {
    let fx = fixture("old-restore");
    let old = saves::backup_from(&fx.dirs, &fx.inst, &fx.saves, saves::BackupReason::Manual, None, None).unwrap();
    let records = kiln_world_records(&fx.game);
    put(&fx.saves[0].path.join("3ad85aea"), b"new world");
    saves::restore_to(&fx.dirs, &fx.inst, &saves::with_kiln_world_dirs(&fx.inst, &fx.saves), &old.id).unwrap();
    for (rel, bytes) in records { assert_eq!(std::fs::read(fx.game.join(rel)).unwrap(), bytes); }
}

fn backup_folder(fx: &Fx, id: &str) -> PathBuf {
    fx.dirs.backups().join("saves").join(&fx.inst.id).join(id)
}

#[test]
fn failed_multi_file_restore_leaves_every_original_in_place() {
    let fx = fixture("rollback");
    put(&fx.saves[0].path.join("z-last"), b"old second file");
    let old = saves::backup_from(&fx.dirs, &fx.inst, &fx.saves, saves::BackupReason::Manual, None, None).unwrap();
    put(&fx.saves[0].path.join("3ad85aea"), b"current first file");
    // A later target cannot be replaced by a file. The first target must not stay restored on failure.
    std::fs::remove_file(fx.saves[0].path.join("z-last")).unwrap();
    put(&fx.saves[0].path.join("z-last/keep"), b"current directory");
    assert!(saves::restore_to(&fx.dirs, &fx.inst, &fx.saves, &old.id).is_err());
    assert_eq!(std::fs::read(fx.saves[0].path.join("3ad85aea")).unwrap(), b"current first file");
    assert_eq!(std::fs::read(fx.saves[0].path.join("z-last/keep")).unwrap(), b"current directory");
    assert!(saves::backups(&fx.dirs, &fx.inst).unwrap().iter().any(|b| b.reason == saves::BackupReason::Restore));
}

#[test]
fn missing_folder_never_authorizes_a_manifest_source_outside_the_game() {
    let fx = fixture("source-escape");
    kiln_world_records(&fx.game);
    let old = play(&fx, &req(LaunchMode::Vanilla)).backup.unwrap();
    let manifest = backup_folder(&fx, &old.id).join("backup.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&manifest).unwrap()).unwrap();
    let outside = fx.root.join("unrelated-file");
    put(&outside, b"unrelated bytes");
    for entry in m["entries"].as_array_mut().unwrap().iter_mut().filter(|e| e["dir"] == "kiln-worlds") {
        entry["dir"] = "unknown-folder".into();
        entry["source"] = outside.to_str().unwrap().into();
    }
    std::fs::rename(backup_folder(&fx, &old.id).join("kiln-worlds"), backup_folder(&fx, &old.id).join("unknown-folder")).unwrap();
    std::fs::write(manifest, serde_json::to_vec(&m).unwrap()).unwrap();
    let result = saves::restore_to(&fx.dirs, &fx.inst, &fx.saves, &old.id);
    assert_eq!(std::fs::read(outside).unwrap(), b"unrelated bytes", "manifest source escaped the allowed folders");
    assert!(result.is_err(), "unknown folders must be refused");
}

#[cfg(unix)]
#[test]
fn restore_rejects_a_kiln_directory_linked_outside_the_game() {
    let fx = fixture("symlink-escape");
    kiln_world_records(&fx.game);
    let old = play(&fx, &req(LaunchMode::Vanilla)).backup.unwrap();
    let world_dir = fx.game.join("kiln/data/worldtables/worlds");
    std::fs::remove_dir_all(&world_dir).unwrap();
    let outside = fx.root.join("outside");
    put(&outside.join(format!("{WORLD}.json")), b"unrelated bytes");
    std::os::unix::fs::symlink(&outside, &world_dir).unwrap();
    assert!(saves::restore_to(&fx.dirs, &fx.inst, &saves::with_kiln_world_dirs(&fx.inst, &fx.saves), &old.id).is_err());
    assert_eq!(std::fs::read(outside.join(format!("{WORLD}.json"))).unwrap(), b"unrelated bytes");
}

#[cfg(unix)]
#[test]
fn backup_rejects_a_kiln_directory_linked_outside_the_game() {
    let fx = fixture("backup-symlink-escape");
    let outside = fx.root.join("outside");
    put(&outside.join("private.json"), b"unrelated bytes");
    let world_dir = fx.game.join("kiln/data/worlds");
    std::fs::create_dir_all(world_dir.parent().unwrap()).unwrap();
    std::os::unix::fs::symlink(&outside, &world_dir).unwrap();
    let opened = std::cell::Cell::new(false);
    let result = launch::play_with(&fx.dirs, &fx.inst, &req(LaunchMode::Vanilla), Some(&fx.saves), &|_| { opened.set(true); Ok(()) });
    assert!(result.is_err(), "backup followed a Kiln folder out of the game");
    assert!(!opened.get());
}

#[test]
fn repeated_modless_starts_keep_the_original_recovery_backup() {
    let fx = fixture("prune-recovery");
    let original = play(&fx, &req(LaunchMode::Vanilla)).backup.unwrap();
    put(&fx.saves[0].path.join("3ad85aea"), b"world already saved without mods");
    for _ in 0..saves::KEEP + 2 { play(&fx, &req(LaunchMode::Vanilla)); }
    let all = saves::backups(&fx.dirs, &fx.inst).unwrap();
    assert!(all.iter().any(|b| b.id == original.id), "pruning deleted the only pre-damage backup");
    assert_eq!(all.len(), saves::KEEP, "the pinned backup counts toward the automatic limit");
    // Explicit deletion is still the player's choice; pruning then pins the oldest remaining recovery copy.
    saves::delete(&fx.dirs, &fx.inst, &original.id).unwrap();
    assert!(!saves::backups(&fx.dirs, &fx.inst).unwrap().iter().any(|b| b.id == original.id));
}

#[test]
fn failed_backup_refuses_start_and_skip_backup_still_wins() {
    let fx = fixture("backup-failure");
    play(&fx, &req(LaunchMode::Profile));
    let root = fx.dirs.backups();
    std::fs::remove_dir_all(&root).unwrap();
    put(&root, b"not a directory");
    // A normal unchanged modded start needs no backup and is not blocked by the unavailable backup folder.
    assert!(play(&fx, &req(LaunchMode::Profile)).backup.is_none());
    let opened = std::cell::Cell::new(false);
    let result = launch::play_with(&fx.dirs, &fx.inst, &req(LaunchMode::Vanilla), Some(&fx.saves), &|_| { opened.set(true); Ok(()) });
    assert!(result.unwrap_err().message.contains("save backup before the launch failed"));
    assert!(!opened.get(), "a failed backup must not start the game");
    assert!(kiln_manage::playonce::pending(&fx.game).unwrap().is_none());
    assert!(!fx.game.join("kiln/unverified-start.json").exists());
    assert!(play(&fx, &LaunchRequest { skip_backup: true, ..req(LaunchMode::Vanilla) }).backup.is_none());
}

/// An older backup.json (no withoutMods) still reads; a backup without the field writes none.
#[test]
fn backup_json_without_the_field_reads_as_before() {
    let old: saves::SaveBackup = serde_json::from_str(
        r#"{"id":"20261201T120000Z","created":"2026-12-01T12:00:00Z","reason":"launch","profileId":null,"fingerprint":null,"note":null,"files":1,"bytes":3}"#,
    ).unwrap();
    assert_eq!(old.without_mods, None);
    assert!(serde_json::to_value(&old).unwrap().get("withoutMods").is_none());
    for (w, text) in [(WithoutMods::Vanilla, "vanilla"), (WithoutMods::NoMods, "no-mods"), (WithoutMods::Unverified, "unverified"), (WithoutMods::Ask, "ask")] {
        assert_eq!(serde_json::to_value(w).unwrap(), text);
    }
}

/// (0.2.0-dev.32.36) A launch backup's `fingerprint` names the Kiln mod set its start loads (kms1), never the files it
/// holds. A start that loads no Kiln mod recorded the empty set's kms1 (`kms1:e3b0c442...`, sha256 of nothing), which
/// read as a fingerprint of no files: it now records none, and such a record an earlier launcher wrote reads as none.
/// Neither changes the backup's files, their sha256 or the restore.
#[test]
fn a_start_without_mods_records_no_mod_set_fingerprint() {
    let fx = fixture("fingerprint");
    let empty = kiln_manage::hash::fingerprint([]);
    let with = play(&fx, &req(LaunchMode::Profile)).backup.expect("the first start backs up");
    assert!(with.fingerprint.as_deref().is_some_and(|f| f.starts_with("kms1:") && f != empty), "{with:?}");
    for mode in [LaunchMode::Vanilla, LaunchMode::NoMods] {
        let b = play(&fx, &req(mode)).backup.expect("a start without mods backs up");
        assert_eq!(b.fingerprint, None, "{mode:?}: {b:?}");
        assert_eq!(b.files, 1);
    }
    // the next start with mods still sees the mod set change (last-launch.json keeps the empty set) and backs up
    assert!(play(&fx, &req(LaunchMode::Profile)).backup.is_some_and(|b| b.fingerprint == with.fingerprint));
    // a no-mods backup an earlier launcher wrote, with the empty set's kms1: listed with none, restored as before
    let nomods = saves::backups(&fx.dirs, &fx.inst).unwrap().into_iter().find(|b| b.without_mods == Some(WithoutMods::NoMods)).unwrap();
    let json = fx.dirs.backups().join("saves").join(&fx.inst.id).join(&nomods.id).join("backup.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&json).unwrap()).unwrap();
    m["backup"]["fingerprint"] = empty.clone().into();
    std::fs::write(&json, serde_json::to_vec_pretty(&m).unwrap()).unwrap();
    let listed = saves::backups(&fx.dirs, &fx.inst).unwrap();
    let old = listed.iter().find(|b| b.id == nomods.id).unwrap();
    assert_eq!((old.fingerprint.as_deref(), old.without_mods, old.files), (None, Some(WithoutMods::NoMods), 1), "{old:?}");
    assert_eq!(listed.iter().filter(|b| b.fingerprint.as_deref() == Some(empty.as_str())).count(), 0);
    put(&fx.saves[0].path.join("3ad85aea"), b"changed since");
    saves::restore_to(&fx.dirs, &fx.inst, &fx.saves, &nomods.id).unwrap_or_else(|e| panic!("{e}"));
    assert_eq!(std::fs::read(fx.saves[0].path.join("3ad85aea")).unwrap(), b"world with a ledger and relays".to_vec());
    // Ask (the player's Continue in the game may load the mods) keeps the start's mod set
    let mut ask = saves::SaveBackup { without_mods: Some(WithoutMods::Ask), fingerprint: Some(empty.clone()), ..nomods.clone() };
    ask.forget_empty_mod_set();
    assert_eq!(ask.fingerprint.as_deref(), Some(empty.as_str()));
    assert!(WithoutMods::NoMods.loads_no_mods() && WithoutMods::Vanilla.loads_no_mods() && WithoutMods::Unverified.loads_no_mods());
    assert!(!WithoutMods::Ask.loads_no_mods());
}
