//! Runtime parts that install Kiln mods (0.2.0-dev.32.37; JaceTheGrayOne's report on 32.36): the `admin` part
//! (Kiln.Admin, `kiln/mods/kiln-admin`) is a default on a server and optional on a game client
//! (`sides: ["server"]`, `optionalSides: ["client"]`); a client whose switched-on Kilnwarden needs `kiln-admin` gets
//! the part from Play (`InstallOptions::add`), the preview counts it (and the game folder's drop-ins) as a dependency's
//! provider, a hand copy of the part's folder says what it is, and a player's own mod in that folder is never
//! overwritten. Also the core's version in the load chain (`core_version`).
#![cfg(feature = "zip")]

use kiln_manage::bundle::{self, CreateOptions};
use kiln_manage::found::{self, FoundState};
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::install::{self, InstallOptions};
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::{ModKind, RunSide};
use kiln_manage::pe::build_test_dll;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::resolver::ModState;
use kiln_manage::task::NoProgress;
use kiln_manage::paths::DataDirs;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-rtparts-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}

fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

const ADMIN_MANIFEST: &str = r#"{ "id": "kiln-admin", "name": "Kiln Admin (file bridge + KAP/1)", "version": "0.2.0", "apiVersion": "0.2", "entryAssembly": "Kiln.Admin.dll", "side": "server" }"#;

/// A stage as tools/package/stage.sh writes it since 32.37: `admin` a default on the server, optional on a client.
/// `core_marker`: the core carries "KilnCore/1 <version>" (since 32.37).
fn stage(root: &Path, tag: &str, core_marker: bool) -> PathBuf {
    let s = root.join(format!("stage-{tag}"));
    put(&s, "kiln-runtime.json", br#"{
  "format": 1, "kiln": "0.2.0-dev.32.37", "abi": 2, "api": "0.2.0", "dotnet": "10.0.14",
  "components": {
    "core": { "sides": ["server", "client"], "default": true },
    "sigdb-server": { "sides": ["server"], "default": true, "requires": ["core"] },
    "sigdb-client": { "sides": ["client"], "default": true, "requires": ["core"] },
    "admin": { "sides": ["server"], "optionalSides": ["client"], "default": true, "requires": ["core"],
               "description": "Kiln.Admin" }
  },
  "builds": {},
  "config": ["kiln/kiln.json"]
}"#);
    let proxy = build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], b"KilnProxy/2 0.2.0-dev.32.37\0");
    put(&s, "core/dinput8.dll", &proxy);
    let core = if core_marker { b"MZ core KilnCore/1 0.2.0-dev.32.37\0".to_vec() } else { format!("MZ core {tag}").into_bytes() };
    put(&s, "core/kiln/kiln-core.dll", &core);
    put(&s, "core/kiln/kiln.json", b"{}\n");
    put(&s, "sigdb-client/kiln/sigdb/client.json", b"{\"symbols\":{}}");
    put(&s, "sigdb-server/kiln/sigdb/server.json", b"{\"symbols\":{}}");
    put(&s, "admin/kiln/mods/kiln-admin/kiln.mod.json", ADMIN_MANIFEST.as_bytes());
    put(&s, "admin/kiln/mods/kiln-admin/Kiln.Admin.dll", b"Kiln.Admin of this Kiln");
    s
}

fn game(root: &Path, kind: GameKind) -> GameInstall {
    let (dir, exe) = match kind {
        GameKind::Client => ("Enshrouded", "enshrouded.exe"),
        _ => ("EnshroudedServer", "enshrouded_server.exe"),
    };
    let g = root.join(dir);
    put(&g, exe, b"MZ fake game");
    GameInstall {
        id: format!("g-{dir}"), kind, path: g, exe: exe.into(),
        app_id: if kind == GameKind::Client { kiln_manage::CLIENT_APP_ID } else { kiln_manage::SERVER_APP_ID },
        library: None, platform: Platform::Proton, prefix: None, build_id: None, exe_sha256: None, steam_flavor: None,
        path_mode: PathMode::Copy, source: "manual".into(),
    }
}

