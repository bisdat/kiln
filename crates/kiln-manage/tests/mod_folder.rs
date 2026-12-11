//! "Open folder" of a mod in the launcher (0.2.0-dev.32.37, HTR): where a mod is installed in the active game
//! (`mod_folder::folders`). ShroudForge's, SET's and Greeneye's own folders and a Copy-mode copy are named when they are
//! there; a Kiln mod in Z mode (the game loads it from the Library) and a switched-off mod have none; a folder is only a
//! real folder (never a link) below the root Kiln decided on, whatever the mod's id says; the kinds that write files
//! next to enshrouded.exe get "Open game folder".
#![cfg(all(unix, feature = "zip"))]

use kiln_manage::engine_mods;
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::mod_folder;
use kiln_manage::paths::DataDirs;
use kiln_manage::pe::build_test_dll;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-mod-folder-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

/// A game whose prefix has a Z: drive (Z mode: the game loads Kiln and native mods from the Library) or none (Copy mode).
fn game(t: &Path, z: bool) -> GameInstall {
    let game = t.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let pfx = t.join("pfx");
    std::fs::create_dir_all(pfx.join("dosdevices")).unwrap();
    if z {
        std::os::unix::fs::symlink("/", pfx.join("dosdevices/z:")).unwrap();
    }
    GameInstall {
        id: "g-mod-folder".into(), kind: GameKind::Client, path: game, exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: Some(pfx), build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: if z { PathMode::Z } else { PathMode::Copy }, source: "manual".into(),
    }
}

/// One mod each of ShroudForge (Building Tools' kind), SET, Greeneye and Kiln, as their authors ship them.
fn sources(root: &Path) -> Vec<PathBuf> {
    let sf = root.join("src/building-tools");
    put(&sf, "mod.json", br#"{"id":"building-tools","name":"Building Tools","version":"1.2.0"}"#);
    put(&sf, "extended.mod.json", br#"{"schemaVersion":1,"launcher":"SF","enabled":false,"targets":["client"],"settings":{}}"#);
    put(&sf, "src/mod.lua", b"return {}");
    let set = root.join("src/flymode");
    put(&set, "init.lua", b"print('fly')");
    let ge = root.join("src/worstmap");
    put(&ge, "mod.json", br#"{"id":"worstmap","name":"The Worst Map Mod","version":"1.0.0","dll":"map.dll","side":"client"}"#);
    put(&ge, "map.dll", &build_test_dll(&["GreeneyeModStart"], b""));
    let kiln = root.join("src/weather");
    put(&kiln, "kiln.mod.json", br#"{ "id": "weather", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both" }"#);
    put(&kiln, "M.dll", b"MZ");
    vec![sf, set, ge, kiln]
}

fn pm(r: &LibraryRef, enabled: bool) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled }
}

struct World {
    t: Tmp,
    dirs: DataDirs,
    game: GameInstall,
    profile: profile::Profile,
}

/// The four mods imported and in a profile, switched on; activated in the game.
fn world(tag: &str, z: bool) -> World {
    let t = tmp(tag);
    let dirs = DataDirs::at(t.0.join("data"));
    let r = library::import(&dirs, &sources(&t.0), &mut NoProgress).unwrap();
    let find = |kind: ModKind, id: &str| r.imported.iter().chain(&r.existing).find(|x| x.kind == kind && x.id == id).cloned()
        .unwrap_or_else(|| panic!("{kind:?} {id} not imported: {r:?}"));
    let game = game(&t.0, z);
    let mut p = profile::create(&dirs, "Open folder", None).unwrap();
    p.mods.shroudforge.push(pm(&find(ModKind::ShroudForge, "building-tools"), true));
    p.mods.set.push(pm(&find(ModKind::Set, "flymode"), true));
    p.mods.greeneye.push(pm(&find(ModKind::Greeneye, "worstmap"), true));
    p.mods.kiln.push(pm(&find(ModKind::Kiln, "weather"), true));
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &game).unwrap();
    World { t, dirs, game, profile: p }
}

fn installed(w: &World, kind: ModKind, id: &str) -> Option<String> {
    let f = mod_folder::folders(&w.dirs, &w.game, &w.profile);
    f.mods.into_iter().find(|m| m.kind == kind && m.id == id).unwrap_or_else(|| panic!("{kind:?} {id} is not listed")).installed
}

fn path_of(w: &World, rel: &str) -> String {
    w.game.path.join(rel).to_string_lossy().into_owned()
}

#[test]
fn an_engines_mod_installed_in_the_game_opens_its_own_folder_there() {
    let w = world("installed", true);
    // Building Tools' kind: <game>/mods/<id>, next to the BuildingTools.ini it writes into the game folder
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), Some(path_of(&w, "mods/building-tools")));
    assert!(w.game.path.join("mods/building-tools/extended.mod.json").is_file());
    assert_eq!(installed(&w, ModKind::Set, "flymode"), Some(path_of(&w, "shrouded_engine_tweaks/mods/flymode")));
    assert_eq!(installed(&w, ModKind::Greeneye, "worstmap"), Some(path_of(&w, "greeneye/worstmap")));
}

