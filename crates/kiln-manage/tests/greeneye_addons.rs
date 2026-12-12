//! A data-only add-on for a Greeneye mod: "HD Map and Mini Map - The Worst Addon" (Nexus 515, `mcSQfCNa8.zip`) ships only
//! `greeneye/unlock-map-markers/hdworld.pak` and `hdzones.bin` for The Worst Map Mod (Nexus 220). The Library takes it
//! as an add-on of that mod (crate::addons); activation puts its files into Kiln's copy of the mod in
//! `<game>/greeneye/unlock-map-markers/`, and switching it off or removing it leaves exactly the mod's own files there
//! again (and what the mod wrote). Without the mod in the Library the import says which mod to install first.
#![cfg(all(unix, feature = "zip"))]

use kiln_manage::engine_mods;
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::library::{self, ImportReport, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::pe::build_test_dll;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use std::collections::BTreeSet;
use std::io::Write;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-greeneye-addon-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}
fn zip_of(entries: &[(&str, Vec<u8>)], out: &Path) {
    let mut w = zip::ZipWriter::new(std::fs::File::create(out).unwrap());
    for (name, data) in entries {
        w.start_file(*name, zip::write::SimpleFileOptions::default()).unwrap();
        w.write_all(data).unwrap();
    }
    w.finish().unwrap();
}

const MOD_JSON: &str = r#"{ "id": "unlock-map-markers", "name": "The Worst Map Mod", "version": "1.3.47",
  "dll": "unlock-map-markers.dll", "side": "client", "api": 2 }"#;

/// The Worst Map Mod's release zip (Greeneye's dbgcore.dll beside its folder, as it ships).
fn wmm(t: &Path) -> PathBuf {
    let z = t.join("In Game Map Markers and Mini Map - The Worst Map Mod-220-1-3-47-1794300000.zip");
    zip_of(&[
        ("dbgcore.dll", build_test_dll(&["MiniDumpWriteDump"], b"Greeneye Loader 1.2.2")),
        ("greeneye/unlock-map-markers/mod.json", MOD_JSON.as_bytes().to_vec()),
        ("greeneye/unlock-map-markers/unlock-map-markers.dll", build_test_dll(&["GreeneyeModHot", "GreeneyeModStart"], b"")),
        ("greeneye/unlock-map-markers/veins.bin", b"veins".to_vec()),
        ("greeneye/unlock-map-markers/hd/materials.txt", b"materials".to_vec()),
    ], &z);
    z
}

/// The add-on's zip as Nexus serves it: its two files under greeneye/unlock-map-markers/, nothing else.
fn addon(t: &Path) -> PathBuf {
    let z = t.join("mcSQfCNa8.zip");
    zip_of(&[
        ("greeneye/unlock-map-markers/hdworld.pak", b"hd world tiles".to_vec()),
        ("greeneye/unlock-map-markers/hdzones.bin", b"hd zones".to_vec()),
    ], &z);
    z
}

/// The add-on's zip as a browser download from its Nexus page names it (version 1.0 or 1.1), `world` its hdworld.pak.
fn addon_named(t: &Path, version: &str, world: &[u8]) -> PathBuf {
    let z = t.join(format!("HD Map and Mini Map - The Worst Addon-515-{}-1733912345.zip", version.replace('.', "-")));
    zip_of(&[
        ("greeneye/unlock-map-markers/hdworld.pak", world.to_vec()),
        ("greeneye/unlock-map-markers/hdzones.bin", b"hd zones".to_vec()),
    ], &z);
    z
}

fn import(dirs: &DataDirs, p: &Path) -> ImportReport {
    library::import(dirs, &[p.to_path_buf()], &mut NoProgress).unwrap()
}

fn game(t: &Path) -> GameInstall {
    let game = t.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let pfx = t.join("pfx");
    std::fs::create_dir_all(pfx.join("dosdevices")).unwrap();
    std::os::unix::fs::symlink("/", pfx.join("dosdevices/z:")).unwrap();
    GameInstall {
        id: "g-test".into(), kind: GameKind::Client, path: game, exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: Some(pfx), build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Z, source: "manual".into(),
    }
}

