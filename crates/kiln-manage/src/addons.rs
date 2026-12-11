//! Add-ons: files made for another mod's own folder in the game, with no mod of their own (docs/kiln/universal-loader.md
//! "Add-ons for another mod").
//!
//! "HD Map and Mini Map - The Worst Addon" (Nexus 515) ships only `greeneye/unlock-map-markers/hdworld.pak` and
//! `hdzones.bin`: the player copies them into The Worst Map Mod's folder, where that mod reads them. Engines that key
//! their mods by folder (Greeneye's `greeneye/<id>/`, Flame's `mods/<id>/`, Enshrouded ModLoader's
//! `Mods/EnshroudedModLoader/<id>/`) make such add-ons possible.
//!
//! - Detection ([`detect`]): a folder in an archive or a dropped folder whose parent is one of those engine folders, with
//!   no manifest, code or Lua anywhere in it ([`crate::library::DetectKind::Addon`]).
//! - Import ([`import`]): the mod it is for must be in the Library (same kind, its Library id or its manifest's id is the
//!   folder name). The add-on then becomes a Library entry of its own, of that mod's kind, whose import record names the
//!   mod ([`AddonFor`]). It is switched on and off and removed in a profile like any mod. Without the mod the import
//!   says which mod to install first (with its Nexus page when Kiln knows it).
//! - Activation (engine_mods::place_run_folder): the profile's enabled add-ons go into the copy Kiln places for their
//!   mod in `<game>/<engine folder>/<id>/`, as part of that copy: its receipt lists their files and the add-ons
//!   ([`AddonMark`]). The engine plugin never sees an add-on (profile::render leaves it out of profile.json). Switching an
//!   add-on off or removing it places the mod again without it, so the copy is exactly the mod's own files again (the
//!   files the mod wrote there stay, as always).

use crate::error::{Error, ErrorCode, Result};
use crate::library::{DetectKind, Detected, ImportRecord, ImportReport, ImportSource, LibraryRef, Skipped};
use crate::manifest::ModKind;
use crate::paths::DataDirs;
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// What an add-on is for ([`ImportRecord::addon_for`]).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AddonFor {
    /// The Library id of the mod it adds to (an entry of the same kind as the add-on).
    pub id: String,
    /// That mod's name when the add-on was imported.
    pub name: String,
    /// Where its files go, relative to the game: Kiln's copy of that mod (`greeneye/unlock-map-markers`).
    pub folder: String,
}

/// An add-on placed with its mod, in the copy's receipt (engine_mods `Placement::addons`): which Library entry.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AddonMark {
    pub id: String,
    pub version: String,
    pub hash: String,
}

/// The kinds whose mods can have add-ons: those Kiln always runs from its copy in their engine's folder of the game
/// ([`crate::engine_mods::run_folder`]: Greeneye, Flame, Enshrouded ModLoader).
pub fn kinds() -> impl Iterator<Item = ModKind> {
    ModKind::ALL.into_iter().filter(|k| crate::engine_mods::run_folder(*k).is_some())
}

/// Mods Kiln knows add-ons are made for: kind, folder name, name, where to get it.
const KNOWN: [(ModKind, &str, &str, &str); 1] =
    [(ModKind::Greeneye, "unlock-map-markers", "The Worst Map Mod", "https://www.nexusmods.com/enshrouded/mods/220")];

/// The name of the folder an engine keeps its mods in (the last part of its run folder): `greeneye`, `mods`,
/// `EnshroudedModLoader`.
fn folder_name(kind: ModKind) -> Option<&'static str> {
    crate::engine_mods::run_folder(kind).and_then(|f| f.rsplit('/').next())
}