#[test]
fn a_kiln_mod_in_z_mode_runs_from_the_library_so_it_has_no_folder_in_the_game() {
    let w = world("z-kiln", true);
    assert_eq!(installed(&w, ModKind::Kiln, "weather"), None);
    // the game folder holds no copy of it either
    assert!(!w.game.path.join("kiln/profiles").join(&w.profile.id).join("kiln/weather").exists());
}

#[test]
fn in_copy_mode_the_game_runs_a_copy_under_kiln_profiles_and_that_is_the_folder() {
    let w = world("copy-kiln", false);
    let copy = w.game.path.join("kiln/profiles").join(&w.profile.id).join("kiln/weather");
    assert!(copy.join("kiln.mod.json").is_file(), "activation made the copy");
    assert_eq!(installed(&w, ModKind::Kiln, "weather"), Some(copy.to_string_lossy().into_owned()));
    // ShroudForge's own folder still wins over its profile copy: ShroudForge never reads the copy
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), Some(path_of(&w, "mods/building-tools")));
}

#[test]
fn a_mod_that_is_not_installed_has_no_folder() {
    let mut w = world("off", true);
    // switched off and placed again: Kiln takes SET's and Greeneye's copies away
    w.profile.mods.shroudforge[0].enabled = false;
    w.profile.mods.set[0].enabled = false;
    w.profile.mods.greeneye[0].enabled = false;
    profile::save(&w.dirs, &w.profile).unwrap();
    engine_mods::place(&w.dirs, &w.profile, &w.game.path).unwrap();
    assert_eq!(installed(&w, ModKind::Set, "flymode"), None);
    assert_eq!(installed(&w, ModKind::Greeneye, "worstmap"), None);
    // ShroudForge keeps a switched-off mod in its folder (its switch is extended.mod.json's `enabled`): that folder is there
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), Some(path_of(&w, "mods/building-tools")));
    assert!(!kiln_manage::shroudforge::read_mod(&w.game.path.join("mods/building-tools")).unwrap().enabled);
    // not activated at all: nothing is in the game
    let fresh = world("fresh", true);
    std::fs::remove_dir_all(fresh.game.path.join("mods")).unwrap();
    assert_eq!(installed(&fresh, ModKind::ShroudForge, "building-tools"), None);
}

#[test]
fn a_folder_that_is_a_link_or_whose_id_is_not_a_folder_name_is_never_named() {
    let w = world("links", true);
    // the folder replaced by a link to somewhere else: never opened
    let elsewhere = w.t.0.join("elsewhere");
    std::fs::create_dir_all(&elsewhere).unwrap();
    std::fs::remove_dir_all(w.game.path.join("greeneye/worstmap")).unwrap();
    std::os::unix::fs::symlink(&elsewhere, w.game.path.join("greeneye/worstmap")).unwrap();
    assert_eq!(installed(&w, ModKind::Greeneye, "worstmap"), None);
    // a link above it, too
    std::fs::remove_dir_all(w.game.path.join("shrouded_engine_tweaks/mods/flymode")).unwrap();
    let real = w.t.0.join("real-set-mods");
    put(&real, "flymode/init.lua", b"x");
    std::fs::remove_dir_all(w.game.path.join("shrouded_engine_tweaks/mods")).unwrap();
    std::os::unix::fs::symlink(&real, w.game.path.join("shrouded_engine_tweaks/mods")).unwrap();
    assert_eq!(installed(&w, ModKind::Set, "flymode"), None);
    // an id that climbs out of the folder (a hand-edited profile or manifest) is no folder name
    let mut p = w.profile.clone();
    let mut evil = p.mods.shroudforge[0].clone();
    evil.id = "../../elsewhere".into();
    p.mods.shroudforge.push(evil);
    let f = mod_folder::folders(&w.dirs, &w.game, &p);
    let e = f.mods.iter().find(|m| m.id == "../../elsewhere").expect("listed");
    assert_eq!(e.installed, None);
    for bad in ["..", ".", "a/b", "a\\b", "", ".hidden", "con"] {
        assert!(!engine_mods::is_game_folder_name(bad), "{bad}");
    }
}