fn pm(r: &LibraryRef, enabled: bool) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled }
}

fn activate_with(dirs: &DataDirs, g: &GameInstall, pid: &str, mods: Vec<ProfileMod>) -> (profile::Activation, profile::ProfileFile) {
    let mut p = profile::get(dirs, pid).unwrap();
    p.mods.greeneye = mods;
    profile::save(dirs, &p).unwrap();
    let a = profile::activate(dirs, pid, g).unwrap();
    (a, profile::read_game_profile(&g.path).unwrap().unwrap())
}

/// Every file under `dir`, relative, without Kiln's marker.
fn files(dir: &Path) -> BTreeSet<String> {
    fn walk(root: &Path, dir: &Path, out: &mut BTreeSet<String>) {
        for e in std::fs::read_dir(dir).unwrap().flatten() {
            if e.path().is_dir() {
                walk(root, &e.path(), out);
            } else {
                out.insert(e.path().strip_prefix(root).unwrap().to_string_lossy().into_owned());
            }
        }
    }
    let mut out = BTreeSet::new();
    if dir.exists() { walk(dir, dir, &mut out); }
    out.remove(engine_mods::MARKER);
    out
}

#[test]
fn without_its_mod_the_addon_says_which_mod_to_install_first() {
    let t = tmp("first");
    let dirs = DataDirs::at(t.0.join("data"));
    let r = import(&dirs, &addon(&t.0));
    assert!(r.imported.is_empty() && r.existing.is_empty(), "{r:?}");
    assert_eq!(r.skipped.len(), 1, "{r:?}");
    assert_eq!(r.skipped[0].reason, "This is an add-on for The Worst Map Mod (unlock-map-markers); install that first: \
        https://www.nexusmods.com/enshrouded/mods/220. Then add this add-on again");
    assert!(r.skipped[0].path.ends_with("mcSQfCNa8.zip/greeneye/unlock-map-markers"), "{}", r.skipped[0].path);
    // what the drop's detection says about the zip (the launcher's library_detect)
    let d = library::detect(&addon(&t.0)).unwrap();
    assert_eq!(d.items.iter().map(|i| (i.kind, i.id.as_deref())).collect::<Vec<_>>(), [(library::DetectKind::Addon, Some("unlock-map-markers"))]);
}

#[test]
fn the_addon_is_an_entry_of_the_mods_kind_from_the_zip_or_its_unpacked_folder() {
    let t = tmp("entry");
    let unpacked = t.0.join("unpacked");
    put(&unpacked, "greeneye/unlock-map-markers/hdworld.pak", b"hd world tiles");
    put(&unpacked, "greeneye/unlock-map-markers/hdzones.bin", b"hd zones");
    for (how, path) in [("zip", addon(&t.0)), ("folder", unpacked.clone()), ("its folder", unpacked.join("greeneye/unlock-map-markers"))] {
        let dirs = DataDirs::at(t.0.join(format!("data-{}", how.replace(' ', "-"))));
        let mod_ref = import(&dirs, &wmm(&t.0)).imported[0].clone();
        let r = import(&dirs, &path);
        assert!(r.skipped.is_empty(), "{how}: {r:?}");
        let [a] = r.imported.as_slice() else { panic!("{how}: {r:?}") };
        assert_eq!(a.kind, ModKind::Greeneye, "{how}");
        assert!(a.id.starts_with("unlock-map-markers-addon-"), "{how}: {}", a.id);
        let rec = library::record(&dirs, a).unwrap();
        let f = rec.addon_for.expect("an add-on");
        assert_eq!((f.id.as_str(), f.name.as_str(), f.folder.as_str()), ("unlock-map-markers", "The Worst Map Mod", "greeneye/unlock-map-markers"), "{how}");
        assert_eq!(files(&library::path_of(&dirs, a).unwrap()), BTreeSet::from(["hdworld.pak".into(), "hdzones.bin".into()]), "{how}");
        // a download called mcSQfCNa8 names nothing: the add-on is called after its mod
        if how == "zip" { assert_eq!(rec.name.as_deref(), Some("The Worst Map Mod add-on")); }
        // the Library lists it with what it is for, beside its mod
        let listed = library::list(&dirs, Some(ModKind::Greeneye)).unwrap();
        assert_eq!(listed.iter().find(|e| e.id == a.id).unwrap().versions[0].addon_for.as_ref().map(|f| f.id.as_str()), Some("unlock-map-markers"));
        assert!(listed.iter().find(|e| e.id == mod_ref.id).unwrap().versions[0].addon_for.is_none());
        // the same files again are the same entry
        let again = import(&dirs, &path);
        assert_eq!(again.existing, [a.clone()], "{how}: {again:?}");
    }
}

