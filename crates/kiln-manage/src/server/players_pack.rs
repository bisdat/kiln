//! (0.2.0-dev.32.37, Pawz) A server's Crucible pack for its players: "grab the pack code, it installs all mods, join the
//! server, get all settings". Made from what the server runs, so nobody has to connect first to learn what it needs:
//! - the server's mods the launcher put there (each a Library entry: its `.kiln-source.json`), on ones only; a mod put
//!   there by hand has no Library entry and is left out (the plan says so); Kiln's own (Kiln.Admin, the receipt's files)
//!   never travel;
//! - the mods only players need that the server owner picked for it (client-only mods: a dedicated server never runs
//!   them, so they are not in its folder): kept per server in `<data>/servers/players-pack/<id>.json` by kind and id,
//!   each taken from the Library's newest version at every share;
//! - every settings file of the server's `kiln/config` that belongs to a mod of the pack, client configs included
//!   (copied there with the Configs page's "Use my settings"), as the pack's overrides: players get them as their
//!   defaults whether the server locks them or not; `<mod>-server.json` files and the lock rules
//!   (`locked-settings.json`) go to servers only. The build's allowlist, size limits and secret scan apply: a file they
//!   refuse is left out with the reason, never the whole pack;
//! - the server's game settings (`enshrouded_server.json` `gameSettings`, never its name, ports, groups or passwords);
//! - a pack layer the server runs (`pack.<id>`, a pack put on it earlier) as this pack's layer.
//!
//! [`source`] is that pack as an unsaved profile plus a build request; `crucible::share_server` builds and shares it.

use super::instance::ServerInstance;
use crate::library::LibraryRef;
use crate::manifest::{Clients, ModKind};
use crate::modpack::pack::{self, Env, Need, OverrideSpec, PartSide};
use crate::paths::DataDirs;
use crate::profile::{Profile, ProfileMod};
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

/// The id prefix of a pack's layer (`pack.<id>`).
const LAYER_PREFIX: &str = "pack.";
/// Kiln's own file of lock rules ([server-locked-settings.md]): it travels to servers only.
const LOCK_RULES: &str = "locked-settings.json";

/// A mod picked by kind and id (its version: the Library's newest at every share).
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModPick {
    pub kind: ModKind,
    pub id: String,
}

/// What the server owner set up for the players' pack beyond what the server runs.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Setup {
    /// Mods only players need (client-only mods), by kind and id.
    #[serde(default)]
    pub client_mods: Vec<ModPick>,
}

fn setup_path(dirs: &DataDirs, server_id: &str) -> Result<PathBuf> {
    super::instance::validate_name(server_id)?;
    Ok(dirs.root.join("servers").join("players-pack").join(format!("{server_id}.json")))
}

/// The server's setup (empty when it has none yet).
pub fn setup(dirs: &DataDirs, server_id: &str) -> Result<Setup> {
    Ok(crate::util::read_json(&setup_path(dirs, server_id)?)?.unwrap_or_default())
}

/// Sets the mods only players need. Each must be in the Library; a mod twice is kept once.
pub fn set_client_mods(dirs: &DataDirs, server_id: &str, mods: Vec<ModPick>) -> Result<Setup> {
    let lib = crate::library::list(dirs, None)?;
    let mut seen = BTreeSet::new();
    let mut out = Vec::new();
    for m in mods {
        if !lib.iter().any(|e| e.kind == m.kind && e.id == m.id && !e.versions.is_empty()) {
            return Err(Error::not_found(format!("{} {} is not in the Library", m.kind.as_str(), m.id)));
        }
        if m.id.starts_with(LAYER_PREFIX) || m.id.starts_with("local.") {
            return Err(Error::invalid(format!("{} is a pack's own data, not a mod to pick", m.id)));
        }
        if seen.insert((m.kind, m.id.clone())) {
            out.push(m);
        }
    }
    let s = Setup { client_mods: out };
    let path = setup_path(dirs, server_id)?;
    if let Some(d) = path.parent() {
        std::fs::create_dir_all(d).map_err(crate::util::io_at(d, "creating"))?;
    }
    crate::util::write_json_atomic(&path, &s)?;
    Ok(s)
}

