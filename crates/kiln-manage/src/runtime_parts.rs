//! The Kiln mods that runtime parts install, and the parts a game lacks that a switched-on mod needs
//! (docs/kiln/launcher/bundle.md, "Kiln mods in runtime parts"). A part installs a Kiln mod when its files hold
//! `kiln/mods/<folder>/kiln.mod.json` (the `admin` part: `kiln/mods/kiln-admin`, Kiln.Admin). On a game client the
//! admin part is optional (`defaultSides: ["server"]`), so a client host that runs Kilnwarden, which depends on
//! `kiln-admin`, has none until the launcher adds the part: [`needed`] names it, the preview counts its mod as there,
//! and Play installs it (`InstallOptions::add`) before the game starts.

use crate::bundle::RuntimeManifest;
use crate::manifest::{KILN_MANIFEST, KilnManifest, RunSide};
use crate::paths::DataDirs;
use std::collections::BTreeSet;
use std::path::Path;

/// The largest kiln.mod.json read from a bundle.
const MAX_MANIFEST: u64 = 256 * 1024;

/// One Kiln mod folder of a runtime part.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PartFolder {
    /// The component (`admin`).
    pub part: String,
    /// Game-relative, `/` separated: `kiln/mods/kiln-admin`.
    pub folder: String,
}

/// A Kiln mod a runtime part installs, with its manifest as the bundle holds it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PartMod {
    pub part: String,
    pub folder: String,
    pub manifest: KilnManifest,
}

/// The Kiln mod folders of every part of `m`: each `kiln/mods/<folder>/kiln.mod.json` in its files.
pub fn folders(m: &RuntimeManifest) -> Vec<PartFolder> {
    m.files
        .iter()
        .filter_map(|f| {
            let rest = f.path.strip_prefix("kiln/mods/")?;
            let (folder, file) = rest.split_once('/')?;
            (file == KILN_MANIFEST && !folder.is_empty()).then(|| PartFolder { part: f.component.clone(), folder: format!("kiln/mods/{folder}") })
        })
        .collect()
}

/// The game's install receipt and the manifest and file of the bundle it names, when that bundle is in `<data>/runtime/`.
fn installed(dirs: &DataDirs, game: &Path) -> Option<(crate::install::InstallReceipt, RuntimeManifest, std::path::PathBuf)> {
    let receipt = crate::install::read_receipt(game).ok().flatten()?;
    let b = crate::bundle::find(dirs, &receipt.runtime.version).ok()?;
    let m = crate::bundle::read(&b.file).ok()?;
    Some((receipt, m, b.file))
}

/// The Kiln mod folders of the game's installed bundle (its receipt's version, from `<data>/runtime/`), each with
/// whether the receipt has its part. Empty without a receipt or that bundle.
pub fn of_game(dirs: &DataDirs, game: &Path) -> Vec<(PartFolder, bool)> {
    let Some((receipt, m, _)) = installed(dirs, game) else { return Vec::new() };
    folders(&m).into_iter().map(|f| { let has = receipt.runtime.components.contains(&f.part); (f, has) }).collect()
}

/// The Kiln mods of the parts the game's installed bundle offers on `side` that the game does not have (its receipt
/// lacks the part). Empty without a receipt, without that bundle in `<data>/runtime/`, or when a manifest cannot be read.
pub fn absent(dirs: &DataDirs, game: &Path, side: RunSide) -> Vec<PartMod> {
    let Some((receipt, m, file)) = installed(dirs, game) else { return Vec::new() };
    folders(&m)
        .into_iter()
        .filter(|f| !receipt.runtime.components.contains(&f.part) && m.components.get(&f.part).is_some_and(|c| c.sides.contains(&side)))
        .filter_map(|f| {
            let bytes = crate::bundle::read_file(&file, &format!("{}/{KILN_MANIFEST}", f.folder), MAX_MANIFEST).ok()?;
            let manifest = crate::manifest::parse_kiln(&crate::manifest::decode_text(&bytes)).ok()?;
            Some(PartMod { part: f.part, folder: f.folder, manifest })
        })
        .collect()
}

/// Of `absent`, the mods some switched-on mod needs: a dependency that is not optional of a mod in `mods` (the
/// profile's switched-on Kiln mods), or of a part's mod needed that way, that none of `mods` provides. A copy of the
/// same id put into the game folder by hand does not count: the part replaces it with this Kiln's.
pub fn needed<'a>(mods: &[&KilnManifest], absent: &'a [PartMod]) -> Vec<&'a PartMod> {
    let provided: BTreeSet<&str> = mods.iter().map(|m| m.id.as_str()).collect();
    let mut out: Vec<&PartMod> = Vec::new();
    let mut queue: Vec<&KilnManifest> = mods.to_vec();
    while let Some(m) = queue.pop() {
        for d in m.dependencies.iter().filter(|d| !d.optional && !provided.contains(d.id.as_str())) {
            if let Some(p) = absent.iter().find(|p| p.manifest.id == d.id)
                && !out.iter().any(|o| o.folder == p.folder)
            {
                out.push(p);
                queue.push(&p.manifest);
            }
        }
    }
    out.sort_by(|a, b| a.folder.cmp(&b.folder));
    out
}

/// The parts of `needed`, each once, sorted.
pub fn parts_of(needed: &[&PartMod]) -> Vec<String> {
    let mut parts: Vec<String> = needed.iter().map(|p| p.part.clone()).collect();
    parts.sort();
    parts.dedup();
    parts
}
