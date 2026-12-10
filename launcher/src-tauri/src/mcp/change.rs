//! The change tools: each calls the function its button's Tauri command calls (the `_to` form, whose events reach the
//! launcher's window as the button's do), behind the same gate; long jobs answer with a launcher task's id
//! (`task_get`). Every call is a line in launcher.log ([`super::tools::call`]). What needs the player's yes in the
//! launcher asks there first ([`Ctx::ask_player`]): mods from a folder or file Kiln has no record of building here
//! (`library_add`), and a server-mod change that needs the player's consent (`replace_by_hand`, `changes_characters`,
//! `skill_costs`: the agent's word alone never gives it). Servers: this PC's only.

use super::confirm::Question;
use super::read::local_server;
use super::tools::{Ctx, Kind, ToolDef, boolean, int, obj, opt_bool, opt_str, st, str_arg, task, to_value};
use crate::commands::{library, profile, server};
use kiln_manage::library::{LibraryEntry, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::server::manage::ModTarget;
use kiln_manage::Error;
use serde_json::{Value, json};
use std::path::{Path, PathBuf};
use std::sync::Arc;

fn change(name: &'static str, title: &'static str, description: &'static str, schema: Value, gate: &'static str, run: super::tools::Run) -> ToolDef {
    ToolDef { name, title, description, schema, kind: Kind::Change, open_world: false, gate, run, question: None }
}

fn server_only() -> Value {
    obj(json!({"server_id": st("A server's id on this PC (servers_list).")}), &["server_id"])
}

/// A list of mods by Library id.
pub(super) fn mod_list(desc: &str, extra: Value) -> Value {
    let mut props = json!({
        "id": st("The mod's id (mods_list)."),
        "kind": st("Its kind, when two kinds share the id (kiln, native, plugin ...)."),
        "version": st("A version the Library has (default: its newest)."),
    });
    if let (Some(p), Some(e)) = (props.as_object_mut(), extra.as_object()) {
        p.extend(e.clone());
    }
    json!({"type": "array", "description": desc, "minItems": 1, "maxItems": 200, "items": obj(props, &["id"])})
}

fn targets_list(desc: &str) -> Value {
    json!({"type": "array", "description": desc, "maxItems": 200, "items": obj(json!({
        "folder": st("The mod's folder or package name on the server (server_mods)."),
        "kind": st("Its kind (server_mods), when two kinds share the folder name."),
    }), &["folder"])})
}

pub fn tools() -> Vec<ToolDef> {
    vec![
        change("library_add", "Add mods (Library and profile)",
            "Adds mod folders, zips or .kiln files on this PC to the Library and the game's active profile, as dropping them on the launcher \
             does (a first-time player gets \"My mods\"). Kiln keeps no record of which of these were built on this PC, so the launcher \
             asks the player first, every time. A .kilnpack is a pack: package_install. A task (task_get).",
            obj(json!({
                "game_id": st("The game (status): its active profile gets the mods."),
                "paths": {"type": "array", "description": "Absolute paths of mod folders, zips or .kiln files.", "minItems": 1, "maxItems": 50,
                          "items": {"type": "string", "maxLength": 1024}},
            }), &["game_id", "paths"]), "library_add", |c, a| Box::pin(library_add(c, a))),
        change("profile_set_mods", "Change a profile's mods",
            "Changes a profile's mods as its page's Save does: each entry switches a mod on or off, picks another Library version, adds a \
             Library mod at the end of its list, or takes it out (remove: true). Mods not named stay as they are. An active profile's \
             game gets the change.",
            obj(json!({
                "profile_id": st("The profile (profiles_list)."),
                "mods": mod_list("What changes.", json!({
                    "enabled": boolean("On (default true for a mod added)."),
                    "remove": boolean("Take it out of the profile (it stays in the Library)."),
                })),
            }), &["profile_id", "mods"]), "profile_save", |c, a| Box::pin(profile_set_mods(c, a))),
        change("profile_activate", "Make a profile the game's",
            "Makes a profile the game's active one, as the profile page's Activate: the game's profile.json and mods folder follow \
             (saves are backed up first when the mod set changes). Refused while the game runs.",
            obj(json!({"profile_id": st("The profile (profiles_list)."), "game_id": st("The game (status).")}), &["profile_id", "game_id"]),
            "profile_activate", |c, a| Box::pin(profile_activate(c, a))),
        {
            let mut t = change("server_create", "Create a server",
                "Makes a new dedicated server on this PC, as the new-server wizard: its folder, then the server's files from Steam (SteamCMD \
                 downloads them; it may take a while). Kiln is not installed by this; it does not start. A task (task_get).",
                obj(json!({
                    "name": st("The server's name (1 to 64 characters)."),
                    "dir": st("An absolute path for its folder (empty or new)."),
                    "port": int("Its game port (default 15636; the query port is the next one).", 1024, 65534),
                    "id": st("Its id (default: from the name, as the wizard makes it)."),
                }), &["name", "dir"]), "server_create", |c, a| Box::pin(server_create(c, a)));
            t.open_world = true;
            t
        },
        change("server_start", "Start a server", "Starts a server on this PC, as its Start button. A task (task_get).",
            server_only(), "server_start", |c, a| Box::pin(server_run(c, a, server::ServerRun::Start))),
        change("server_stop", "Stop a server", "Stops a server on this PC (it saves first), as its Stop button. A task (task_get).",
            server_only(), "server_stop", |c, a| Box::pin(server_run(c, a, server::ServerRun::Stop))),
        change("server_restart", "Restart a server", "Stops and starts a server on this PC, as its Restart button. A task (task_get).",
            server_only(), "server_restart", |c, a| Box::pin(server_run(c, a, server::ServerRun::Restart))),
        {
            let mut t = change("server_update", "Update a server's game files",
                "Updates a stopped server's game files with SteamCMD, as its Update button (a server Steam runs updates itself). A task (task_get).",
                server_only(), "server_update", |c, a| Box::pin(server_update(c, a)));
            t.open_world = true;
            t
        },
        change("server_mods_add", "Add mods to a server",
            "Puts Library mods on a server on this PC, as its Mods page's Add from library; mods already there are updated to the version \
             given. replace_by_hand and changes_characters need the player's yes: the launcher asks them. A task (task_get).",
            obj(json!({
                "server_id": st("The server (servers_list)."),
                "mods": mod_list("The mods.", json!({})),
                "replace_by_hand": boolean("Replace copies someone put on the server by hand (they go into the launcher's backups). The player is asked."),
                "changes_characters": boolean("Add mods that change characters when players join. The player is asked."),
            }), &["server_id", "mods"]), "server_mods_add", |c, a| Box::pin(server_mods_add(c, a))),
        change("server_mods_sync", "Make a server's mods exactly these",
            "Makes a server's mods exactly this list, as a pack's server step: missing ones added, other versions replaced, the rest taken off \
             (into the launcher's backups; Undo on the server's Mods page). keep: mods put there by hand that stay. skill_costs, \
             changes_characters and replace_by_hand need the player's yes: the launcher asks them. A task (task_get).",
            obj(json!({
                "server_id": st("The server (servers_list)."),
                "mods": json!({"type": "array", "description": "The mods the server has afterwards (may be empty).", "maxItems": 200,
                               "items": mod_list("", json!({}))["items"].clone()}),
                "keep": targets_list("Mods put on the server by hand that stay (server_mods)."),
                "skill_costs": boolean("Take off mods that change skill costs (players' talent trees may be reset). The player is asked."),
                "changes_characters": boolean("Add mods that change characters when players join. The player is asked."),
                "replace_by_hand": boolean("Replace copies someone put on the server by hand. The player is asked."),
            }), &["server_id", "mods"]), "server_mods_sync", |c, a| Box::pin(server_mods_sync(c, a))),
        change("server_backup_create", "Back up a server's world",
            "Backs up a server's world (its savegame folder), as its Backups page's Back up now. A task (task_get).",
            server_only(), "server_backup_create", |c, a| Box::pin(server_backup_create(c, a))),
    ]
}

// ---------------------------------------------------------------- shared

/// A kind by its name (`kiln`, `native` ...).
pub(super) fn kind_of(s: &str) -> Result<ModKind, Error> {
    serde_json::from_value(Value::String(s.to_ascii_lowercase()))
        .map_err(|_| Error::invalid(format!("\"{s}\" is no mod kind (kiln, native, plugin, emf, eml, xhl, shroudforge, set, greeneye ...).")))
}

/// The Library's entry of `id` (of `kind`).
pub(super) fn entry_of(entries: &[LibraryEntry], id: &str, kind: Option<ModKind>) -> Result<LibraryEntry, Error> {
    let found: Vec<&LibraryEntry> = entries.iter().filter(|e| e.id == id && kind.is_none_or(|k| e.kind == k) && !e.versions.is_empty()).collect();
    match found.as_slice() {
        [one] => Ok((*one).clone()),
        [] => Err(Error::not_found(format!("The Library has no mod {id}{}: mods_list lists it, library_add or package_install adds one.",
            kind.map(|k| format!(" of kind {}", k.as_str())).unwrap_or_default()))),
        many => Err(Error::invalid(format!("Several kinds have a mod {id} ({}): give \"kind\".",
            many.iter().map(|e| e.kind.as_str()).collect::<Vec<_>>().join(", ")))),
    }
}

/// A Library version of `id`: `version`, else the newest (the Library's own order).
pub(super) fn library_ref(entries: &[LibraryEntry], id: &str, kind: Option<ModKind>, version: Option<&str>) -> Result<LibraryRef, Error> {
    let e = entry_of(entries, id, kind)?;
    let v = match version {
        Some(want) => e.versions.iter().find(|v| v.version == want).ok_or_else(|| Error::not_found(format!(
            "The Library has no {id} {want} (it has {}).", e.versions.iter().map(|v| v.version.as_str()).collect::<Vec<_>>().join(", "))))?,
        None => &e.versions[0],
    };
    Ok(LibraryRef { kind: e.kind, id: e.id.clone(), version: v.version.clone(), hash: v.hash.clone() })
}

/// The array argument `name` (may be required to hold something).
pub(super) fn array<'a>(a: &'a Value, name: &str, required: bool) -> Result<&'a [Value], Error> {
    match a.get(name) {
        None | Some(Value::Null) if !required => Ok(&[]),
        Some(Value::Array(v)) if !required || !v.is_empty() => Ok(v.as_slice()),
        _ => Err(Error::invalid(format!("\"{name}\" must be a list{}.", if required { " with at least one item" } else { "" }))),
    }
}

