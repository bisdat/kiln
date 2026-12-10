//! GreenEye support as a runtime part of its own (`greeneye`, default on): kiln-greeneye.dll left `core`, so a player
//! whose antivirus flags it can leave it out. The part list, the move of an install whose `core` brought the DLL, the
//! opt-out kept across updates, a failed install that offers "Install without GreenEye support", and what a profile's
//! Greeneye mods say while the part is off.
#![cfg(feature = "zip")]

use kiln_manage::bundle::{self, CreateOptions};
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::install::{self, GREENEYE_DLL, GREENEYE_OFF, GREENEYE_PART, InstallOptions};
use kiln_manage::manifest::{ModKind, RunSide};
use kiln_manage::pe::build_test_dll;
use kiln_manage::task::NoProgress;
use kiln_manage::{Error, ErrorCode, engine_mods, paths::DataDirs, profile};
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-greeneye-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p)
}

fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

fn opts(epoch: i64, git: &str) -> CreateOptions {
    CreateOptions { source_date_epoch: epoch, git: git.into() }
}

/// A stage like tools/package/stage.sh writes. `split`: kiln-greeneye.dll in its own `greeneye` part (since this
/// change); else in `core`, as every bundle before it had it.
fn stage(root: &Path, tag: &str, split: bool) -> PathBuf {
    let s = root.join(format!("stage-{tag}"));
    let greeneye = if split {
        r#", "greeneye": { "sides": ["server", "client"], "default": true, "requires": ["core"], "description": "kiln-greeneye" }"#
    } else {
        ""
    };
    put(&s, "kiln-runtime.json", format!(r#"{{
  "format": 1, "kiln": "0.2.0-dev", "abi": 2, "api": "0.2.0", "dotnet": "10.0.14",
  "components": {{
    "core": {{ "sides": ["server", "client"], "default": true }},
    "sigdb-server": {{ "sides": ["server"], "default": true, "requires": ["core"] }},
    "sigdb-client": {{ "sides": ["client"], "default": true, "requires": ["core"] }},
    "emf": {{ "sides": ["server", "client"], "default": true, "requires": ["core"] }}{greeneye}
  }},
  "builds": {{}},
  "config": ["kiln/kiln.json"]
}}"#).as_bytes());
    let proxy = build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], format!("KilnProxy/2 0.2.0-dev+{tag}\0").as_bytes());
    put(&s, "core/dinput8.dll", &proxy);
    put(&s, "core/kiln/kiln-core.dll", format!("core {tag}").as_bytes());
    put(&s, "core/kiln/kiln.json", b"{}\n");
    put(&s, "core/kiln/plugins/kiln-flame.dll", b"flame plugin");
    put(&s, &format!("{}/{GREENEYE_DLL}", if split { GREENEYE_PART } else { "core" }), b"greeneye plugin");
    put(&s, "sigdb-client/kiln/sigdb/client.json", b"{\"symbols\":{}}");
    put(&s, "sigdb-server/kiln/sigdb/server.json", b"{\"symbols\":{}}");
    put(&s, "emf/kiln/plugins/kiln-emf.dll", b"emf plugin");
    s
}

fn client(dir: &Path) -> GameInstall {
    GameInstall {
        id: "g-test".into(),
        kind: GameKind::Client,
        path: dir.to_path_buf(),
        exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID,
        library: None,
        platform: Platform::Proton,
        prefix: None,
        build_id: Some("26404966".into()),
        exe_sha256: None,
        steam_flavor: None,
        path_mode: PathMode::Copy,
        source: "manual".into(),
    }
}

fn game(root: &Path) -> (DataDirs, GameInstall) {
    let g = root.join("Enshrouded");
    put(&g, "enshrouded.exe", b"MZ fake game");
    (DataDirs::at(root.join("data")), client(&g))
}

fn comps(r: &install::InstallReceipt) -> Vec<&str> {
    r.runtime.components.iter().map(String::as_str).collect()
}