/// The kinds whose engine folder is called `parent` (`mods` is Flame's; Kiln's, EMF's and SET's `mods` folders are no
/// such folder: `grandparent` says whose it is). A pack's or modpack's mods (`mods/<kind>/<id>/`, imported exactly) are
/// in a folder named after their kind.
fn kinds_of_parent(parent: &str, grandparent: Option<&str>) -> Vec<ModKind> {
    if crate::library::importing_exact() && let Some(k) = kinds().find(|k| k.as_str().eq_ignore_ascii_case(parent)) {
        return vec![k];
    }
    if parent.eq_ignore_ascii_case("mods")
        && grandparent.is_some_and(|g| ["kiln", "emf", "shrouded_engine_tweaks", "ember"].iter().any(|x| g.eq_ignore_ascii_case(x)))
    {
        return Vec::new();
    }
    kinds().filter(|k| folder_name(*k).is_some_and(|f| f.eq_ignore_ascii_case(parent))).collect()
}

/// The mod's id in an add-on's own Library id (`unlock-map-markers-addon-1a2b3c`: [`addon_id`]).
fn mod_of_addon_id(id: &str) -> Option<&str> {
    let (base, h) = id.rsplit_once("-addon-")?;
    (h.len() == 6 && h.bytes().all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase()) && !base.is_empty()).then_some(base)
}

/// Files that make a folder a mod (of some engine) or code: never part of an add-on.
fn is_mod_or_code(rel: &str) -> bool {
    let low = rel.to_ascii_lowercase();
    let name = low.rsplit('/').next().unwrap_or(&low);
    let ext = name.rsplit_once('.').map(|(_, x)| x).unwrap_or("");
    matches!(name, "mod.json" | "kiln.mod.json" | "native.json" | "flame.json" | "shroudtopia.json" | "pack.toml" | "init.lua"
        | "extended.mod.json" | "native-plugin.ini" | "kiln-modpack.json" | crate::engine_mods::MARKER)
        || name.ends_with(".dll.mod")
        || matches!(ext, "dll" | "exe" | "asi" | "lua" | "luac" | "luau" | "kiln" | "zip" | "7z" | "rar")
}

/// The files of `dir` relative to it (`/`), or None when something in it is not a plain file or folder, it is too deep
/// or too big a tree for an add-on.
fn files_of(dir: &Path) -> Option<Vec<String>> {
    fn walk(root: &Path, dir: &Path, depth: usize, out: &mut Vec<String>) -> Option<()> {
        if depth > 16 || out.len() > 4096 { return None; }
        for e in std::fs::read_dir(dir).ok()? {
            let e = e.ok()?;
            let meta = std::fs::symlink_metadata(e.path()).ok()?;
            if crate::quick::import_is_link(&meta) { return None; }
            if meta.is_dir() {
                walk(root, &e.path(), depth + 1, out)?;
            } else if meta.is_file() {
                out.push(e.path().strip_prefix(root).ok()?.to_string_lossy().replace('\\', "/"));
            } else {
                return None;
            }
        }
        Some(())
    }
    let mut out = Vec::new();
    walk(dir, dir, 0, &mut out)?;
    out.sort();
    Some(out)
}

/// `dir` is an add-on: it sits in an engine's mod folder (`greeneye/<id>/`, `mods/<id>/`
/// ...), its name is a folder name Windows can hold, and it holds files and no manifest, code, Lua or archive anywhere,
/// and not only documents. Its `id` is the folder name: the mod it adds to.
pub(crate) fn detect(dir: &Path) -> Option<Detected> {
    let name = dir.file_name()?.to_str()?;
    let parent = dir.parent()?;
    let parent_name = parent.file_name()?.to_str()?;
    let grandparent = parent.parent().and_then(Path::file_name).and_then(|n| n.to_str());
    let kinds = kinds_of_parent(parent_name, grandparent);
    if kinds.is_empty() || !crate::engine_mods::is_game_folder_name(name) { return None; }
    let files = files_of(dir)?;
    // documents and logs alone are no add-on: a mod that ran from elsewhere writes its logs and notice into its folder
    let data = |f: &String| { let name = f.rsplit('/').next().unwrap_or(f); !crate::library::is_docs_file(name) && !name.to_ascii_lowercase().ends_with(".log") };
    if files.iter().any(|f| is_mod_or_code(f)) || !files.iter().any(data) {
        return None;
    }
    let shown = kinds.iter().map(|k| k.label()).collect::<Vec<_>>().join(" or ");
    Some(Detected {
        kind: DetectKind::Addon,
        path: dir.display().to_string(),
        id: Some(name.to_string()),
        version: None,
        name: None,
        reason: format!("files for {parent_name}/{name} and no mod of their own: an add-on for the {shown} mod in that folder"),
        items: vec![],
        engine: kinds.first().and_then(|k| k.engine()),
        asi_omit: vec![],
    })
}