/// `{id, kind?, version?}` items as Library versions.
pub(super) async fn library_refs(items: &[Value]) -> Result<Vec<LibraryRef>, Error> {
    let entries = library::library_list(None).await?;
    items.iter().map(|m| {
        let kind = opt_str(m, "kind")?.map(|k| kind_of(&k)).transpose()?;
        library_ref(&entries, &str_arg(m, "id")?, kind, opt_str(m, "version")?.as_deref())
    }).collect()
}

/// `{folder, kind?}` items.
pub(super) fn mod_targets(items: &[Value]) -> Result<Vec<ModTarget>, Error> {
    items.iter().map(|m| Ok(ModTarget { kind: opt_str(m, "kind")?.map(|k| kind_of(&k)).transpose()?, folder: str_arg(m, "folder")? })).collect()
}

fn names(refs: &[LibraryRef]) -> String {
    refs.iter().map(|r| format!("{} {}", r.id, r.version)).collect::<Vec<_>>().join(", ")
}

/// An absolute path to something that exists.
pub(super) fn existing_path(s: &str) -> Result<PathBuf, Error> {
    let p = PathBuf::from(s);
    if !p.is_absolute() {
        return Err(Error::invalid(format!("{s} is not an absolute path.")));
    }
    if !p.exists() {
        return Err(Error::not_found(format!("{s} is not there.")));
    }
    Ok(p)
}