/// One mod of the pack.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PackPart {
    pub kind: ModKind,
    pub id: String,
    pub version: String,
    /// The Library entry's kdh1 (with kind, id and version: its icon).
    pub hash: String,
    pub name: Option<String>,
    /// "server": a mod the server runs; "players": one the owner picked for players only.
    pub from: String,
    /// Where it is needed: "both", "players" (clients only) or "server" (servers only: players don't need it).
    pub needs: String,
}

/// A mod of the server (or a pick) the pack leaves out, and why: `by-hand` (put there by hand: no Library entry to
/// share), `not-in-library` (the Library lost its entry), `layer` (a second pack layer: a pack has one).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LeftOut {
    pub kind: ModKind,
    pub id: String,
    pub name: Option<String>,
    pub why: String,
}

/// A settings file of the server that the pack carries.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SettingsFile {
    /// Relative to `kiln/config`.
    pub path: String,
    #[serde(rename = "mod")]
    pub mod_id: Option<String>,
    pub side: PartSide,
}

/// A settings file the pack leaves out, and why (the build's message).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SettingsLeftOut {
    pub path: String,
    pub why: String,
}

/// What the players' pack of a server holds now: the page's list, nothing built.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Plan {
    pub name: String,
    pub mods: Vec<PackPart>,
    pub left_out: Vec<LeftOut>,
    pub settings: Vec<SettingsFile>,
    pub settings_left_out: Vec<SettingsLeftOut>,
    /// The server's game settings go with it.
    pub game_settings: bool,
    /// The pack layer the server runs (its id), carried as this pack's layer.
    pub layer: Option<String>,
    /// The server's setup (the picked client mods).
    pub setup: Setup,
}

/// The pack as an unsaved profile, its config folder and the build request (no version yet); the layer's folder is
/// removed when this is dropped.
pub struct Source {
    pub profile: Profile,
    pub config_dir: PathBuf,
    pub request: pack::BuildRequest,
    pub plan: Plan,
    /// The overrides' bytes as the build will capture them (path, side, sha256): what a share compares to see settings
    /// that changed since.
    pub captured: Vec<(String, PartSide, String)>,
    _layer: Option<crate::library::TempDir>,
}

fn profile_mod(r: &LibraryRef) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true }
}

fn library_there(dirs: &DataDirs, r: &LibraryRef) -> bool {
    crate::library::path_of(dirs, r).is_ok_and(|p| p.exists())
}

/// The mod id a settings file belongs to: its schema snapshot's, else the pack's mod whose id its name starts with
/// (`<id>.json`, `<id>-client.json`, `<id>-<name>.json`, `emf/<id>.ini`), the longest such id.
fn owner_of(info: &crate::config::ConfigFileInfo, ids: &BTreeSet<String>) -> Option<String> {
    if let Some(m) = &info.mod_id
        && ids.contains(m)
    {
        return Some(m.clone());
    }
    let stem = Path::new(&info.file).file_stem()?.to_string_lossy().into_owned();
    ids.iter().filter(|id| stem == **id || stem.starts_with(&format!("{id}-"))).max_by_key(|id| id.len()).cloned()
}