#[test]
fn activation_puts_the_addon_into_the_mods_copy_and_switching_it_off_restores_the_mod_exactly() {
    let t = tmp("placed");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    let own = files(&library::path_of(&dirs, &m).unwrap());

    // the mod alone, and the mod writes its settings into its folder
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    assert_eq!(files(&copy), own);
    put(&copy, "minimap_config.ini", b"[MinimapV2]\nZoom=3\n");
    let mut with_settings = own.clone();
    with_settings.insert("minimap_config.ini".into());

    // the add-on on: its files are in the mod's copy, beside the mod's; kiln-greeneye is handed the mod only
    let (act, file) = activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    assert!(!act.warnings.iter().any(|w| w.contains(&a.id)), "{:?}", act.warnings);
    assert_eq!(file.mods.greeneye.iter().map(|e| e.id.as_str()).collect::<Vec<_>>(), ["unlock-map-markers"], "no add-on in profile.json");
    assert_eq!(file.mods.greeneye[0].path, format!("Z:{}", copy.display()).replace('/', "\\"), "the mod still runs from its copy");
    let mut with_addon = with_settings.clone();
    with_addon.extend(["hdworld.pak".to_string(), "hdzones.bin".to_string()]);
    assert_eq!(files(&copy), with_addon);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"hd world tiles");
    assert_eq!(std::fs::read_to_string(copy.join("minimap_config.ini")).unwrap(), "[MinimapV2]\nZoom=3\n");
    assert!(!g.path.join(format!("greeneye/{}", a.id)).exists(), "the add-on has no folder of its own");
    assert!(profile::refresh_active(&dirs, &g).unwrap().is_none(), "current: nothing to redo before the next start");

    // switched off: the copy is the mod's own files again (and what the mod wrote), the add-on's files are gone,
    // not kept as the player's
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, false)]);
    assert_eq!(files(&copy), with_settings);
    for f in &own {
        assert_eq!(std::fs::read(copy.join(f)).unwrap(), std::fs::read(library::path_of(&dirs, &m).unwrap().join(f)).unwrap(), "{f}");
    }
    let kept = g.path.join("kiln/kept-mod-files/greeneye/unlock-map-markers");
    assert!(!files(&kept).iter().any(|f| f.starts_with("hd")), "{:?}", files(&kept));

    // on again, then out of the profile: the same
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    assert_eq!(files(&copy), with_addon);
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    assert_eq!(files(&copy), with_settings);

    // the mod off with the add-on on: nothing to add it to, and the launcher says so
    let (act, _) = activate_with(&dirs, &g, &pid, vec![pm(&m, false), pm(&a, true)]);
    assert!(!copy.exists());
    assert!(act.warnings.iter().any(|w| w.contains(&a.id) && w.contains("add-on for The Worst Map Mod")), "{:?}", act.warnings);
    // and the mod back on brings back its settings, without the add-on's files once that is off
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, false)]);
    assert_eq!(files(&copy), with_settings);
}

