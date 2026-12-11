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
fn a_player_copy_of_the_addons_files_goes_aside_when_the_addon_brings_its_own() {
    // the workaround before 32.37: the player copied hdworld.pak into Kiln's copy by hand; it was the player's file
    let t = tmp("manual");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let m = import(&dirs, &wmm(&t.0)).imported[0].clone();
    let pid = profile::create(&dirs, "Map", None).unwrap().id;
    let copy = g.path.join("greeneye/unlock-map-markers");
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    put(&copy, "hdworld.pak", b"hd world tiles");
    put(&copy, "hdzones.bin", b"hd zones");
    // still there after the next activation and an off/on: extra files in Kiln's copy are the player's
    activate_with(&dirs, &g, &pid, vec![pm(&m, false)]);
    activate_with(&dirs, &g, &pid, vec![pm(&m, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"hd world tiles");
    // now the add-on: its files are Kiln's, and switching it off leaves no hd file in the copy
    let a = import(&dirs, &addon(&t.0)).imported[0].clone();
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, true)]);
    assert_eq!(std::fs::read(copy.join("hdworld.pak")).unwrap(), b"hd world tiles");
    activate_with(&dirs, &g, &pid, vec![pm(&m, true), pm(&a, false)]);
    assert!(!copy.join("hdworld.pak").exists() && !copy.join("hdzones.bin").exists(), "{:?}", files(&copy));
}

#[test]
fn a_pack_of_a_profile_with_the_addon_installs_it_as_an_addon_again() {
    use kiln_manage::modpack::ModpackSource;
    use kiln_manage::modpack::pack::{self, BuildRequest, InstallRequest};
    let t = tmp("pack");
    let creator = DataDirs::at(t.0.join("creator"));
    let m = import(&creator, &wmm(&t.0)).imported[0].clone();
    let a = import(&creator, &addon(&t.0)).imported[0].clone();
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
    assert!(ids.contains(&"unlock-map-markers") && ids.contains(&a.id.as_str()), "{ids:?}");
    let rec = library::record(&friend, &a).unwrap();
    assert_eq!(rec.addon_for.map(|f| f.id), Some("unlock-map-markers".into()), "the friend's entry is the same add-on");
}