/// The mod an add-on in `<parent>/<folder>` is for: the newest Library entry of one of `kinds` whose Library id or
/// manifest id is `folder` (case ignored), and that is no add-on itself.
fn target(dirs: &DataDirs, kinds: &[ModKind], folder: &str) -> Option<(ModKind, ImportRecord)> {
    let mut found: Vec<(ModKind, ImportRecord)> = kinds.iter()
        .flat_map(|k| crate::library::records(dirs, *k).into_iter().map(move |(_, r)| (*k, r)))
        .filter(|(_, r)| r.addon_for.is_none()
            && (r.id.eq_ignore_ascii_case(folder) || r.manifest_id.as_deref().is_some_and(|m| m.eq_ignore_ascii_case(folder))))
        .collect();
    found.sort_by(|a, b| b.1.imported.cmp(&a.1.imported));
    found.into_iter().next()
}

fn shown(rec: &ImportRecord) -> String {
    rec.name.clone().filter(|n| !n.trim().is_empty()).or_else(|| rec.manifest_id.clone()).unwrap_or_else(|| rec.id.clone())
}

/// What the import says when the mod an add-on in `<parent>/<folder>` is for is not in the Library.
pub fn install_first(kinds: &[ModKind], parent: &str, folder: &str) -> String {
    if let Some((_, _, name, url)) = KNOWN.iter().find(|(k, f, _, _)| kinds.contains(k) && f.eq_ignore_ascii_case(folder)) {
        return format!("This is an add-on for {name} ({folder}); install that first: {url}. Then add this add-on again");
    }
    let what = kinds.iter().map(|k| k.label()).collect::<Vec<_>>().join(" or ");
    format!("This is an add-on for the {what} mod in {parent}/{folder} ({folder}); install that mod first, then add this add-on again")
}

/// The Library id of an add-on for `target` with `files`: the mod's id, `-addon-` and a short hash of the file names,
/// so the next version of the same add-on (the same files, new bytes) is the same entry, whatever its archive is called.
fn addon_id(target: &str, files: &[String]) -> String {
    let list = files.iter().map(|f| f.to_ascii_lowercase()).collect::<Vec<_>>().join("\n");
    let h = crate::hash::sha256_hex(format!("{target}\n{list}").as_bytes());
    let base: String = target.chars().take(64 - "-addon-".len() - 6).collect();
    format!("{}-addon-{}", base.trim_end_matches(['-', '.', '_']), &h[..6])
}

/// The add-on's name: its archive's (or dropped folder's) name without version and download decorations, when that is
/// words (`HD Map and Mini Map - The Worst Addon`), else "<mod> add-on" (a download named `mcSQfCNa8.zip`, or the
/// mod's folder `unlock-map-markers` dropped on its own).
fn addon_name(from: &ImportSource, target: &str, folder: &str) -> String {
    let p = Path::new(&from.from);
    let stem = if crate::library::is_archive(p) { p.file_stem() } else { p.file_name() };
    let stem = stem.map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
    let stem = crate::library::package_stem(&stem).trim();
    if stem.chars().count() >= 3 && stem.contains([' ', '-', '_']) && !stem.eq_ignore_ascii_case(folder) { stem.to_string() } else { format!("{target} add-on") }
}