#[test]
fn a_player_copy_of_the_addons_files_waits_aside_while_the_addon_is_on_and_comes_back_after() {
    // the workaround before 32.37: the player copied hdworld.pak into Kiln's copy by hand; it is the player's file
    let t = tmp("manual");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    let kept = g.path.join("kiln/kept-mod-files/greeneye/unlock-map-markers");
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    put(&copy, "hdworld.pak", b"the player's own tiles");
    put(&copy, "hdzones.bin", b"the player's own zones");
    // still there after the next activation and an off/on: extra files in Kiln's copy are the player's
    activate_with(&dirs, &g, &pid, vec![pm(&m, false)]);
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"the player's own tiles");
    // now the add-on: its files are in the copy, the player's wait in the kept folder, and the launcher says so
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    let (act, _) = activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"hd world tiles");
    assert_eq!(std::fs::read(kept.join("hdworld.pak")).unwrap(), b"the player's own tiles");
    assert!(act.kept_files.iter().any(|k| k.contains("kept your files (hdworld.pak, hdzones.bin)") && k.contains("back when the add-on is off")),
        "{:?}", act.kept_files);
    // the add-on off: the player's files are back, byte for byte, and nothing waits any more
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, false)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"the player's own tiles");
    assert_eq!(std::fs::read(copy.join("hdzones.bin")).unwrap(), b"the player's own zones");
    assert!(!kept.join("hdworld.pak").exists() && !kept.join("hdzones.bin").exists(), "{:?}", files(&kept));
    // and they stay the player's: the next activation keeps them
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"the player's own tiles");
}

#[test]
fn removing_the_addon_keeps_the_mods_files_what_it_wrote_and_the_players_own_files() {
    // the add-on, a file the player added under another name, a file the player added under the add-on's name and the
    // files the mod writes, all in one copy; then the add-on leaves the profile and the Library
    let t = tmp("together");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    let own = files(&library::path_of(&dirs, &m).unwrap());
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    put(&copy, "hdzones.bin", b"the player's zones");
    put(&copy, "icons/custom.png", b"the player's icons");
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    // while it runs, the mod writes its settings, its progress and a cache, and changes the setting it ships
    put(&copy, "minimap_config.ini", b"[MinimapV2]\nZoom=3\n");
    put(&copy, "looted_chests.ini", b"chest1\n");
    put(&copy, "cache/tiles.db", b"cache");
    assert_eq!(std::fs::read(copy.join("hdzones.bin")).unwrap(), b"hd zones");
    assert!(profile::refresh_active(&dirs, &g).unwrap().is_none(), "what the mod wrote changes nothing to redo");

    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    library::remove(&dirs, &a, false).unwrap();
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    let mut want = own.clone();
    want.extend(["hdzones.bin", "icons/custom.png", "minimap_config.ini", "looted_chests.ini", "cache/tiles.db"].map(String::from));
    assert_eq!(files(&copy), want, "the mod's own files, what it wrote and the player's");
    assert!(!copy.join("hdworld.pak").exists());
    assert_eq!(std::fs::read(copy.join("hdzones.bin")).unwrap(), b"the player's zones");
    assert_eq!(std::fs::read(copy.join("icons/custom.png")).unwrap(), b"the player's icons");
    assert_eq!(std::fs::read(copy.join("cache/tiles.db")).unwrap(), b"cache");
    assert_eq!(std::fs::read(copy.join("looted_chests.ini")).unwrap(), b"chest1\n");
    for f in &own {
        assert_eq!(std::fs::read(copy.join(f)).unwrap(), std::fs::read(library::path_of(&dirs, &m).unwrap().join(f)).unwrap(), "{f}");
    }
}

#[test]
fn two_addons_with_the_same_file_the_last_by_id_wins_with_a_warning() {
    let t = tmp("two");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    // another add-on with its own hdworld.pak and a file of its own
    let other = t.0.join("Darker Map Tiles.zip");
    zip_of(&[("greeneye/unlock-map-markers/hdworld.pak", b"dark tiles".to_vec()),
             ("greeneye/unlock-map-markers/dark.cfgx", b"dark".to_vec())], &other);
    let b = import(&dirs, &other).imported[0].clone();
    assert_ne!(a.id, b.id);
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    let (first, last) = if a.id < b.id { (&a, &b) } else { (&b, &a) };
    let last_bytes: &[u8] = if last.id == b.id { b"dark tiles" } else { b"hd world tiles" };
    let first_bytes: &[u8] = if first.id == b.id { b"dark tiles" } else { b"hd world tiles" };
    // either order in the profile: the same file in the copy, and the warning names both
    for mods in [vec![pm(&m, true), pm(&a, true), pm(&b, true)], vec![pm(&m, true), pm(&b, true), pm(&a, true)]] {
        let (act, _) = activate_with(&dirs, &g, &pid, mods);
        assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), last_bytes);
        assert!(copy.join("hdzones.bin").is_file() && copy.join("dark.cfgx").is_file());
        assert!(act.warnings.iter().any(|w| w.contains("hdworld.pak is in more than one of its add-ons") && w.contains(&first.id)
            && w.contains(&last.id) && w.contains("Darker Map Tiles")), "{:?}", act.warnings);
    }
    // the winner off: the other's file, and no warning
    let mods = vec![pm(&m, true), pm(first, true), pm(last, false)];
    let (act, _) = activate_with(&dirs, &g, &pid, mods);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), first_bytes);
    assert!(!act.warnings.iter().any(|w| w.contains("more than one")), "{:?}", act.warnings);
}

