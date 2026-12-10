//! Packages on this PC: `.kiln` mods and `.kilnpack` Crucible packs (package_inspect, package_install).
//!
//! Where a package was built decides who may say yes to its install (the owner's rule: a package not built on this PC
//! needs the player's click in the launcher; the agent's consent is enough for an own build):
//! - A `.kilnpack` is an own build when its bytes are those of a version Pack Studio kept
//!   (`<data>/studio/<id>/versions/*.kilnpack`: every Publish and Build there keeps one). Its install needs the agent's
//!   `consent: true` (pack_install's own gate); any other pack, including one saved with "Save as file" (which keeps no
//!   record), asks the player in the launcher, whatever the agent says. The install is pinned to the bytes checked
//!   (their SHA-256), so a file changed after the question is refused.
//! - A `.kiln` is built by Kiln.Sdk's KilnPack target, which keeps no record: every one asks the player. Its bytes are
//!   copied into the launcher's data folder before the question, and that copy is what gets installed.

use super::change::{existing_path, game};
use super::confirm::Question;
use super::tools::{Ctx, Kind, ToolDef, boolean, obj, opt_bool, opt_str, st, str_arg, task, to_value};
use crate::commands::{library, pack};
use kiln_manage::modpack::ModpackSource;
use kiln_manage::paths::DataDirs;
use kiln_manage::{Error, ErrorCode};
use serde_json::{Value, json};
use std::path::{Path, PathBuf};
use std::sync::Arc;

/// Where `.kiln` copies wait for their install (`<data>/state/mcp-packages/<random>/`); older than a day: removed.
const STAGING: &str = "mcp-packages";

pub fn tools() -> Vec<ToolDef> {
    vec![
        ToolDef {
            name: "package_inspect",
            title: "Look into a package",
            description: "What a .kiln mod or .kilnpack pack file on this PC holds (nothing installed): a pack's mods, those with code, what the \
                Library lacks, the instance it would update; a mod's id and version. builtHere: Pack Studio on this PC built it (only packs can \
                be); installAsks: package_install asks the player in the launcher.",
            schema: obj(json!({"path": st("The package file's absolute path.")}), &["path"]),
            // it only reads (the file, the Library, Pack Studio's kept versions), under the same path rules as
            // package_install: a reading tool (the owner's call, 12-10)
            kind: Kind::Read,
            open_world: false,
            gate: "pack_inspect",
            run: |c, a| Box::pin(package_inspect(c, a)),
            question: None,
        },
        ToolDef {
            name: "package_install",
            title: "Install a package",
            description: "Installs a .kilnpack pack (a profile of its own, as the launcher's Install pack) or a .kiln mod (the Library and \
                the game's active profile, as dropping it on the launcher) from a file on this PC. A package not built on this PC always asks \
                the player in the launcher, whatever the arguments say; a pack Pack Studio built here installs with consent: true (you confirm \
                the player asked for it). A task (task_get).",
            schema: obj(json!({
                "path": st("The package file's absolute path."),
                "game_id": st("A pack: also activate it for this game (saves backed up first). A .kiln mod: needed, its active profile gets the mod."),
                "consent": boolean("A pack built on this PC: true once the player asked for it (it runs mods with code)."),
                "name": st("A pack: the new profile's name (default the pack's)."),
                "activate": boolean("A pack with game_id: activate it (default true)."),
                "optional": {"type": "object", "description": "A pack: its optional mods on (true) or off (false) by id (default each mod's own).",
                             "additionalProperties": {"type": "boolean"}, "maxProperties": 200},
            }), &["path"]),
            kind: Kind::Change,
            open_world: false,
            gate: "pack_install",
            run: |c, a| Box::pin(package_install(c, a)),
            question: None,
        },
    ]
}

enum Package {
    Mod,
    Pack,
}

fn package_of(path: &Path) -> Result<Package, Error> {
    let ext = path.extension().map(|e| e.to_string_lossy().to_ascii_lowercase()).unwrap_or_default();
    // the file itself, not where a link points (the question names the path it shows)
    if !std::fs::symlink_metadata(path).is_ok_and(|m| m.is_file()) {
        return Err(Error::invalid(format!("{} is not a file (a link is not taken).", path.display())));
    }
    match ext.as_str() {
        e if e == kiln_manage::modpack::pack::EXTENSION => Ok(Package::Pack),
        e if e == kiln_manage::mod_package::EXTENSION => Ok(Package::Mod),
        _ => Err(Error::invalid(format!("{} is no package: these tools take a .kiln or .kilnpack file (library_add adds mod folders and zips).", path.display()))),
    }
}

fn dirs() -> Result<DataDirs, Error> {
    crate::state::dirs()
}

/// The file's SHA-256 and size.
async fn sha256(path: &Path) -> Result<(String, u64), Error> {
    let p = path.to_path_buf();
    crate::state::blocking(move || kiln_manage::hash::sha256_file(&p)).await
}

/// A version Pack Studio kept on this PC has exactly these bytes.
pub fn built_here(dirs: &DataDirs, sha: &str, size: u64) -> bool {
    let Ok(sources) = std::fs::read_dir(kiln_manage::modpack::studio::root(dirs)) else { return false };
    for s in sources.flatten() {
        let Ok(kept) = std::fs::read_dir(s.path().join(kiln_manage::modpack::studio::VERSIONS_DIR)) else { continue };
        for k in kept.flatten() {
            let p = k.path();
            let same_size = k.metadata().is_ok_and(|m| m.is_file() && m.len() == size);
            if same_size && kiln_manage::hash::sha256_file(&p).is_ok_and(|(h, _)| h.eq_ignore_ascii_case(sha)) {
                return true;
            }
        }
    }
    false
}