#[test]
fn open_game_folder_is_for_the_kinds_that_write_files_next_to_the_exe() {
    let w = world("root", true);
    let f = mod_folder::folders(&w.dirs, &w.game, &w.profile);
    assert_eq!(f.game_root_kinds.len(), 3, "{:?}", f.game_root_kinds);
    for k in [ModKind::ShroudForge, ModKind::Eml, ModKind::Native] {
        assert!(mod_folder::writes_game_root(k) && f.game_root_kinds.contains(&k), "{k:?}");
    }
    for k in [ModKind::Kiln, ModKind::Set, ModKind::Greeneye, ModKind::Flame, ModKind::Emf, ModKind::Plugin] {
        assert!(!mod_folder::writes_game_root(k) && !f.game_root_kinds.contains(&k), "{k:?}");
    }
    // the answer is the profile's mods, in the profile's order of kinds
    assert_eq!(f.mods.len(), 4);
}

#[test]
fn the_launchers_json_is_camel_case_with_no_folder_left_out() {
    let w = world("json", true);
    let v = serde_json::to_value(mod_folder::folders(&w.dirs, &w.game, &w.profile)).unwrap();
    assert!(v["gameRootKinds"].as_array().unwrap().iter().any(|k| k == "shroudforge"));
    let weather = v["mods"].as_array().unwrap().iter().find(|m| m["id"] == "weather").unwrap();
    assert!(weather.get("installed").is_none(), "a mod with no folder in the game has no `installed`: {weather}");
    let sf = v["mods"].as_array().unwrap().iter().find(|m| m["id"] == "building-tools").unwrap();
    assert_eq!(sf["installed"], path_of(&w, "mods/building-tools"));
}

#[test]
fn shroudforges_mods_folder_set_outside_the_game_is_where_its_mods_are() {
    let w = world("sf-elsewhere", true);
    let config = |mods: &str| put(&w.game.path, "shroudforge/config/modloader-config.json",
        serde_json::json!({ "paths": { "mods": mods } }).to_string().as_bytes());
    // ShroudForge's config names a folder beside the game (relative, as a Windows path): its mods are there
    let outside = w.t.0.join("SFMods");
    std::fs::create_dir_all(&outside).unwrap();
    std::fs::rename(w.game.path.join("mods/building-tools"), outside.join("building-tools")).unwrap();
    config(r"..\SFMods");
    assert_eq!(kiln_manage::shroudforge::mods_dir(&w.game.path).file_name().unwrap(), "SFMods");
    let want = Some(outside.join("building-tools").to_string_lossy().into_owned());
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), want, "relative, with ..");
    // the same folder named absolutely (Z: is the Linux root here)
    config(&format!("Z:{}", outside.to_string_lossy().replace('/', "\\")));
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), want, "absolute");
    // the mod's folder there swapped for a link: never named
    let elsewhere = w.t.0.join("elsewhere");
    std::fs::create_dir_all(&elsewhere).unwrap();
    std::fs::rename(outside.join("building-tools"), w.t.0.join("bt-moved")).unwrap();
    std::os::unix::fs::symlink(&elsewhere, outside.join("building-tools")).unwrap();
    assert_eq!(installed(&w, ModKind::ShroudForge, "building-tools"), None);
}

#[test]
fn an_absolute_id_or_a_file_in_the_folders_place_is_never_named() {
    let w = world("absolute", true);
    let mut p = w.profile.clone();
    for id in ["/etc", "C:\\Windows", "\\\\server\\share", "mods/../.."] {
        let mut m = p.mods.set[0].clone();
        m.id = id.into();
        p.mods.set.push(m);
    }
    let f = mod_folder::folders(&w.dirs, &w.game, &p);
    for m in f.mods.iter().filter(|m| m.kind == ModKind::Set && m.id != "flymode") {
        assert_eq!(m.installed, None, "{}", m.id);
    }
    // a file where Greeneye's folder was
    std::fs::remove_dir_all(w.game.path.join("greeneye/worstmap")).unwrap();
    put(&w.game.path, "greeneye/worstmap", b"x");
    assert_eq!(installed(&w, ModKind::Greeneye, "worstmap"), None);
}