/// A known game by id.
pub(super) async fn game(id: &str) -> Result<kiln_manage::game::GameInstall, Error> {
    let id = id.to_string();
    crate::state::blocking(move || crate::state::game(&id)).await
}

// ---------------------------------------------------------------- tools

async fn library_add(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let game_id = str_arg(&a, "game_id")?;
    let mut paths = Vec::new();
    for v in array(&a, "paths", true)? {
        let s = v.as_str().filter(|s| !s.trim().is_empty()).ok_or_else(|| Error::invalid("\"paths\" must be absolute paths."))?.trim().to_string();
        if Path::new(&s).extension().is_some_and(|e| e.eq_ignore_ascii_case(kiln_manage::modpack::pack::EXTENSION)) {
            return Err(Error::invalid(format!("{s} is a Crucible pack: package_install installs it.")));
        }
        let p = existing_path(&s)?;
        kiln_manage::quick::validate_import_path(&p)?;
        paths.push(s);
    }
    let g = game(&game_id).await?;
    // Kiln keeps no record of the folders, zips and .kiln files built on this PC: every one asks the player
    let mut q = Question::new("library_add", &[]).line("game", &[("path", &g.path.display().to_string())]);
    for p in &paths {
        q = q.line("from", &[("path", p)]);
    }
    ctx.ask_player("library_add", &q.line("notBuiltHere", &[])).await?;
    Ok(task(library::library_add_to(&ctx.sink(), game_id, paths).await?))
}