async fn own_build(sha: &str, size: u64) -> Result<bool, Error> {
    let sha = sha.to_string();
    crate::state::blocking(move || Ok(built_here(&dirs()?, &sha, size))).await
}

async fn package_inspect(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let path = existing_path(&str_arg(&a, "path")?)?;
    match package_of(&path)? {
        Package::Pack => {
            let (sha, size) = sha256(&path).await?;
            let own = own_build(&sha, size).await?;
            let preview = pack::pack_inspect(ModpackSource::Path { path, sha256: Some(sha) }).await?;
            Ok(json!({"kind": "pack", "builtHere": own, "installAsks": !own, "pack": to_value(preview)?}))
        }
        Package::Mod => {
            let p = path.clone();
            crate::state::blocking(move || kiln_manage::mod_package::validate(&p)).await?;
            let detected = library::library_detect(path.display().to_string()).await?;
            Ok(json!({"kind": "mod", "builtHere": false, "installAsks": true, "mod": to_value(detected)?}))
        }
    }
}

async fn package_install(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let shown = str_arg(&a, "path")?;
    let path = existing_path(&shown)?;
    let game_id = opt_str(&a, "game_id")?;
    match package_of(&path)? {
        Package::Pack => install_pack(ctx, a, path, game_id).await,
        Package::Mod => install_mod(ctx, path, game_id).await,
    }
}

async fn install_pack(ctx: Arc<Ctx>, a: Value, path: PathBuf, game_id: Option<String>) -> Result<Value, Error> {
    let (sha, size) = sha256(&path).await?;
    let own = own_build(&sha, size).await?;
    // what the question names, and a pack that is no pack refused before anyone is asked
    let preview = pack::pack_inspect(ModpackSource::Path { path: path.clone(), sha256: Some(sha.clone()) }).await?;
    if own {
        if opt_bool(&a, "consent")? != Some(true) {
            return Err(Error::new(ErrorCode::ConsentRequired,
                "This pack holds mods, with code, that run in the game: call package_install again with \"consent\": true once the player asked for it."));
        }
    } else {
        let mut q = Question::new("package_install_pack", &[("name", &preview.index.name), ("version", &preview.index.version)])
            .line("from", &[("path", &path.display().to_string())])
            .line("notBuiltHere", &[]);
        if !preview.code.is_empty() {
            q = q.line("code", &[("names", &preview.code.join(", "))]);
        }
        if let Some(g) = &game_id {
            q = q.line("game", &[("path", &game(g).await?.path.display().to_string())]);
        }
        ctx.ask_player("package_install", &q).await?;
    }
    let optional = match a.get("optional") {
        None | Some(Value::Null) => Default::default(),
        Some(v) => serde_json::from_value(v.clone()).map_err(|_| Error::invalid("\"optional\" must map mod ids to true or false."))?,
    };
    let request = kiln_manage::modpack::pack::InstallRequest {
        // the bytes checked and shown: a file changed since is refused (HashMismatch)
        source: ModpackSource::Path { path, sha256: Some(sha) },
        consent: true,
        allow_http: false,
        name: opt_str(&a, "name")?,
        optional,
        activate: opt_bool(&a, "activate")?,
    };
    Ok(task(pack::pack_install_to(&ctx.sink(), game_id, request).await?))
}

async fn install_mod(ctx: Arc<Ctx>, path: PathBuf, game_id: Option<String>) -> Result<Value, Error> {
    let game_id = game_id.ok_or_else(|| Error::invalid("\"game_id\" is needed for a .kiln mod: the game's active profile gets it (status lists the games)."))?;
    let g = game(&game_id).await?;
    // the bytes the player says yes to are the ones installed: a copy in the data folder
    let src = path.clone();
    let staged = crate::state::blocking(move || stage(&dirs()?, &src)).await?;
    let q = Question::new("package_install_mod", &[("file", &path.file_name().map(|f| f.to_string_lossy().into_owned()).unwrap_or_default())])
        .line("from", &[("path", &path.display().to_string())])
        .line("notBuiltHere", &[])
        .line("game", &[("path", &g.path.display().to_string())]);
    if let Err(e) = ctx.ask_player("package_install", &q).await {
        let _ = std::fs::remove_dir_all(staged.parent().unwrap_or(&staged));
        return Err(e);
    }
    Ok(task(library::library_add_to(&ctx.sink(), game_id, vec![staged.display().to_string()]).await?))
}

/// Copies a .kiln into `<data>/state/mcp-packages/<random>/` (checked as a package there); copies older than a day go.
fn stage(dirs: &DataDirs, src: &Path) -> Result<PathBuf, Error> {
    let root = dirs.root.join("state").join(STAGING);
    for e in std::fs::read_dir(&root).into_iter().flatten().flatten() {
        let old = e.metadata().and_then(|m| m.modified()).ok().and_then(|t| t.elapsed().ok()).is_some_and(|d| d.as_secs() > 86_400);
        if old {
            let _ = std::fs::remove_dir_all(e.path());
        }
    }
    let dir = root.join(kiln_manage::hash::hex(&kiln_manage::util::random_bytes::<8>()?));
    std::fs::create_dir_all(&dir).map_err(kiln_manage::util::io_at(&dir, "creating"))?;
    let name = src.file_name().ok_or_else(|| Error::invalid("The package has no file name."))?;
    let to = dir.join(name);
    std::fs::copy(src, &to).map_err(kiln_manage::util::io_at(src, "copying"))?;
    if let Err(e) = kiln_manage::mod_package::validate(&to) {
        let _ = std::fs::remove_dir_all(&dir);
        return Err(e);
    }
    Ok(to)
}