#[test]
fn a_new_version_of_the_addon_is_the_same_entry_with_the_nexus_name_and_version() {
    let t = tmp("update");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let v1 = import(&dirs, &addon_named(&t.0, "1.0", b"tiles 1.0")).imported[0].clone();
    let v2 = import(&dirs, &addon_named(&t.0, "1.1", b"tiles 1.1")).imported[0].clone();
    assert_eq!(v1.id, v2.id, "the same files by name: the same add-on");
    assert_eq!((v1.version.as_str(), v2.version.as_str()), ("1.0.0", "1.1.0"), "the version in Nexus' file name");
    let rec = library::record(&dirs, &v2).unwrap();
    assert_eq!(rec.name.as_deref(), Some("HD Map and Mini Map - The Worst Addon"));
    let listed = library::list(&dirs, Some(ModKind::Greeneye)).unwrap();
    assert_eq!(listed.iter().find(|e| e.id == v2.id).unwrap().name, "HD Map and Mini Map - The Worst Addon");
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&v1, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"tiles 1.0");
    put(&copy, "minimap_config.ini", b"zoom");
    let (act, _) = activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&v2, true)]);
    assert!(!act.warnings.iter().any(|w| w.contains(&v2.id)), "{:?}", act.warnings);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"tiles 1.1");
    assert_eq!(std::fs::read(copy.join("minimap_config.ini")).unwrap(), b"zoom");
    assert!(!g.path.join("kiln/kept-mod-files/greeneye/unlock-map-markers/hdworld.pak").exists(), "the old version's file is Kiln's, not kept");
}

#[test]
fn copy_mode_with_a_core_that_runs_a_profile_copy_says_the_addon_is_not_in_it() {
    // no Kiln runtime receipt in this game folder: the core counts as one that cannot read greeneye/<id> from the profile,
    // so copy mode gives it a copy under kiln/profiles/ with the mod's own files only
    let t = tmp("copymode");
    let dirs = DataDirs::at(t.0.join("data"));
    let mut g = game(&t.0);
    // no Wine prefix Kiln can name the data folder through: Copy mode
    g.prefix = None;
    g.path_mode = PathMode::Copy;
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let (act, file) = activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    assert_eq!(act.path_mode, PathMode::Copy);
    assert!(file.mods.greeneye[0].path.contains("profiles"), "{}", file.mods.greeneye[0].path);
    assert!(act.warnings.iter().any(|w| w.contains(&a.id) && w.contains("too old") && w.contains("Runtime page")), "{:?}", act.warnings);
}

#[cfg(feature = "server")]
#[test]
fn the_server_mods_page_leaves_an_addon_out_and_says_why() {
    use kiln_manage::server::{control, instance::ServerInstance};
    let t = tmp("server");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    std::fs::create_dir_all(&server).unwrap();
    let inst: ServerInstance = serde_json::from_value(serde_json::json!({
        "id": "srv", "name": "srv", "kind": "local", "dir": server, "port": 27140, "queryPort": 27140,
        "wine": null, "policy": "any", "source": "launcher", "remote": null
    })).unwrap();
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    let e = control::sync(&dirs, &inst, &[m, a.clone()], &mut NoProgress).unwrap_err();
    assert!(e.message.contains(&a.id) && e.message.contains("an add-on for The Worst Map Mod"), "{}", e.message);
    assert!(server.join("greeneye/unlock-map-markers/mod.json").is_file(), "the mod itself went in");
    assert!(!server.join(format!("greeneye/{}", a.id)).exists(), "no folder of the add-on's own");
}