/// Imports the add-on `d` (its files at `src`) as a Library entry of its mod's kind ([`AddonFor`]); without that mod in
/// the Library it is left out with what to install first.
pub(crate) fn import(dirs: &DataDirs, d: &Detected, src: &Path, from: &ImportSource, report: &mut ImportReport) -> Result<()> {
    crate::quick::validate_import_path(src)?;
    let skip = |report: &mut ImportReport, why: String| {
        report.skipped.push(Skipped { path: d.path.clone(), reason: why });
        Ok(())
    };
    let folder = src.file_name().and_then(|n| n.to_str()).unwrap_or_default().to_string();
    let parent = src.parent().and_then(Path::file_name).and_then(|n| n.to_str()).unwrap_or_default().to_string();
    let grandparent = src.parent().and_then(Path::parent).and_then(Path::file_name).and_then(|n| n.to_str());
    let kinds = kinds_of_parent(&parent, grandparent);
    if kinds.is_empty() { return skip(report, d.reason.clone()); }
    // the folder of an add-on's own Library entry (a pack carries it as mods/<kind>/<add-on id>/): its id names its mod
    let own_id = mod_of_addon_id(&folder).filter(|_| crate::manifest::is_mod_id(&folder) && target(dirs, &kinds, &folder).is_none());
    // the folder name of the mod it is for
    let want = own_id.unwrap_or(&folder).to_string();
    if let Some(of) = own_id {
        let files = files_of(src).ok_or_else(|| Error::new(ErrorCode::Refused, format!("{}: links or unusual files are not imported", src.display())))?;
        match target(dirs, &kinds, of) {
            Some((kind, r)) => return commit(dirs, src, from, report, kind, &r.id, &shown(&r), r.side, r.clients, Some(folder.clone()), &files),
            // a pack's add-on comes in whether or not its mod came before it: the pack names both, and the profile it
            // makes lists both
            None if crate::library::importing_exact() && kinds.len() == 1 => {
                let (side, clients) = crate::engine_mods::default_side(kinds[0]);
                return commit(dirs, src, from, report, kinds[0], of, of, Some(side), Some(clients), Some(folder.clone()), &files);
            }
            None => {}
        }
    }
    let Some((kind, mod_rec)) = target(dirs, &kinds, &want) else {
        // the folder's mod is in the Library, but as a kind Kiln runs from elsewhere (an EML mod in mods/<id>): nothing of
        // Kiln's reads that folder for it
        let others: Vec<ModKind> = ModKind::ALL.into_iter().filter(|k| !kinds.contains(k)).collect();
        if parent.eq_ignore_ascii_case("mods") && let Some((k, r)) = target(dirs, &others, &want) {
            return skip(report, format!("This is an add-on for {} ({want}), a {} mod. Kiln adds an add-on's files only to the mods it \
                runs from their own folder in the game ({}), so it was not added", shown(&r), k.label(),
                self::kinds().map(|k| k.label()).collect::<Vec<_>>().join(", ")));
        }
        return skip(report, install_first(&kinds, &parent, &want));
    };
    let files = files_of(src).ok_or_else(|| Error::new(ErrorCode::Refused, format!("{}: links or unusual files are not imported", src.display())))?;
    commit(dirs, src, from, report, kind, &mod_rec.id, &shown(&mod_rec), mod_rec.side, mod_rec.clients, None, &files)
}