/// The players' pack of a local server ([module docs](self)).
pub fn source(dirs: &DataDirs, instance: &ServerInstance) -> Result<Source> {
    let server = instance.local_dir()?.to_path_buf();
    let lib = crate::library::list(dirs, None)?;
    let setup = setup(dirs, &instance.id)?;
    let mut mods = crate::profile::ProfileMods::default();
    let mut env: BTreeMap<String, Env> = BTreeMap::new();
    let mut parts = Vec::new();
    let mut left_out = Vec::new();
    let mut layer: Option<(String, PathBuf)> = None;
    let mut ids: BTreeSet<(ModKind, String)> = BTreeSet::new();
    for m in super::control::mods(instance)? {
        if !m.enabled {
            continue;
        }
        let kind = m.kind.unwrap_or(ModKind::Kiln);
        if let Some(rel) = &m.path
            && super::manage::kiln_owned(&server, kind, &m.id, &server.join(rel))?.is_some()
        {
            continue;
        }
        let Some(r) = m.source.clone() else {
            left_out.push(LeftOut { kind, id: m.id.clone(), name: m.name.clone(), why: "by-hand".into() });
            continue;
        };
        if !library_there(dirs, &r) {
            left_out.push(LeftOut { kind, id: m.id.clone(), name: m.name.clone(), why: "not-in-library".into() });
            continue;
        }
        if r.kind == ModKind::Kiln && r.id.starts_with(LAYER_PREFIX) {
            if layer.is_none() {
                layer = Some((r.id.clone(), crate::library::path_of(dirs, &r)?));
            } else {
                left_out.push(LeftOut { kind, id: m.id.clone(), name: m.name.clone(), why: "layer".into() });
            }
            continue;
        }
        if !ids.insert((r.kind, r.id.clone())) {
            continue;
        }
        // players need it unless the mod says they don't: clients none (a server-only mod such as Kilnwarden) or kiln (players
        // need Kiln, not the mod)
        let players = !matches!(m.clients, Some(Clients::None | Clients::Kiln));
        if !players {
            env.insert(r.id.clone(), Env { client: Need::Unsupported, server: Need::Required });
        }
        mods.list_mut(r.kind).push(profile_mod(&r));
        parts.push(PackPart { kind: r.kind, id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), name: m.name.clone().or_else(|| lib_name(&lib, r.kind, &r.id)),
            from: "server".into(), needs: if players { "both" } else { "server" }.into() });
    }
    for pick in &setup.client_mods {
        if ids.contains(&(pick.kind, pick.id.clone())) {
            continue;  // the server runs it: it is in the pack already
        }
        let Some(entry) = lib.iter().find(|e| e.kind == pick.kind && e.id == pick.id) else {
            left_out.push(LeftOut { kind: pick.kind, id: pick.id.clone(), name: None, why: "not-in-library".into() });
            continue;
        };
        // the newest version that is not a kept earlier one (kept versions come last)
        let Some(v) = entry.versions.iter().find(|v| v.kept.is_none()).or_else(|| entry.versions.first()) else {
            left_out.push(LeftOut { kind: pick.kind, id: pick.id.clone(), name: Some(entry.name.clone()), why: "not-in-library".into() });
            continue;
        };
        let r = LibraryRef { kind: pick.kind, id: pick.id.clone(), version: v.version.clone(), hash: v.hash.clone() };
        ids.insert((r.kind, r.id.clone()));
        env.insert(r.id.clone(), Env { client: Need::Required, server: Need::Unsupported });
        mods.list_mut(r.kind).push(profile_mod(&r));
        parts.push(PackPart { kind: r.kind, id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), name: Some(entry.name.clone()).filter(|n| !n.is_empty()),
            from: "players".into(), needs: "players".into() });
    }
    // the settings: every file of a mod of the pack, client configs too
    let config_dir = server.join("kiln").join("config");
    let mod_ids: BTreeSet<String> = ids.iter().map(|(_, id)| id.clone()).collect();
    let mut settings = Vec::new();
    let mut settings_left_out = Vec::new();
    let mut overrides = Vec::new();
    let mut captured = Vec::new();
    let mut total = 0u64;
    let files = if config_dir.is_dir() { crate::config::list(&config_dir)? } else { Vec::new() };
    for info in files {
        if info.modified.is_none() || !pack::override_path_ok(&info.file) {
            continue;  // a schema snapshot without its values file, native.json, .schema/ ...
        }
        let owner = owner_of(&info, &mod_ids);
        let side = if info.file == LOCK_RULES {
            PartSide::Server
        } else if owner.is_none() {
            settings_left_out.push(SettingsLeftOut { path: info.file.clone(), why: "not-in-pack".into() });
            continue;
        } else if Path::new(&info.file).file_stem().is_some_and(|s| s.to_string_lossy().ends_with("-server")) {
            PartSide::Server
        } else {
            PartSide::Both
        };
        let spec = OverrideSpec { path: info.file.clone(), side, keys: Vec::new() };
        let mut notes = Vec::new();
        match pack::capture(&config_dir, &spec, &mut notes) {
            Ok((_, bytes)) => {
                total += bytes.len() as u64;
                if total > pack::MAX_OVERRIDES {
                    total -= bytes.len() as u64;
                    settings_left_out.push(SettingsLeftOut { path: info.file.clone(), why: "full".into() });
                    continue;
                }
                captured.push((info.file.clone(), side, crate::hash::sha256_hex(&bytes)));
                settings.push(SettingsFile { path: info.file.clone(), mod_id: owner.or_else(|| info.mod_id.clone()), side });
                overrides.push(spec);
            }
            Err(e) => settings_left_out.push(SettingsLeftOut { path: info.file.clone(), why: e.message }),
        }
    }
    // the game settings
    let game = read_game_settings(&server);
    // the layer: its content without its manifest (the build writes one for this pack's id)
    let layer_dir = match &layer {
        Some((_, at)) => {
            let tmp = crate::library::TempDir::new(&dirs.root.join("crucible"), "server-layer")?;
            for e in std::fs::read_dir(at).map_err(crate::util::io_at(at, "reading"))?.flatten() {
                let name = e.file_name();
                if name == crate::hash::MOD_MANIFEST || name.to_string_lossy().starts_with('.') {
                    continue;
                }
                let to = tmp.path().join(&name);
                if e.file_type().is_ok_and(|t| t.is_dir()) {
                    crate::util::copy_tree(&e.path(), &to)?;
                } else {
                    std::fs::copy(e.path(), &to).map_err(crate::util::io_at(&e.path(), "copying"))?;
                }
            }
            Some(tmp)
        }
        None => None,
    };
    let name = format!("{} (server pack)", instance.name.trim());
    let profile: Profile = serde_json::from_value(serde_json::json!({
        "format": 1, "id": format!("server-{}", instance.id), "name": name, "created": "", "updated": "", "generation": 0,
        "mods": mods,
    }))?;
    let plan = Plan { name: name.clone(), mods: parts, left_out, settings, settings_left_out, game_settings: game.is_some(),
        layer: layer.as_ref().map(|(id, _)| id.clone()), setup };
    let request = pack::BuildRequest {
        profile: profile.id.clone(),
        name: Some(name),
        env,
        layer: layer_dir.as_ref().map(|d| d.path().to_path_buf()),
        overrides,
        server_settings: game,
        description: Some(format!("The mods and settings of the server {}.", instance.name.trim())),
        ..Default::default()
    };
    Ok(Source { profile, config_dir, request, plan, captured, _layer: layer_dir })
}

fn lib_name(lib: &[crate::library::LibraryEntry], kind: ModKind, id: &str) -> Option<String> {
    lib.iter().find(|e| e.kind == kind && e.id == id).map(|e| e.name.clone()).filter(|n| !n.is_empty() && n != id)
}

/// `{gameSettings: {...}}` of the server's settings file, when it has them.
fn read_game_settings(server: &Path) -> Option<serde_json::Value> {
    let text = std::fs::read_to_string(server.join(super::game::CONFIG)).ok()?;
    let v = crate::admin::parse_jsonc(&text).ok()?;
    let g = v.get("gameSettings").filter(|g| g.as_object().is_some_and(|o| !o.is_empty()))?;
    Some(serde_json::json!({ "gameSettings": g }))
}

/// The plan of a server's players' pack ([`source`] without keeping the layer copy).
pub fn plan(dirs: &DataDirs, instance: &ServerInstance) -> Result<Plan> {
    if instance.dir.is_none() {
        return Err(Error::new(ErrorCode::Unsupported, "only a server on this computer can make its players' pack here"));
    }
    Ok(source(dirs, instance)?.plan)
}