fn component_of<'a>(r: &'a install::InstallReceipt, path: &str) -> Option<&'a str> {
    r.files.iter().find(|f| f.path == path).and_then(|f| f.component.as_deref())
}

fn only(part: &[&str]) -> InstallOptions {
    InstallOptions { components: Some(part.iter().map(|s| s.to_string()).collect()), ..Default::default() }
}

/// Runtime's picker with greeneye unticked (and "Install without GreenEye support"): the list and the part left out.
fn picked_without_greeneye(part: &[&str]) -> InstallOptions {
    InstallOptions { without: vec![GREENEYE_PART.into()], ..only(part) }
}

#[test]
fn greeneye_is_a_default_part_of_its_own_on_both_sides() {
    let t = tmp("list");
    let b = bundle::create(&stage(&t.0, "a", true), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let m = bundle::verify(&b, &mut NoProgress).unwrap();
    assert!(m.components[GREENEYE_PART].default);
    for (side, sigdb) in [(RunSide::Client, "sigdb-client"), (RunSide::Server, "sigdb-server")] {
        assert_eq!(install::select_components(&m, side, None).unwrap(), ["core", "emf", GREENEYE_PART, sigdb]);
        let plan = install::plan(&m, side, None).unwrap();
        let dll = plan.iter().find(|f| f.path == GREENEYE_DLL).expect("the DLL is in the default plan");
        assert_eq!(dll.component, GREENEYE_PART);
        // listed with its size and hash like every other file
        assert_eq!(dll.size, b"greeneye plugin".len() as u64);
        assert_eq!(dll.sha256.len(), 64);
        // core no longer brings it: an install of core alone has no GreenEye support
        let core_only = install::plan(&m, side, Some(&["core".into()])).unwrap();
        assert!(!core_only.iter().any(|f| f.path == GREENEYE_DLL), "{core_only:?}");
        assert!(core_only.iter().any(|f| f.path == "kiln/plugins/kiln-flame.dll"));
    }
}

#[test]
fn an_install_whose_core_brought_the_dll_keeps_it_as_the_greeneye_part() {
    let t = tmp("migrate");
    let (dirs, inst) = game(&t.0);
    let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let r1 = install::install(&dirs, &inst, &old, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(component_of(&r1, GREENEYE_DLL), Some("core"));
    assert!(!install::greeneye_off(&inst.path), "core brought it");
    // the update (no choice, as Play's Update game and the update notice send it)
    let new = bundle::create(&stage(&t.0, "b", true), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let new = bundle::import(&dirs, &new).unwrap().file;
    let r2 = install::install(&dirs, &inst, &new, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r2), ["core", "emf", GREENEYE_PART, "sigdb-client"]);
    assert_eq!(r2.runtime.deselected.as_deref(), Some(&[][..]));
    assert_eq!(component_of(&r2, GREENEYE_DLL), Some(GREENEYE_PART));
    assert_eq!(std::fs::read(inst.path.join(GREENEYE_DLL)).unwrap(), b"greeneye plugin");
    let st = install::status(&dirs, &inst).unwrap();
    assert!(st.modified.is_empty() && st.missing_parts.is_empty(), "{st:?}");
    assert!(!install::greeneye_off(&inst.path));
}

#[test]
fn turned_off_greeneye_stays_off_across_updates_and_core_never_brings_it_back() {
    let t = tmp("off");
    let (dirs, inst) = game(&t.0);
    // an install from before the split: the DLL came with core
    let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let old = bundle::import(&dirs, &old).unwrap().file;
    install::install(&dirs, &inst, &old, &InstallOptions::default(), &mut NoProgress).unwrap();
    // Runtime's picker: everything but greeneye
    let b = bundle::create(&stage(&t.0, "b", true), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let b = bundle::import(&dirs, &b).unwrap().file;
    let r = install::install(&dirs, &inst, &b, &picked_without_greeneye(&["core", "emf", "sigdb-client"]), &mut NoProgress).unwrap();
    assert_eq!(r.runtime.deselected.as_deref(), Some(&[GREENEYE_PART.to_string()][..]));
    assert!(!inst.path.join(GREENEYE_DLL).exists(), "turning it off removes the file");
    assert!(inst.path.join("kiln/plugins/kiln-flame.dll").is_file(), "the rest of core stays");
    assert!(install::greeneye_off(&inst.path));
    let st = install::status(&dirs, &inst).unwrap();
    assert!(st.modified.is_empty() && st.missing_files.is_empty() && st.missing_parts.is_empty(), "turned off is not missing: {st:?}");
    // the next update (no choice) keeps it off, and its core does not bring the DLL back
    let c = bundle::create(&stage(&t.0, "c", true), &t.0.join("out"), &opts(1_793_966_400, "ccccccc")).unwrap();
    let r2 = install::install(&dirs, &inst, &c, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r2), ["core", "emf", "sigdb-client"]);
    assert_eq!(r2.runtime.deselected, r.runtime.deselected);
    assert!(!inst.path.join(GREENEYE_DLL).exists());
    assert_eq!(std::fs::read(inst.path.join("kiln/kiln-core.dll")).unwrap(), b"core c", "core itself was updated");
    // a rollback to a bundle from before the split (the DLL in its core) brings it back with core; forward again it goes
    let rb = install::rollback(&dirs, &inst, "0.2.0-dev+20261104.aaaaaaa", &mut NoProgress).unwrap();
    assert_eq!(rb.runtime.deselected.as_deref(), Some(&[GREENEYE_PART.to_string()][..]), "the opt-out survives a rollback");
    let up = install::install(&dirs, &inst, &c, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(!comps(&up).contains(&GREENEYE_PART));
    assert!(!inst.path.join(GREENEYE_DLL).exists());
    // turning it on again is an explicit choice: the file is back, nothing is off
    let on = install::install(&dirs, &inst, &c, &only(&["core", "emf", GREENEYE_PART, "sigdb-client"]), &mut NoProgress).unwrap();
    assert_eq!(on.runtime.deselected.as_deref(), Some(&[][..]));
    assert!(inst.path.join(GREENEYE_DLL).is_file());
    assert!(!install::greeneye_off(&inst.path));
}

/// A RuntimeFile list of a split bundle, as an install plans it.
fn split_files(root: &Path) -> Vec<kiln_manage::bundle::RuntimeFile> {
    let b = bundle::create(&stage(root, "f", true), &root.join("out-f"), &opts(1_793_793_600, "fffffff")).unwrap();
    install::plan(&bundle::verify(&b, &mut NoProgress).unwrap(), RunSide::Client, None).unwrap()
}

#[test]
fn a_blocked_greeneye_dll_offers_an_install_without_it_and_that_install_works() {
    let t = tmp("blocked");
    let files = split_files(&t.0);
    let raw = Error::new(ErrorCode::Permission, format!(r"installing D:\G\{GREENEYE_DLL}: Access is denied. (os error 5)"));
    // Windows refused the file (kiln_manage::blocked): the error gains withoutPart, its blocked detail stays
    let e = install::offer_without(kiln_manage::blocked::mark_with(raw.clone(), Some(5), GREENEYE_DLL, true), &files);
    assert_eq!(e.detail.as_ref().unwrap()["withoutPart"], GREENEYE_PART);
    assert_eq!(kiln_manage::blocked::of(&e).unwrap().path, GREENEYE_DLL);
    // the staged copy's path counts as its place in the game
    let staged = format!("kiln/.staging-3c989a8dd3a9/new/{GREENEYE_DLL}");
    let e = install::offer_without(kiln_manage::blocked::mark_with(raw.clone(), Some(226), &staged, true), &files);
    assert_eq!(e.detail.as_ref().unwrap()["withoutPart"], GREENEYE_PART);
    // an antivirus that deleted it right after the write: the read-back names only that file
    let gone = Error::new(ErrorCode::HashMismatch, "the install was undone").with_detail(serde_json::json!({ "files": [GREENEYE_DLL] }));
    assert_eq!(install::offer_without(gone, &files).detail.unwrap()["withoutPart"], GREENEYE_PART);
    // anything else gets no offer: another blocked file, the read-back naming more than GreenEye, no detail at all
    let flame = install::offer_without(kiln_manage::blocked::mark_with(raw.clone(), Some(5), "kiln/plugins/kiln-flame.dll", true), &files);
    assert!(flame.detail.unwrap().get("withoutPart").is_none());
    let both = Error::new(ErrorCode::HashMismatch, "undone").with_detail(serde_json::json!({ "files": [GREENEYE_DLL, "dinput8.dll"] }));
    assert!(install::offer_without(both, &files).detail.unwrap().get("withoutPart").is_none());
    assert_eq!(install::offer_without(raw.clone(), &files), raw);
    assert_eq!(install::without_part(&[GREENEYE_DLL.to_string()], &files), Some(GREENEYE_PART));
    assert_eq!(install::without_part(&[], &files), None);

    // the offer's action (the launcher's partsWithout): the parts the update would install, less greeneye, as a choice
    let (dirs, inst) = game(&t.0);
    let b = bundle::create(&stage(&t.0, "g", true), &t.0.join("out-g"), &opts(1_793_880_000, "abcdef1")).unwrap();
    let m = bundle::verify(&b, &mut NoProgress).unwrap();
    let want: Vec<String> = install::resolve_components(&m, RunSide::Client, None, None).unwrap().components
        .into_iter().filter(|c| c != GREENEYE_PART).collect();
    let r = install::install(&dirs, &inst, &b, &InstallOptions { components: Some(want), without: vec![GREENEYE_PART.into()], ..Default::default() }, &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "sigdb-client"]);
    assert_eq!(r.runtime.deselected.as_deref(), Some(&[GREENEYE_PART.to_string()][..]));
    assert!(!inst.path.join(GREENEYE_DLL).exists() && inst.path.join("dinput8.dll").is_file());
}

#[test]
fn greeneye_mods_say_the_part_is_off_and_nothing_else_does() {
    let t = tmp("status");
    let (dirs, inst) = game(&t.0);
    let b = bundle::create(&stage(&t.0, "s", true), &t.0.join("out"), &opts(1_793_880_000, "5555555")).unwrap();
    let row = |g: &Path| engine_mods::status(g).into_iter().find(|s| s.kind == ModKind::Greeneye).expect("a greeneye row");
    // no Kiln in the folder: nothing to say
    assert!(!install::greeneye_off(&inst.path));
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(row(&inst.path).prerequisite, None, "installed: no prerequisite note");
    // a profile with one Greeneye mod on, one off
    let mut p = profile::create(&dirs, "GE", None).unwrap();
    let m = |id: &str, enabled| profile::ProfileMod { id: id.into(), version: "1.0.0".into(), hash: "0".repeat(64), enabled };
    p.mods.greeneye = vec![m("zoom-out", true), m("old-hud", false)];
    let preview = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&inst.path)).unwrap();
    assert!(!preview.warnings.iter().any(|w| w.contains(GREENEYE_OFF)), "{:?}", preview.warnings);

    // turned off in Runtime
    install::install(&dirs, &inst, &b, &picked_without_greeneye(&["core", "emf", "sigdb-client"]), &mut NoProgress).unwrap();
    assert!(install::greeneye_off(&inst.path));
    let r = row(&inst.path);
    let pre = r.prerequisite.expect("the greeneye row says the part is off");
    assert!(!pre.available);
    assert!(pre.text.starts_with(GREENEYE_OFF), "{}", pre.text);
    // the other engines' rows say nothing about it
    for s in engine_mods::status(&inst.path).into_iter().filter(|s| s.kind != ModKind::Greeneye && s.kind != ModKind::Xhl) {
        assert_eq!(s.prerequisite, None, "{:?}", s.kind);
    }
    let preview = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&inst.path)).unwrap();
    let w: Vec<&String> = preview.warnings.iter().filter(|w| w.contains(GREENEYE_OFF)).collect();
    assert_eq!(w, [&profile::greeneye_off_warning(1)]);
    assert!(w[0].contains("1 Greeneye mod in this profile will not run"), "{}", w[0]);
    // without Greeneye mods switched on, the preview says nothing
    p.mods.greeneye[0].enabled = false;
    let preview = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&inst.path)).unwrap();
    assert!(!preview.warnings.iter().any(|w| w.contains(GREENEYE_OFF)));

    // a DLL an antivirus took while the part is on is a missing file (Repair), not "turned off"
    install::install(&dirs, &inst, &b, &InstallOptions { components: Some(vec!["core".into(), "emf".into(), GREENEYE_PART.into(), "sigdb-client".into()]), ..Default::default() }, &mut NoProgress).unwrap();
    std::fs::remove_file(inst.path.join(GREENEYE_DLL)).unwrap();
    assert!(!install::greeneye_off(&inst.path));
    assert_eq!(row(&inst.path).prerequisite, None);
    assert_eq!(install::status(&dirs, &inst).unwrap().missing_files, [GREENEYE_DLL]);
}