/// Commits the add-on at `src` for mod `mod_id` (`mod_name`) of `kind`: id `id`, else [`addon_id`] of its `files`.
#[allow(clippy::too_many_arguments)]
fn commit(dirs: &DataDirs, src: &Path, from: &ImportSource, report: &mut ImportReport, kind: ModKind, mod_id: &str, mod_name: &str,
          side: Option<crate::manifest::Side>, clients: Option<crate::manifest::Clients>, id: Option<String>, files: &[String]) -> Result<()> {
    let folder = src.file_name().and_then(|n| n.to_str()).unwrap_or_default();
    let target_name = mod_name.to_string();
    // the folder of an add-on's own entry is named by its id: no name in it
    let name = if id.is_some() { format!("{target_name} add-on") } else { addon_name(from, &target_name, folder) };
    let id = id.unwrap_or_else(|| addon_id(mod_id, files));
    let staging = dirs.library();
    std::fs::create_dir_all(&staging).map_err(|e| Error::new(ErrorCode::Io, format!("creating {}: {e}", staging.display())))?;
    let tmp = crate::library::TempDir::new(&staging, "import")?;
    let work = tmp.path().join("m");
    let size = crate::library::copy_mod_tree(src, &work)?;
    if crate::hash::dirhash(&work)? != crate::hash::dirhash(src)? {
        return Err(Error::new(ErrorCode::HashMismatch, format!("{}: changed while it was imported", src.display())));
    }
    let run = crate::engine_mods::run_folder(kind).unwrap_or_default();
    let rec = ImportRecord {
        content_hash: None,
        format: 1,
        kind,
        id,
        version: crate::engine_mods::engine_version(""),
        hash: crate::hash::dirhash(&work)?,
        imported: crate::util::now_rfc3339(),
        source: Some(from.clone()),
        size,
        name: Some(name),
        side,
        clients,
        file: None,
        manifest_id: None,
        game_folder: None,
        loader_part: None,
        addon_for: Some(AddonFor { id: mod_id.to_string(), name: target_name, folder: format!("{run}/{mod_id}") }),
    };
    crate::library::commit_folder(dirs, &work, rec, report)
}

/// The add-on record of a profile entry of `kind` (None: a mod, or not in the Library). Only the kinds of [`kinds`]
/// have add-ons.
pub fn of(dirs: &DataDirs, kind: ModKind, m: &crate::profile::ProfileMod) -> Option<AddonFor> {
    if crate::engine_mods::run_folder(kind).is_none() { return None; }
    let r = LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    crate::library::record(dirs, &r).ok()?.addon_for
}

/// The add-ons of a profile's list of one kind.
#[derive(Debug, Default)]
pub(crate) struct ListAddons {
    /// Every add-on of the list (on or off), by its id: what it is for.
    pub all: std::collections::BTreeMap<String, AddonFor>,
    /// The enabled add-ons by the Library id of their mod, each with its Library folder, sorted by id.
    pub on: std::collections::BTreeMap<String, Vec<(AddonMark, PathBuf)>>,
}

impl ListAddons {
    pub fn is_addon(&self, id: &str) -> bool {
        self.all.contains_key(id)
    }

    /// The enabled add-ons of mod `id`.
    pub fn of(&self, id: &str) -> &[(AddonMark, PathBuf)] {
        self.on.get(id).map(Vec::as_slice).unwrap_or(&[])
    }
}