async fn profile_set_mods(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let mut p = profile::profile_get(str_arg(&a, "profile_id")?).await?;
    let entries = library::library_list(None).await?;
    for m in array(&a, "mods", true)? {
        let id = str_arg(m, "id")?;
        let kind = opt_str(m, "kind")?.map(|k| kind_of(&k)).transpose()?;
        let version = opt_str(m, "version")?;
        let enabled = opt_bool(m, "enabled")?;
        // the profile's own entry first (a mod the Library lost can still be switched off or taken out)
        let at: Vec<(ModKind, usize)> = ModKind::ALL.iter()
            .filter(|k| kind.is_none_or(|w| w == **k))
            .filter_map(|k| p.mods.list(*k).iter().position(|x| x.id == id).map(|i| (*k, i)))
            .collect();
        if at.len() > 1 {
            return Err(Error::invalid(format!("The profile has {id} of several kinds: give \"kind\".")));
        }
        if opt_bool(m, "remove")? == Some(true) {
            let (k, i) = at.first().copied().ok_or_else(|| Error::not_found(format!("The profile has no {id}.")))?;
            p.mods.list_mut(k).remove(i);
            continue;
        }
        match at.first().copied() {
            Some((k, i)) => {
                if let Some(v) = &version {
                    let r = library_ref(&entries, &id, Some(k), Some(v))?;
                    let x = &mut p.mods.list_mut(k)[i];
                    x.version = r.version;
                    x.hash = r.hash;
                }
                if let Some(on) = enabled {
                    p.mods.list_mut(k)[i].enabled = on;
                }
            }
            None => {
                let r = library_ref(&entries, &id, kind, version.as_deref())?;
                p.mods.list_mut(r.kind).push(kiln_manage::profile::ProfileMod { id: r.id, version: r.version, hash: r.hash, enabled: enabled.unwrap_or(true) });
            }
        }
    }
    to_value(profile::profile_save_to(&ctx.sink(), p).await?)
}

async fn profile_activate(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(profile::profile_activate_to(&ctx.sink(), str_arg(&a, "profile_id")?, str_arg(&a, "game_id")?).await?)
}

/// The wizard's id from a name (NewServerWizard.tsx idFromName): lower case, accents off, runs of anything else `-`,
/// at most 48 characters.
fn id_from_name(name: &str) -> String {
    let mut id = String::new();
    for c in name.to_lowercase().chars() {
        let c = deaccent(c);
        if c.is_ascii_lowercase() || c.is_ascii_digit() {
            id.push(c);
        } else if !id.ends_with('-') {
            id.push('-');
        }
    }
    let id: String = id.trim_matches('-').chars().take(48).collect();
    id.trim_end_matches('-').to_string()
}

fn deaccent(c: char) -> char {
    const FROM: &str = "àáâãäåèéêëìíîïòóôõöùúûüýÿñç";
    const TO: &str = "aaaaaaeeeeiiiiooooouuuuyync";
    FROM.chars().position(|f| f == c).and_then(|i| TO.chars().nth(i)).unwrap_or(c)
}