#[test]
fn a_pack_of_a_profile_with_the_addon_installs_it_as_an_addon_again() {
    let t = tmp("pack");
    let creator = DataDirs::at(t.0.join("creator"));
    let m = import(&creator, &wmm(&t.0)).imported[0].clone();
    let a = import(&creator, &addon_named(&t.0, "1.0", b"hd world tiles")).imported[0].clone();
    check_pack(&t, creator, m, a);
}

#[test]
fn a_pack_keeps_an_addon_bound_to_a_long_mod_id() {
    let t = tmp("pack-long-id");
    let creator = DataDirs::at(t.0.join("creator"));
    let id = "m".repeat(64);
    let folder = t.0.join("greeneye").join(&id);
    put(&folder, "mod.json", MOD_JSON.replace("unlock-map-markers", &id).as_bytes());
    put(&folder, &format!("{id}.dll"), &build_test_dll(&["GreeneyeModHot", "GreeneyeModStart"], b""));
    let m = import(&creator, &folder).imported[0].clone();
    let z = t.0.join("HD Map and Mini Map - The Worst Addon-515-1-0-1733912345.zip");
    zip_of(&[(&format!("greeneye/{id}/hdworld.pak"), b"tiles".to_vec())], &z);
    let a = import(&creator, &z).imported[0].clone();
    assert_eq!(m.id, id);
    check_pack(&t, creator, m, a);
}

fn check_pack(t: &Tmp, creator: DataDirs, m: LibraryRef, a: LibraryRef) {
    use kiln_manage::modpack::ModpackSource;
    use kiln_manage::modpack::pack::{self, BuildRequest, InstallRequest};
    assert_eq!(a.version, "1.0.0");
    // as the pack tests do: entries a little older than now (a fresh entry may still be being written)
    for r in [&m, &a] {
        let at = library::path_of(&creator, r).unwrap();
        for e in std::fs::read_dir(&at).unwrap().flatten().filter(|e| e.path().is_file()) {
            std::fs::File::options().write(true).open(e.path()).unwrap().set_modified(std::time::UNIX_EPOCH + std::time::Duration::from_secs(1)).unwrap();
        }
        std::fs::File::options().write(true).open(format!("{}.json", at.display())).unwrap()
            .set_modified(std::time::SystemTime::now() - std::time::Duration::from_secs(120)).unwrap();
    }
    let mut p = profile::create(&creator, "Map", None).unwrap();
    p.mods.greeneye = vec![pm(&m, true), pm(&a, true)];
    let p = profile::save(&creator, &p).unwrap();
    let built = pack::build(&creator, &BuildRequest { profile: p.id, version: "1.0.0".into(), ..Default::default() }, &t.0.join("out"), &mut NoProgress)
        .unwrap_or_else(|e| panic!("{e:?}"));
    let friend = DataDirs::at(t.0.join("friend"));
    let req = InstallRequest { source: ModpackSource::Path { path: built.file.clone(), sha256: Some(built.sha256.clone()) }, consent: true,
        allow_http: false, name: None, optional: Default::default(), activate: None };
    let done = pack::install(&friend, None, &req, &mut NoProgress).unwrap_or_else(|e| panic!("{e:?}"));
    let ids: Vec<&str> = done.profile.mods.greeneye.iter().map(|e| e.id.as_str()).collect();
    assert!(ids.contains(&m.id.as_str()) && ids.contains(&a.id.as_str()), "{ids:?}");
    let rec = library::record(&friend, &a).unwrap();
    assert_eq!(rec.addon_for.map(|f| f.id), Some(m.id), "the friend's entry is the same add-on");
    assert_eq!(rec.name.as_deref(), Some("HD Map and Mini Map - The Worst Addon"), "with the creator's name and version");
    assert!(done.profile.mods.greeneye.iter().any(|e| e.id == a.id && e.version == "1.0.0"));
}