/// The add-ons in `list` (a profile's mods of `kind`). An enabled one whose Library folder is missing is left out (its
/// row says it is not in the Library).
pub(crate) fn in_list(dirs: &DataDirs, kind: ModKind, list: &[crate::profile::ProfileMod]) -> ListAddons {
    let mut out = ListAddons::default();
    if crate::engine_mods::run_folder(kind).is_none() { return out; }
    for m in list {
        let r = LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
        let Some(a) = crate::library::record(dirs, &r).ok().and_then(|rec| rec.addon_for) else { continue };
        if m.enabled && let Ok(folder) = crate::library::path_of(dirs, &r) {
            out.on.entry(a.id.clone()).or_default().push((AddonMark { id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() }, folder));
        }
        out.all.insert(m.id.clone(), a);
    }
    for v in out.on.values_mut() {
        v.sort();
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_addon_id_is_the_mods_id_and_its_files_and_fits_a_mod_id() {
        let a = addon_id("unlock-map-markers", &["hdworld.pak".into(), "hdzones.bin".into()]);
        assert!(a.starts_with("unlock-map-markers-addon-") && crate::manifest::is_mod_id(&a), "{a}");
        assert_eq!(a, addon_id("unlock-map-markers", &["HDWORLD.pak".into(), "hdzones.BIN".into()]), "names, case ignored");
        assert_ne!(a, addon_id("unlock-map-markers", &["other.pak".into()]));
        let long = addon_id(&"x".repeat(64), &["a".into()]);
        assert!(long.len() <= 64 && crate::manifest::is_mod_id(&long), "{long}");
    }

    #[test]
    fn an_addon_entrys_own_id_names_its_mod() {
        let a = addon_id("unlock-map-markers", &["hdworld.pak".into()]);
        assert_eq!(mod_of_addon_id(&a), Some("unlock-map-markers"));
        for no in ["unlock-map-markers", "x-addon-12345", "x-addon-ABCDEF", "-addon-abcdef", "x-addon-abcdeg"] {
            assert_eq!(mod_of_addon_id(no), None, "{no}");
        }
    }

    #[test]
    fn an_addon_is_named_after_its_download_when_that_is_words() {
        let src = |p: &str| ImportSource { kind: "file".into(), from: p.into(), packaged_for: None };
        assert_eq!(addon_name(&src("/dl/mcSQfCNa8.zip"), "The Worst Map Mod", "unlock-map-markers"), "The Worst Map Mod add-on");
        assert_eq!(addon_name(&src("/dl/HD Map and Mini Map - The Worst Addon-515-1-0-1733912345-AbC123.zip"), "W", "unlock-map-markers"),
            "HD Map and Mini Map - The Worst Addon");
        assert_eq!(addon_name(&src("/x/greeneye/unlock-map-markers"), "The Worst Map Mod", "unlock-map-markers"), "The Worst Map Mod add-on");
    }

    #[test]
    fn only_folders_in_an_engines_mod_folder_with_nothing_but_data_are_addons() {
        let t = crate::library::TempDir::new(&std::env::temp_dir(), "addon-detect").unwrap();
        let put = |rel: &str| {
            let p = t.path().join(rel);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, b"x").unwrap();
        };
        put("greeneye/unlock-map-markers/hdworld.pak");
        put("greeneye/unlock-map-markers/hdzones.bin");
        put("mods/creative/sigs/extra.json");
        put("kiln/mods/thing/data.bin");
        put("greeneye/withdll/extra.dll");
        put("greeneye/docs-only/readme.txt");
        put("mods/written/logs/creative.log");
        put("mods/written/notice.txt");
        put("greeneye/manifest/mod.json");
        put("somewhere/else/data.bin");
        let d = detect(&t.path().join("greeneye/unlock-map-markers")).expect("an add-on");
        assert_eq!((d.kind, d.id.as_deref()), (DetectKind::Addon, Some("unlock-map-markers")));
        assert_eq!(detect(&t.path().join("mods/creative")).map(|d| d.kind), Some(DetectKind::Addon), "Flame's mods/<id>");
        for no in ["kiln/mods/thing", "mods/written", "greeneye/withdll", "greeneye/docs-only", "greeneye/manifest", "somewhere/else"] {
            assert!(detect(&t.path().join(no)).is_none(), "{no}");
        }
    }

    #[test]
    fn the_message_names_a_known_mod_and_where_to_get_it() {
        assert_eq!(install_first(&[ModKind::Greeneye], "greeneye", "unlock-map-markers"),
            "This is an add-on for The Worst Map Mod (unlock-map-markers); install that first: https://www.nexusmods.com/enshrouded/mods/220. Then add this add-on again");
        let other = install_first(&[ModKind::Greeneye], "greeneye", "find");
        assert!(other.starts_with("This is an add-on for the ") && other.contains("greeneye/find (find); install that mod first"), "{other}");
    }
}