/// A component list from before GreenEye support was a part of its own (a kilnctl script, tools/package/parity.sh):
/// `core` brought the DLL then, so the list never chose to drop it. Only `without` (the launcher's picker, its offer,
/// `kilnctl --without`) or an earlier opt-out turns it off.
#[test]
fn an_old_component_list_that_names_core_keeps_greeneye() {
    let t = tmp("oldlist");
    let (dirs, inst) = game(&t.0);
    let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    // the script's list, as written for the old bundle
    let script = only(&["core", "emf", "sigdb-client"]);
    let r1 = install::install(&dirs, &inst, &old, &script, &mut NoProgress).unwrap();
    assert_eq!(component_of(&r1, GREENEYE_DLL), Some("core"));
    // the same list on the split bundle: GreenEye support stays, now as its own part, and nothing counts as off
    let new = bundle::create(&stage(&t.0, "b", true), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r2 = install::install(&dirs, &inst, &new, &script, &mut NoProgress).unwrap();
    assert_eq!(comps(&r2), ["core", "emf", GREENEYE_PART, "sigdb-client"]);
    assert_eq!(r2.runtime.deselected.as_deref(), Some(&[][..]));
    assert_eq!(component_of(&r2, GREENEYE_DLL), Some(GREENEYE_PART));
    assert!(inst.path.join(GREENEYE_DLL).is_file());
    // a fresh folder with that list: the same
    let t2 = tmp("oldlist-fresh");
    let (dirs2, inst2) = game(&t2.0);
    let fresh = install::install(&dirs2, &inst2, &new, &script, &mut NoProgress).unwrap();
    assert!(comps(&fresh).contains(&GREENEYE_PART) && inst2.path.join(GREENEYE_DLL).is_file());
    // a list without core says nothing about it either way (select_components adds core; GreenEye support with it)
    let m = bundle::verify(&new, &mut NoProgress).unwrap();
    let c = install::resolve_components(&m, RunSide::Client, None, Some(&["emf".into()])).unwrap();
    assert_eq!(c.components, ["core", "emf", GREENEYE_PART]);

    // turned off on purpose (the launcher's picker): off, and the old list run again later keeps it off
    let off = install::install(&dirs, &inst, &new, &picked_without_greeneye(&["core", "emf", "sigdb-client"]), &mut NoProgress).unwrap();
    assert_eq!(off.runtime.deselected.as_deref(), Some(&[GREENEYE_PART.to_string()][..]));
    let again = install::install(&dirs, &inst, &new, &script, &mut NoProgress).unwrap();
    assert!(!comps(&again).contains(&GREENEYE_PART), "an earlier opt-out stands");
    assert_eq!(again.runtime.deselected, off.runtime.deselected);
    assert!(!inst.path.join(GREENEYE_DLL).exists());
    // a list that names it turns it on again
    let on = install::install(&dirs, &inst, &new, &only(&["core", "emf", GREENEYE_PART, "sigdb-client"]), &mut NoProgress).unwrap();
    assert!(comps(&on).contains(&GREENEYE_PART) && on.runtime.deselected.as_deref() == Some(&[][..]));
}

/// `kilnctl --without greeneye` with no list: the update's own choice less GreenEye support, recorded as off.
#[test]
fn without_and_no_list_leaves_greeneye_out_of_the_automatic_choice() {
    let t = tmp("without");
    let (dirs, inst) = game(&t.0);
    let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &old, &InstallOptions::default(), &mut NoProgress).unwrap();
    let new = bundle::create(&stage(&t.0, "b", true), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let w = InstallOptions { without: vec![GREENEYE_PART.into()], ..Default::default() };
    let r = install::install(&dirs, &inst, &new, &w, &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "sigdb-client"]);
    assert_eq!(r.runtime.deselected.as_deref(), Some(&[GREENEYE_PART.to_string()][..]));
    assert!(!inst.path.join(GREENEYE_DLL).exists() && install::greeneye_off(&inst.path));
    // a part the bundle lacks, or one for the other side, is refused (nothing installed)
    let m = bundle::verify(&new, &mut NoProgress).unwrap();
    for bad in ["nope", "sigdb-server"] {
        let e = install::resolve_choice(&m, RunSide::Client, None, None, &[bad.into()]).unwrap_err();
        assert_eq!(e.code, ErrorCode::InvalidArgument, "{bad}");
    }
    // `without` on a bundle from before the split (core brings it): refused, not silently ignored
    let mo = bundle::verify(&old, &mut NoProgress).unwrap();
    assert!(install::resolve_choice(&mo, RunSide::Client, None, None, &[GREENEYE_PART.into()]).is_err());
}