async fn server_create(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let name = str_arg(&a, "name")?;
    let id = match opt_str(&a, "id")? {
        Some(id) => id,
        None => {
            let id = id_from_name(&name);
            if id.is_empty() {
                return Err(Error::invalid("The name has no letter an id can use: give \"id\" (a-z, 0-9 and -)."));
            }
            id
        }
    };
    let port = match a.get("port") {
        None | Some(Value::Null) => 15636,
        Some(v) => v.as_u64().and_then(|n| u16::try_from(n).ok()).ok_or_else(|| Error::invalid("\"port\" must be a port number."))?,
    };
    let dir = PathBuf::from(str_arg(&a, "dir")?);
    let spec: kiln_manage::server::instance::ServerSpec = serde_json::from_value(json!({
        "id": id, "name": name, "dir": dir, "port": port, "policy": "ask",
    })).map_err(|e| Error::invalid(e.to_string()))?;
    Ok(task(server::server_create_to(&ctx.sink(), spec)))
}

async fn server_run(ctx: Arc<Ctx>, a: Value, what: server::ServerRun) -> Result<Value, Error> {
    let id = local_server(str_arg(&a, "server_id")?).await?;
    Ok(task(server::server_run_to(&ctx.sink(), what, id)))
}

async fn server_update(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let id = local_server(str_arg(&a, "server_id")?).await?;
    Ok(task(server::server_update_to(&ctx.sink(), id)))
}

/// The server-mod consents the arguments ask for: the player says yes to them in the launcher, or nothing is done.
async fn consent(ctx: &Ctx, tool: &str, server_id: &str, a: &Value, mods: &[LibraryRef]) -> Result<(bool, bool, bool), Error> {
    let by_hand = opt_bool(a, "replace_by_hand")?.unwrap_or(false);
    let characters = opt_bool(a, "changes_characters")?.unwrap_or(false);
    let skills = opt_bool(a, "skill_costs")?.unwrap_or(false);
    if by_hand || characters || skills {
        let name = server::server_get(server_id.to_string()).await.map(|s| s.name).unwrap_or_else(|_| server_id.to_string());
        let mut q = Question::new("server_mods_consent", &[("server", &name)]);
        if !mods.is_empty() {
            q = q.line("mods", &[("names", &names(mods))]);
        }
        let q = q.line_if(characters, "changesCharacters", &[]).line_if(by_hand, "replaceByHand", &[]).line_if(skills, "skillCosts", &[]);
        ctx.ask_player(tool, &q).await?;
    }
    Ok((by_hand, characters, skills))
}

async fn server_mods_add(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let id = local_server(str_arg(&a, "server_id")?).await?;
    let mods = library_refs(array(&a, "mods", true)?).await?;
    let (replace_by_hand, changes_characters, _) = consent(&ctx, "server_mods_add", &id, &a, &mods).await?;
    let options = kiln_manage::server::add::AddOptions { replace_by_hand, changes_characters };
    Ok(task(server::server_mods_add_to(&ctx.sink(), id, mods, Some(options))))
}

async fn server_mods_sync(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let id = local_server(str_arg(&a, "server_id")?).await?;
    let mods = library_refs(array(&a, "mods", false)?).await?;
    let keep = mod_targets(array(&a, "keep", false)?)?;
    let (replace_by_hand, changes_characters, skill_costs) = consent(&ctx, "server_mods_sync", &id, &a, &mods).await?;
    let answers = kiln_manage::server::manage::ExactOptions { skill_costs, changes_characters, replace_by_hand, keep };
    Ok(task(server::server_mods_sync_to(&ctx.sink(), id, mods, Some(answers))))
}

async fn server_backup_create(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let id = local_server(str_arg(&a, "server_id")?).await?;
    Ok(task(server::server_backup_create_to(&ctx.sink(), id)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_server_id_from_a_name_is_the_wizards() {
        assert_eq!(id_from_name("Ember Isles 2"), "ember-isles-2");
        assert_eq!(id_from_name("  Café — Night  "), "cafe-night");
        assert_eq!(id_from_name("冰霜岛"), "");
        assert_eq!(id_from_name(&"a".repeat(60)).len(), 48);
    }
}