/// A bundle imported into `<data>/runtime/` (where the preview and the found scan look for the installed one).
fn bundle_in(t: &Path, dirs: &DataDirs, core_marker: bool) -> PathBuf {
    let zip = bundle::create(&stage(t, "a", core_marker), &t.join("out"), &CreateOptions { source_date_epoch: 1_793_880_000, git: "aaaaaaa".into() }).unwrap();
    bundle::import(dirs, &zip).unwrap().file
}

fn kiln_mod(root: &Path, id: &str, side: &str, extra: &str) -> PathBuf {
    let d = root.join(format!("src/{id}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "{side}"{extra} }}"#).as_bytes());
    put(&d, "M.dll", id.as_bytes());
    d
}

fn profile_with(dirs: &DataDirs, mods: &[PathBuf]) -> profile::Profile {
    let r = library::import(dirs, mods, &mut NoProgress).unwrap();
    let mut p = profile::create(dirs, "Host", None).unwrap();
    p.mods.kiln = r.imported.iter().chain(&r.existing).filter(|x: &&LibraryRef| x.kind == ModKind::Kiln)
        .map(|x| ProfileMod { id: x.id.clone(), version: x.version.clone(), hash: x.hash.clone(), enabled: true }).collect();
    // Kiln drop-ins on (kiln/mods), as Jace's profile had them
    p.dropins = vec![ModKind::Kiln];
    p.dropins_engines = true;
    profile::save(dirs, &p).unwrap()
}

fn why(pre: &profile::ResolvePreview, id: &str) -> Option<(ModState, String)> {
    pre.kiln.rejected.iter().find(|x| x.id == id).map(|x| (x.state, x.reason.clone()))
}

const KILNWARDEN_DEPS: &str = r#", "dependencies": { "kiln": ">=0.2.0-dev", "kiln-admin": "*" }"#;

#[test]
fn admin_is_a_default_on_a_server_and_optional_on_a_client() {
    let t = tmp("sides");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let m = bundle::read(&b).unwrap();
    assert!(m.components["admin"].is_default_for(RunSide::Server));
    assert!(!m.components["admin"].is_default_for(RunSide::Client));
    assert!(m.components["admin"].is_for(RunSide::Client));
    // the launcher's view: offered on both sides, a default on the server only
    let part = bundle::list(&dirs).unwrap()[0].parts.iter().find(|p| p.name == "admin").cloned().unwrap();
    assert_eq!(part.sides, [RunSide::Server, RunSide::Client]);
    assert_eq!(part.default_sides, Some(vec![RunSide::Server]));
    let core = bundle::list(&dirs).unwrap()[0].parts.iter().find(|p| p.name == "core").cloned().unwrap();
    assert_eq!(core.default_sides, None);

    let client = game(&t.0, GameKind::Client);
    let r = install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(!r.runtime.components.contains(&"admin".to_string()), "{:?}", r.runtime.components);
    assert!(!client.path.join("kiln/mods/kiln-admin").exists());
    let st = install::status(&dirs, &client).unwrap();
    assert!(st.missing_parts.is_empty(), "optional is not missing: {:?}", st.missing_parts);
    assert!(r.runtime.deselected.as_deref().unwrap_or_default().is_empty(), "nor turned off");

    let server = game(&t.0, GameKind::Server);
    let r = install::install(&dirs, &server, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(r.runtime.components.contains(&"admin".to_string()));
    assert!(server.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll").is_file());

    // a client may pick it; the next update keeps it
    let r = install::install(&dirs, &client, &b, &InstallOptions { add: vec!["admin".into()], ..Default::default() }, &mut NoProgress).unwrap();
    assert!(r.runtime.components.contains(&"admin".to_string()));
    let r = install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(r.runtime.components.contains(&"admin".to_string()), "kept on update");
}

#[test]
fn optional_sides_must_not_repeat_its_sides() {
    let t = tmp("valid");
    let s = stage(&t.0, "v", true);
    let text = std::fs::read_to_string(s.join("kiln-runtime.json")).unwrap().replace(r#""sides": ["server"], "optionalSides": ["client"]"#,
        r#""sides": ["server"], "optionalSides": ["server"]"#);
    std::fs::write(s.join("kiln-runtime.json"), text).unwrap();
    let e = bundle::create(&s, &t.0.join("out"), &CreateOptions { source_date_epoch: 1_793_880_000, git: "bbbbbbb".into() }).unwrap_err();
    assert!(e.message.contains("component admin: optionalSides names server, which is one of its sides"), "{}", e.message);
}

/// A launcher, kilnctl or Kiln.Admin of 32.36 or older reads only `sides`: given the 32.37 runtime it must still see
/// the admin part as a server part, never a client default. The manifest as such a reader parses it (no
/// `optionalSides` field) says exactly that.
#[test]
fn an_older_reader_never_installs_admin_on_a_client() {
    let t = tmp("older");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let mut old = serde_json::to_value(bundle::read(&b).unwrap()).unwrap();
    assert_eq!(old["components"]["admin"]["optionalSides"], serde_json::json!(["client"]));
    let admin = old["components"]["admin"].as_object_mut().unwrap();
    assert_eq!(admin["sides"], serde_json::json!(["server"]), "the field older readers know names the server only");
    admin.remove("optionalSides");
    let m: bundle::RuntimeManifest = serde_json::from_value(old).unwrap();
    assert!(!m.components["admin"].is_for(RunSide::Client));
    assert!(install::select_components(&m, RunSide::Client, None).unwrap().iter().all(|c| c != "admin"));
    assert!(install::select_components(&m, RunSide::Server, None).unwrap().iter().any(|c| c == "admin"));
}

/// Jace's case: Kilnwarden on a game client that hosts its world. Without the admin part it said "Needs kiln-admin *";
/// now Play adds the part, the preview counts its Kiln.Admin, and Kilnwarden starts with the world.
#[test]
fn kilnwarden_on_a_client_host_gets_the_admin_part_from_play() {
    let t = tmp("kilnwarden");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let p = profile_with(&dirs, &[kiln_mod(&t.0, "kilnwarden", "server", KILNWARDEN_DEPS), kiln_mod(&t.0, "hud", "client", "")]);

    // without a game (kilnctl's unbound preview) nothing is known about the runtime: the dependency is missing
    let unbound = profile::resolve_preview(&dirs, &p, RunSide::Client).unwrap();
    assert!(why(&unbound, "kilnwarden").is_some_and(|w| w.1.contains("missing dependency kiln-admin")), "{:?}", why(&unbound, "kilnwarden"));
    assert!(unbound.runtime_parts.is_empty());

    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert_eq!(pre.runtime_parts, ["admin"]);
    assert_eq!(why(&pre, "kilnwarden"), Some((ModState::Skipped, profile::WITH_WORLD.to_string())));
    assert_eq!(pre.with_world, ["kilnwarden"], "the part's Kiln.Admin is no row of the preview");
    assert!(!pre.kiln.order.contains(&"kiln-admin".to_string()) && why(&pre, "kiln-admin").is_none());

    // Play installs it (InstallOptions::add); then the game has it and nothing is needed
    install::install(&dirs, &client, &b, &InstallOptions { add: pre.runtime_parts.clone(), ..Default::default() }, &mut NoProgress).unwrap();
    assert!(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll").is_file());
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert!(pre.runtime_parts.is_empty(), "{:?}", pre.runtime_parts);
    assert_eq!(pre.with_world, ["kilnwarden"], "the installed kiln/mods/kiln-admin provides it");

    // a server of the same profile has the part by default
    let server = game(&t.0, GameKind::Server);
    install::install(&dirs, &server, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Server, Some(&server.path)).unwrap();
    assert!(pre.runtime_parts.is_empty());
    assert_eq!(pre.kiln.order, ["kilnwarden"]);
}

#[test]
fn an_optional_dependency_brings_no_part() {
    let t = tmp("optional");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let p = profile_with(&dirs, &[kiln_mod(&t.0, "panel-addon", "server", r#", "dependencies": { "kiln-admin": { "version": "*", "optional": true } }"#)]);
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert!(pre.runtime_parts.is_empty());
    assert_eq!(pre.with_world, ["panel-addon"]);
}

/// The game folder's kiln/mods drop-ins load with the profile's mods (Kiln.Host Mods.BootCandidates), so they provide
/// dependencies in the preview too; with Kiln drop-ins off, or `.disabled`, they do not.
#[test]
fn a_game_folder_drop_in_provides_a_dependency() {
    let t = tmp("dropin");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let mut p = profile_with(&dirs, &[kiln_mod(&t.0, "fancy-hud", "client", r#", "dependencies": { "ui-lib": "^1" }"#)]);
    let missing = |p: &profile::Profile| {
        let pre = profile::resolve_preview_in(&dirs, p, RunSide::Client, Some(&client.path)).unwrap();
        (why(&pre, "fancy-hud"), pre.kiln.order.clone())
    };
    assert!(missing(&p).0.is_some_and(|w| w.1 == "missing dependency ui-lib ^1"));
    put(&client.path, "kiln/mods/ui-lib/kiln.mod.json",
        br#"{ "id": "ui-lib", "version": "1.2.0", "apiVersion": "0.2", "entryAssembly": "U.dll", "side": "both" }"#);
    let (w, order) = missing(&p);
    assert_eq!(w, None, "the drop-in provides it");
    assert_eq!(order, ["fancy-hud"], "the drop-in itself is no row");
    // a drop-in that is too old fails the range as it would in the game
    put(&client.path, "kiln/mods/ui-lib/kiln.mod.json",
        br#"{ "id": "ui-lib", "version": "0.9.0", "apiVersion": "0.2", "entryAssembly": "U.dll", "side": "both" }"#);
    assert!(missing(&p).0.is_some_and(|w| w.1 == "needs ui-lib ^1, found ui-lib 0.9.0"));
    put(&client.path, "kiln/mods/ui-lib/kiln.mod.json",
        br#"{ "id": "ui-lib", "version": "1.2.0", "apiVersion": "0.2", "entryAssembly": "U.dll", "side": "both" }"#);
    put(&client.path, "kiln/mods/ui-lib/.disabled", b"");
    assert!(missing(&p).0.is_some(), "switched off with .disabled");
    std::fs::remove_file(client.path.join("kiln/mods/ui-lib/.disabled")).unwrap();
    p.dropins = vec![];
    p.dropins_engines = true;
    assert!(missing(&p).0.is_some(), "Kiln drop-ins off");
}

/// A kiln/mods/kiln-admin put into a client by hand (Jace's, from a source-built install): the runtime's receipt
/// does not list it, so Repair leaves it, and the Library row says what it is. Adding the part replaces it with this
/// Kiln's and keeps the old copy in the install's backup.
#[test]
fn a_hand_copy_of_the_admin_part_is_named_and_replaced_when_the_part_comes() {
    let t = tmp("handcopy");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&client.path, "kiln/mods/kiln-admin/kiln.mod.json", ADMIN_MANIFEST.as_bytes());
    put(&client.path, "kiln/mods/kiln-admin/Kiln.Admin.dll", b"Kiln.Admin from 12/03");
    let p = profile_with(&dirs, &[kiln_mod(&t.0, "kilnwarden", "server", KILNWARDEN_DEPS)]);

    let scan = found::scan(&dirs, &client, &p);
    let row = scan.mods.iter().find(|m| m.path == "kiln/mods/kiln-admin").expect("the copy is listed");
    assert_eq!(row.state, FoundState::Loads, "it does load, with Kiln drop-ins on");
    assert_eq!(row.part_copy.as_deref(), Some("admin"));

    // Repair (the same bundle, the player's parts) leaves it alone: not the runtime's
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll")).unwrap(), b"Kiln.Admin from 12/03");

    // the preview still adds the part: Play replaces the copy with this Kiln's
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert_eq!(pre.runtime_parts, ["admin"]);
    assert_eq!(pre.with_world, ["kilnwarden"]);
    let (r, report) = install::install_report(&dirs, &client, &b, &InstallOptions { add: pre.runtime_parts.clone(), ..Default::default() }, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll")).unwrap(), b"Kiln.Admin of this Kiln");
    assert!(r.replaced.iter().any(|x| x.path == "kiln/mods/kiln-admin/Kiln.Admin.dll"), "{:?}", r.replaced);
    assert!(report.backup.is_some(), "the old copy is in the backup");
    let scan = found::scan(&dirs, &client, &p);
    assert!(scan.mods.iter().all(|m| m.part_copy.is_none()), "the part is the game's now");
}

/// 32.36's Runtime page showed `dinput8.dll` "Kiln proxy 0.2.0-dev.32.36" beside `kiln-core.dll` "Kiln 0.2.0-dev.32.32":
/// the core's line came from the last start's boot.json (32.32 had run last; the update had not been started yet).
/// The status now says the core file's own version.
#[test]
fn the_status_says_the_core_files_version() {
    let t = tmp("core");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    // a boot.json from an earlier Kiln is no part of it
    put(&client.path, "kiln/state/boot.json", br#"{"format":1,"kiln":"0.2.0-dev.32.32","pid":1,"written":"2026-12-01T00:00:00Z","side":"client"}"#);
    let st = install::status(&dirs, &client).unwrap();
    assert_eq!(st.proxy.as_ref().and_then(|p| p.version.as_deref()), Some("0.2.0-dev.32.37"));
    assert_eq!(st.core_version.as_deref(), Some("0.2.0-dev.32.37"));
    assert!(!install::versions_differ(&st));
    // an older core put back by hand: its own marker says so, and the two differ
    put(&client.path, install::CORE, b"MZ KilnCore/1 0.2.0-dev.32.32\0");
    let st = install::status(&dirs, &client).unwrap();
    assert_eq!(st.core_version.as_deref(), Some("0.2.0-dev.32.32"));
    assert!(install::versions_differ(&st));
    assert!(st.modified.contains(&install::CORE.to_string()), "Repair is offered");
}

#[test]
fn a_core_without_the_marker_is_the_receipts_while_unchanged() {
    let t = tmp("oldcore");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, false);
    let client = game(&t.0, GameKind::Client);
    let r = install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let st = install::status(&dirs, &client).unwrap();
    // the receipt's bundle version less its +build metadata, as the proxy's marker says it: no false alarm
    assert!(r.runtime.version.starts_with("0.2.0-dev.32.37+"), "{}", r.runtime.version);
    assert_eq!(st.core_version.as_deref(), Some("0.2.0-dev.32.37"));
    assert!(!install::versions_differ(&st), "a 32.36-style core without the marker is no mismatch");
    put(&client.path, install::CORE, b"MZ another core");
    assert_eq!(install::status(&dirs, &client).unwrap().core_version, None, "changed and unmarked: unknown");
    assert_eq!(kiln_manage::pe::core_version_bytes(b"..KilnCore/1 0.2.0-dev.32.37+20261211.abc\0.."), Some("0.2.0-dev.32.37+20261211.abc".into()));
    assert_eq!(kiln_manage::pe::core_version_bytes(b"KilnCore/1 \0"), None);
    assert_eq!(install::without_build("0.2.0-dev+20261106.0f0a3f6"), "0.2.0-dev");
}

/// A player's own mod that happens to live in `kiln/mods/kiln-admin` (another id) is never a "copy" of the part, and
/// adding the part refuses rather than overwrite it; nothing in the folder changes.
#[test]
fn a_players_own_mod_in_the_parts_folder_is_never_replaced() {
    let t = tmp("foreign");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let own = br#"{ "id": "my-admin-tools", "version": "3.0.0", "apiVersion": "0.2", "entryAssembly": "Kiln.Admin.dll", "side": "server" }"#;
    put(&client.path, "kiln/mods/kiln-admin/kiln.mod.json", own);
    put(&client.path, "kiln/mods/kiln-admin/Kiln.Admin.dll", b"the player's own");
    let p = profile_with(&dirs, &[kiln_mod(&t.0, "kilnwarden", "server", KILNWARDEN_DEPS)]);
    let scan = found::scan(&dirs, &client, &p);
    let row = scan.mods.iter().find(|m| m.path == "kiln/mods/kiln-admin").expect("listed");
    assert_eq!(row.part_copy, None, "another id: not a copy of the part");

    let e = install::install(&dirs, &client, &b, &InstallOptions { add: vec!["admin".into()], ..Default::default() }, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, kiln_manage::ErrorCode::Conflict);
    assert!(e.message.contains("kiln/mods/kiln-admin holds another mod (my-admin-tools)"), "{}", e.message);
    assert_eq!(std::fs::read(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll")).unwrap(), b"the player's own");
    assert_eq!(std::fs::read(client.path.join("kiln/mods/kiln-admin/kiln.mod.json")).unwrap(), own);
    assert!(!install::read_receipt(&client.path).unwrap().unwrap().runtime.components.contains(&"admin".to_string()));

    // files with no readable id are the player's too; an empty folder is not
    std::fs::remove_file(client.path.join("kiln/mods/kiln-admin/kiln.mod.json")).unwrap();
    let e = install::install(&dirs, &client, &b, &InstallOptions { add: vec!["admin".into()], ..Default::default() }, &mut NoProgress).unwrap_err();
    assert!(e.message.contains("holds files that are not Kiln's"), "{}", e.message);
    std::fs::remove_file(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll")).unwrap();
    install::install(&dirs, &client, &b, &InstallOptions { add: vec!["admin".into()], ..Default::default() }, &mut NoProgress).unwrap();
    assert!(client.path.join("kiln/mods/kiln-admin/Kiln.Admin.dll").is_file());
    // once the receipt owns it, updates and Repair go on as for any Kiln file
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
}

/// Most profiles have Kiln drop-ins off (the default). Kiln.Host still loads the runtime's own part mods, the folders
/// the receipt lists (Mods.DropinFolders), so the preview counts the installed part there too, the found scan does not
/// list it as a stray mod, and a player's other drop-ins stay off.
#[test]
fn the_installed_part_counts_with_kiln_drop_ins_off() {
    let t = tmp("dropinsoff");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let mut p = profile_with(&dirs, &[kiln_mod(&t.0, "kilnwarden", "server", KILNWARDEN_DEPS),
        kiln_mod(&t.0, "fancy-hud", "client", r#", "dependencies": { "ui-lib": "^1" }"#)]);
    p.dropins = vec![];
    put(&client.path, "kiln/mods/ui-lib/kiln.mod.json",
        br#"{ "id": "ui-lib", "version": "1.2.0", "apiVersion": "0.2", "entryAssembly": "U.dll", "side": "both" }"#);
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert_eq!(pre.runtime_parts, ["admin"], "Play adds it with drop-ins off too");
    assert!(why(&pre, "fancy-hud").is_some_and(|w| w.1 == "missing dependency ui-lib ^1"), "the player's drop-in stays off");

    install::install(&dirs, &client, &b, &InstallOptions { add: pre.runtime_parts.clone(), ..Default::default() }, &mut NoProgress).unwrap();
    assert_eq!(kiln_manage::runtime_parts::owned(&client.path).into_iter().collect::<Vec<_>>(), ["kiln-admin"]);
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap();
    assert!(pre.runtime_parts.is_empty(), "{:?}", pre.runtime_parts);
    assert_eq!(pre.with_world, ["kilnwarden"], "the receipt's kiln/mods/kiln-admin provides it with drop-ins off");
    let scan = found::scan(&dirs, &client, &p);
    assert!(scan.mods.iter().all(|m| m.path != "kiln/mods/kiln-admin"), "Kiln put it there: no found mod");
    assert!(scan.mods.iter().any(|m| m.path == "kiln/mods/ui-lib"));
}

/// A client whose server mods do not start with its world (kiln.json `mods.hosted: false`) runs no Kilnwarden, so
/// Play adds no part for it.
#[test]
fn no_part_when_server_mods_do_not_start_with_the_world() {
    let t = tmp("nohosted");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle_in(&t.0, &dirs, true);
    let client = game(&t.0, GameKind::Client);
    install::install(&dirs, &client, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let p = profile_with(&dirs, &[kiln_mod(&t.0, "kilnwarden", "server", KILNWARDEN_DEPS)]);
    assert_eq!(profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap().runtime_parts, ["admin"]);
    put(&client.path, "kiln/kiln.json", br#"{ "mods": { "hosted": false } }"#);
    assert!(profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&client.path)).unwrap().runtime_parts.is_empty());
}