/// A player who deletes kiln-greeneye.dll by hand after every update (or whose antivirus did): the update to the split
/// bundle puts it back as the greeneye part (it was never turned off) and Runtime can then leave it out for good; or,
/// with the part left out, the update leaves the folder without it and fails nowhere on the file that is gone.
#[test]
fn a_dll_deleted_by_hand_before_the_update() {
    for leave_out in [false, true] {
        let t = tmp(if leave_out { "deleted-off" } else { "deleted" });
        let (dirs, inst) = game(&t.0);
        let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        install::install(&dirs, &inst, &old, &InstallOptions::default(), &mut NoProgress).unwrap();
        std::fs::remove_file(inst.path.join(GREENEYE_DLL)).unwrap();
        assert_eq!(install::status(&dirs, &inst).unwrap().missing_files, [GREENEYE_DLL]);
        assert!(!install::greeneye_off(&inst.path), "core still lists it: a missing file, not turned off");
        let new = bundle::create(&stage(&t.0, "b", true), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
        let o = if leave_out { InstallOptions { without: vec![GREENEYE_PART.into()], ..Default::default() } } else { InstallOptions::default() };
        let r = install::install(&dirs, &inst, &new, &o, &mut NoProgress).unwrap();
        assert_eq!(comps(&r).contains(&GREENEYE_PART), !leave_out);
        assert_eq!(inst.path.join(GREENEYE_DLL).is_file(), !leave_out);
        assert_eq!(install::greeneye_off(&inst.path), leave_out);
        let st = install::status(&dirs, &inst).unwrap();
        assert!(st.modified.is_empty() && st.missing_files.is_empty() && st.missing_parts.is_empty(), "{st:?}");
        assert_eq!(r.files.iter().filter(|f| f.path == GREENEYE_DLL).count(), usize::from(!leave_out), "listed once, by one part");
    }
}
