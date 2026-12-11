//! Update checks from Crucible packs (docs/kiln/launcher/crucible.md, "Update checks from Crucible packs"): for a
//! Library mod with no update source of its own (no `updates` in its manifest, no manual mapping, no install receipt
//! that names a source), a newer version of the same mod (kind and id, a higher SemVer) that a Crucible pack carries.
//!
//! - **Where from.** First the packs this player installed (their instances: the newest version of each, `head`), then
//!   Crucible's public search (`GET /search?q=<the mod's name>`), a few packs per mod, a few dozen mods per check and a
//!   time budget. No new service endpoint: Crucible keeps every mod of every pack as a content-addressed archive
//!   (`mods[].file`, `f/<sha256>.zip`), named by the pack's signed index. Indexes are opened with the keys compiled in,
//!   as for an install, and kept under `<data>/crucible/indexes/<version id>.json` (a version never changes; a kept one
//!   is opened and checked again before it is used).
//! - **Trust.** A candidate is someone else's pack's copy of the mod: it is shown with the pack, its creator and the
//!   index's credit, never installed by itself. [`install`] (the player's "Install") downloads the archive with
//!   [`Crucible::download`] (size and sha256 checked) into the Crucible cache, imports it the way a pack's mods are
//!   imported (every kdh1 checked) and refuses when the new manifest names other authors than the installed version's,
//!   unless the player said yes to that too (`acceptAuthors`).
//! - **Off.** Crucible off in this build (no signing key), an offline check, or no network: no request. An offline
//!   check answers from what the last check found (`<data>/crucible/mod-updates.json`), marked stale after a day.

use super::{root, Crucible, CruciblePack, Endpoints};
use crate::library::LibraryRef;
use crate::manifest::ModKind;
use crate::modpack::pack::{self, PackIndex, PackMod, StoredFile};
use crate::net::{Method, Request};
use crate::paths::DataDirs;
use crate::semver::SemVersion;
use crate::task::Progress;
use crate::updates::coordinator::{CheckItem, CheckOptions, Target, UpdateProvider};
use crate::updates::status::{CandidateIdentity, Compatibility, Coverage, CrucibleSource, ModUpdateStatus, Provider, SourceInfo, SourceOrigin, UnknownReason, UpdateState};
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::BTreeMap;
use std::path::PathBuf;
use std::time::{Duration, Instant};

/// Public packs read per mod from one search.
pub const SEARCH_PACKS: usize = 3;
/// Mods looked up by search in one check (the others keep what an earlier check found).
pub const SEARCH_MODS: usize = 40;
/// How long one check may spend asking Crucible.
pub const BUDGET: Duration = Duration::from_secs(30);
/// Format of `<data>/crucible/mod-updates.json`.
const FORMAT: u32 = 1;
/// The page of a pack: only Crucible's own pages are links.
const PAGE_PREFIX: &str = "https://frostdev.io/kiln/crucible/";

fn err(code: ErrorCode, msg: impl Into<String>) -> Error {
    Error::new(code, msg)
}

fn short(s: &str, max: usize) -> String {
    s.chars().filter(|c| !c.is_control()).take(max).collect::<String>().trim().to_string()
}

fn version_id_ok(v: &str) -> bool {
    v.starts_with("pv_") && v.len() <= 40 && v[3..].bytes().all(|b| b.is_ascii_alphanumeric())
}

fn query_escape(s: &str) -> String {
    let mut out = String::new();
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// A request that could not reach Crucible: the check stops asking.
fn unreachable(e: &Error) -> bool {
    matches!(e.code, ErrorCode::Network | ErrorCode::Timeout)
}

impl Crucible<'_> {
    /// A version's signed envelope as served (CDN first, the API's copy when the CDN has none yet), not opened.
    fn index_body(&self, version_id: &str) -> Result<Vec<u8>> {
        if !version_id_ok(version_id) {
            return Err(Error::invalid("not a Crucible version id"));
        }
        let req = Request::get(format!("{}/m/{version_id}.json", self.ep.cdn)).max_response(super::sign::MAX_ENVELOPE);
        let resp = self.cdn_client()?.send(req).map_err(|e| if e.code == ErrorCode::Network { super::offline() } else { e })?;
        if resp.status == 200 {
            return Ok(resp.body);
        }
        let req = Request::get(format!("{}/versions/{version_id}/index", self.ep.api)).max_response(super::sign::MAX_ENVELOPE);
        let r = self.api_client()?.send(req).map_err(|e| if e.code == ErrorCode::Network { super::offline() } else { e })?;
        if r.status != 200 {
            return Err(super::refusal(r.status, &r.body));
        }
        Ok(r.body)
    }
}

/// An envelope opened with the keys compiled in, and checked to be this version's.
fn open(ep: &Endpoints, body: &[u8], version_id: &str) -> Result<(PackIndex, Value)> {
    let (ix, raw) = super::sign::open(body, &ep.keys)?;
    if ix.crucible.as_ref().and_then(|c| c.version.as_deref()) != Some(version_id) {
        return Err(err(ErrorCode::HashMismatch, "This pack's index names another version."));
    }
    Ok((ix, raw))
}

fn index_path(dirs: &DataDirs, version_id: &str) -> PathBuf {
    root(dirs).join("indexes").join(format!("{version_id}.json"))
}

/// A version's signed index: the kept copy when it opens and checks, else downloaded (and kept).
pub fn index_cached(dirs: &DataDirs, c: &Crucible, version_id: &str) -> Result<(PackIndex, Value)> {
    if !version_id_ok(version_id) {
        return Err(Error::invalid("not a Crucible version id"));
    }
    let path = index_path(dirs, version_id);
    if let Ok(body) = std::fs::read(&path)
        && let Ok(got) = open(c.ep, &body, version_id)
    {
        return Ok(got);
    }
    let body = c.index_body(version_id)?;
    let got = open(c.ep, &body, version_id)?;
    // a copy that cannot be kept costs the next check one download, not this one
    if let Some(d) = path.parent()
        && std::fs::create_dir_all(d).is_ok()
    {
        let _ = crate::util::write_atomic(&path, &body);
    }
    Ok(got)
}

// ================================================================================================= remembered answers

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Remembered {
    format: u32,
    /// `<kind>/<id>` -> the last answer for the installed copy it names.
    #[serde(default)]
    mods: BTreeMap<String, Entry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Entry {
    /// When Crucible was asked (unix seconds).
    at: i64,
    /// The installed copy asked about.
    library_ref: LibraryRef,
    /// What was found; None: nothing newer.
    status: Option<ModUpdateStatus>,
}

fn remembered_path(dirs: &DataDirs) -> PathBuf {
    root(dirs).join("mod-updates.json")
}

fn key(r: &LibraryRef) -> String {
    format!("{}/{}", r.kind.as_str(), r.id)
}

fn load(dirs: &DataDirs) -> Remembered {
    crate::util::read_json::<Remembered>(&remembered_path(dirs)).ok().flatten().filter(|r| r.format == FORMAT).unwrap_or_default()
}

/// The remembered answer for this installed copy, marked stale when old (or `why` says the refresh failed).
fn recall(r: &Remembered, t: &Target, now: i64, why: Option<UnknownReason>) -> Option<ModUpdateStatus> {
    let e = r.mods.get(&key(&t.library_ref)).filter(|e| e.library_ref == t.library_ref)?;
    let s = e.status.clone()?;
    match why {
        Some(w) => Some(s.into_stale(w)),
        None if now - e.at > crate::updates::STALE_AFTER_SECS => Some(s.into_stale(UnknownReason::Network)),
        None => Some(s),
    }
}

// ================================================================================================= the provider

/// One pack version a check read.
struct Found {
    pack_id: String,
    pack_name: String,
    version_id: String,
    creator: Option<String>,
    installed: bool,
    url: Option<String>,
    index: PackIndex,
}

fn page(url: Option<&str>) -> Option<String> {
    url.filter(|u| u.starts_with(PAGE_PREFIX) && u.len() <= 300 && !u.chars().any(|c| c.is_whitespace() || matches!(c, '<' | '>' | '"' | '\'' | '\\')))
        .map(str::to_string)
}

/// Whether a mod can have a Crucible candidate at all: a pack's own layer never.
fn eligible(t: &Target) -> bool {
    !t.library_ref.id.starts_with(pack::LAYER_PREFIX) && !t.library_ref.id.starts_with(pack::PLAYER_LAYER_PREFIX)
        && SemVersion::try_parse(&t.library_ref.version).is_some()
}

/// The newest version of this mod among the packs read: (the pack, its mod), higher than the installed one. A pack the
/// player installed wins a tie.
fn best<'f>(t: &Target, found: &'f [Found]) -> Option<(&'f Found, &'f PackMod)> {
    let have = SemVersion::try_parse(&t.library_ref.version)?;
    let mut out: Option<(&Found, &PackMod, SemVersion)> = None;
    for f in found {
        for m in f.index.mods.iter().filter(|m| m.kind == t.library_ref.kind && m.id == t.library_ref.id && m.file.is_some() && m.hash != t.library_ref.hash) {
            let Some(v) = SemVersion::try_parse(&m.version) else { continue };
            if v.compare(&have) != std::cmp::Ordering::Greater {
                continue;
            }
            let better = match &out {
                None => true,
                Some((g, _, w)) => match v.compare(w) {
                    std::cmp::Ordering::Greater => true,
                    std::cmp::Ordering::Equal => f.installed && !g.installed,
                    std::cmp::Ordering::Less => false,
                },
            };
            if better {
                out = Some((f, m, v));
            }
        }
    }
    out.map(|(f, m, _)| (f, m))
}

fn status_of(t: &Target, f: &Found, m: &PackMod, now: i64) -> ModUpdateStatus {
    let file = m.file.clone().unwrap_or(StoredFile { sha256: String::new(), size: 0, url: None });
    let source = SourceInfo {
        provider: Provider::Crucible,
        destination: f.pack_name.clone(),
        origin: SourceOrigin::Crucible,
        authenticated: false,
        spec: None,
        crucible: Some(CrucibleSource {
            pack_id: f.pack_id.clone(),
            pack_name: f.pack_name.clone(),
            version_id: f.version_id.clone(),
            pack_version: short(&f.index.version, 64),
            creator: f.creator.clone(),
            credit: m.credit.clone().map(|c| pack::Credit { author: short(&c.author, 128), source: short(&c.source, 300), match_kind: c.match_kind }),
            installed: f.installed,
            size: file.size,
        }),
    };
    let mut s = ModUpdateStatus::new(t.library_ref.clone(), &t.name, Some(source)).with_state(UpdateState::Available);
    s.candidate_version = Some(m.version.clone());
    s.candidate_identity = Some(CandidateIdentity {
        release_id: Some(f.version_id.clone()),
        tag: None,
        asset_id: None,
        asset_name: m.name.as_deref().map(|n| short(n, 128)),
        artifact_sha256: Some(file.sha256),
        file_version_id: None,
    });
    s.compatibility = Compatibility::Unknown;
    // a search reads a few packs, never all of Crucible
    s.coverage = Coverage::Incomplete;
    s.checked_at = Some(crate::util::rfc3339(now));
    s.page_url = f.url.clone();
    s
}

/// Crucible as an update provider for the mods with no source of their own ([`UpdateProvider::check_unsourced`]).
pub struct CrucibleProvider<'a> {
    dirs: &'a DataDirs,
    client: Crucible<'a>,
    /// Public packs read per mod.
    pub search_packs: usize,
    /// Mods looked up by search in one check.
    pub search_mods: usize,
    pub budget: Duration,
}

impl<'a> CrucibleProvider<'a> {
    pub fn new(dirs: &'a DataDirs, client: Crucible<'a>) -> CrucibleProvider<'a> {
        CrucibleProvider { dirs, client, search_packs: SEARCH_PACKS, search_mods: SEARCH_MODS, budget: BUDGET }
    }

    /// Crucible is on in this build (a signing key is known).
    pub fn enabled(&self) -> bool {
        self.client.endpoints().enabled()
    }

    /// The newest version of every Crucible pack this player installed. Err: Crucible could not be reached.
    fn installed_packs(&self, deadline: Instant, found: &mut Vec<Found>) -> Result<()> {
        let c = &self.client;
        for (_, inst) in pack::instances(self.dirs)? {
            let Some(cr) = &inst.crucible else { continue };
            let Some(pack_id) = cr.pack.as_deref() else { continue };
            if Instant::now() > deadline || found.iter().any(|f| f.pack_id == pack_id) {
                continue;
            }
            let head = match c.head(pack_id) {
                Ok(h) => h,
                Err(e) if unreachable(&e) => return Err(e),
                Err(_) => continue,
            };
            let Some(v) = head.version else { continue };
            let view: Option<CruciblePack> = c.call(Method::Get, &format!("/packs/{pack_id}"), None, false).ok()
                .and_then(|p| serde_json::from_value(p.get("pack")?.clone()).ok());
            let (index, _) = match index_cached(self.dirs, c, &v.id) {
                Ok(x) => x,
                Err(e) if unreachable(&e) => return Err(e),
                Err(_) => continue,
            };
            let title = view.as_ref().map(|p| p.title.clone()).filter(|t| !t.trim().is_empty()).unwrap_or_else(|| if head.title.trim().is_empty() { inst.name.clone() } else { head.title.clone() });
            let url = page(view.as_ref().map(|p| p.url.as_str()))
                .or_else(|| cr.code.as_deref().and_then(|code| page(Some(&format!("{PAGE_PREFIX}p/{}", code.replace('-', ""))))));
            found.push(Found {
                pack_id: pack_id.to_string(),
                pack_name: short(&title, 128),
                version_id: v.id,
                creator: view.and_then(|p| p.owner).map(|o| short(&o.name, 64)).filter(|n| !n.is_empty()),
                installed: true,
                url,
                index,
            });
        }
        Ok(())
    }

    /// Public packs that name this mod (Crucible's search over pack titles, descriptions and mod names): the first
    /// few not read yet. Err: Crucible could not be reached.
    fn search(&self, t: &Target, deadline: Instant, found: &mut Vec<Found>) -> Result<()> {
        let c = &self.client;
        let q = if t.name.trim().is_empty() { t.library_ref.id.clone() } else { short(&t.name, 100) };
        let v = match c.call(Method::Get, &format!("/search?q={}", query_escape(&q)), None, false) {
            Ok(v) => v,
            Err(e) if unreachable(&e) => return Err(e),
            Err(_) => return Ok(()),
        };
        let packs: Vec<CruciblePack> = v.get("packs").and_then(|p| serde_json::from_value(p.clone()).ok()).unwrap_or_default();
        let mut read = 0;
        for p in packs {
            if read >= self.search_packs || Instant::now() > deadline {
                break;
            }
            let Some(vid) = p.latest.clone() else { continue };
            if found.iter().any(|f| f.pack_id == p.id || f.version_id == vid) {
                continue;
            }
            read += 1;
            let (index, _) = match index_cached(self.dirs, c, &vid) {
                Ok(x) => x,
                Err(e) if unreachable(&e) => return Err(e),
                Err(_) => continue,
            };
            let name = if p.title.trim().is_empty() { index.name.clone() } else { p.title.clone() };
            found.push(Found {
                pack_id: p.id.clone(),
                pack_name: short(&name, 128),
                version_id: vid,
                creator: p.owner.as_ref().map(|o| short(&o.name, 64)).filter(|n| !n.is_empty()),
                installed: false,
                url: page(Some(&p.url)),
                index,
            });
        }
        Ok(())
    }
}

impl UpdateProvider for CrucibleProvider<'_> {
    fn provider(&self) -> Provider {
        Provider::Crucible
    }

    /// No mod has Crucible as its own source: nothing is ever handed here.
    fn check(&self, items: &[CheckItem], _: &CheckOptions, _: &mut dyn Progress) -> Result<Vec<ModUpdateStatus>> {
        Ok(items.iter().map(|i| i.status(false).with_state(UpdateState::Disabled)).collect())
    }

    fn check_unsourced(&self, targets: &[Target], opts: &CheckOptions, progress: &mut dyn Progress) -> Result<Vec<Option<ModUpdateStatus>>> {
        if !self.enabled() || targets.is_empty() {
            return Ok(vec![None; targets.len()]);
        }
        let mut memory = load(self.dirs);
        let fresh = |t: &Target| memory.mods.get(&key(&t.library_ref)).is_some_and(|e| e.library_ref == t.library_ref && opts.now - e.at <= crate::updates::STALE_AFTER_SECS);
        // offline: what was found before, nothing asked; the daily check does not ask again about a mod asked today
        let ask: Vec<bool> = targets.iter().map(|t| !opts.offline && eligible(t) && !(opts.automatic && fresh(t))).collect();
        if !ask.iter().any(|a| *a) {
            return Ok(targets.iter().map(|t| if eligible(t) { recall(&memory, t, opts.now, None) } else { None }).collect());
        }
        progress.report(None, "looking for mod updates in Crucible packs");
        let deadline = Instant::now() + self.budget;
        let mut found = Vec::new();
        // only "Crucible can't be reached" stops the check; anything else costs the installed packs, not the search
        let mut down = matches!(self.installed_packs(deadline, &mut found), Err(e) if unreachable(&e));
        let mut asked = vec![false; targets.len()];
        let mut searched = 0;
        for (i, t) in targets.iter().enumerate() {
            if !ask[i] || down {
                continue;
            }
            if progress.canceled() {
                return Err(err(ErrorCode::Canceled, "canceled"));
            }
            if best(t, &found).is_none() {
                if searched >= self.search_mods || Instant::now() > deadline {
                    continue;
                }
                searched += 1;
                if self.search(t, deadline, &mut found).is_err() {
                    down = true;
                    continue;
                }
            }
            asked[i] = true;
        }
        let mut out = Vec::with_capacity(targets.len());
        let mut changed = false;
        for (i, t) in targets.iter().enumerate() {
            if !eligible(t) {
                out.push(None);
                continue;
            }
            if !asked[i] {
                // not asked now: what an earlier check found, stale when Crucible could not be reached
                out.push(recall(&memory, t, opts.now, (down && ask[i]).then_some(UnknownReason::Network)));
                continue;
            }
            let s = best(t, &found).map(|(f, m)| status_of(t, f, m, opts.now));
            memory.mods.insert(key(&t.library_ref), Entry { at: opts.now, library_ref: t.library_ref.clone(), status: s.clone() });
            changed = true;
            out.push(s);
        }
        if changed {
            memory.format = FORMAT;
            // what Crucible was asked about: mods no longer in the Library are forgotten
            memory.mods.retain(|k, _| targets.iter().any(|t| &key(&t.library_ref) == k));
            let path = remembered_path(self.dirs);
            std::fs::create_dir_all(root(self.dirs)).map_err(crate::util::io_at(&root(self.dirs), "creating"))?;
            crate::util::write_json_atomic(&path, &memory)?;
        }
        Ok(out)
    }
}

// ================================================================================================= install

/// The player's "Install" of a Crucible candidate.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallRequest {
    pub kind: ModKind,
    pub id: String,
    /// The pack version the notice named (pv_...).
    pub version_id: String,
    /// The archive the notice named (its sha256): an index that names another one is refused.
    pub sha256: String,
    /// The player said yes to a version whose manifest names other authors than the installed one.
    #[serde(default)]
    pub accept_authors: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallResult {
    /// The installed version before.
    pub from: LibraryRef,
    /// The new version, now in the Library (profiles are not changed: the player picks "Use <version>").
    pub library_ref: LibraryRef,
    /// The Library did not have it before.
    pub imported: bool,
    /// Bytes downloaded now.
    pub downloaded: u64,
    /// The new manifest names other authors (the player accepted that).
    pub authors_changed: bool,
}

/// Authors as a manifest names them (`authors`, a list or one name, or `author`), compared without case. None: the
/// manifest names nobody (or there is none).
fn authors_of(v: &Value) -> Option<Vec<String>> {
    let mut out: Vec<String> = Vec::new();
    for k in ["authors", "author"] {
        match v.get(k) {
            Some(Value::String(s)) => out.push(s.clone()),
            Some(Value::Array(a)) => out.extend(a.iter().filter_map(Value::as_str).map(str::to_string)),
            _ => {}
        }
    }
    let mut out: Vec<String> = out.iter().map(|s| s.trim().to_lowercase()).filter(|s| !s.is_empty()).collect();
    out.sort();
    out.dedup();
    (!out.is_empty()).then_some(out)
}

/// The authors the manifest at the root of a mod's archive names (kiln.mod.json, native.json, mod.json).
#[cfg(feature = "zip")]
fn archive_authors(path: &std::path::Path) -> Option<Vec<String>> {
    use std::io::Read;
    let f = std::fs::File::open(path).ok()?;
    let mut z = zip::ZipArchive::new(f).ok()?;
    for name in [crate::manifest::KILN_MANIFEST, crate::manifest::NATIVE_MANIFEST, "mod.json"] {
        let Ok(e) = z.by_name(name) else { continue };
        let mut text = String::new();
        e.take(1024 * 1024).read_to_string(&mut text).ok()?;
        let v: Value = crate::jsonc::parse(&text).ok()?;
        return authors_of(&v);
    }
    None
}

/// Installs a Crucible candidate into the Library: the pack's signed index read again, the archive it names
/// downloaded (size and sha256 checked) into `<data>/crucible/cache/f/`, the authors compared, then imported as a
/// pack's mods are (every kdh1 checked). Refused for a mod that has a source of its own, for a version that is not
/// newer, for an index that names another archive, and, without `accept_authors`, for other authors (`conflict`, with
/// both lists in detail).
#[cfg(feature = "zip")]
pub fn install(dirs: &DataDirs, c: &Crucible, req: &InstallRequest, progress: &mut dyn Progress) -> Result<InstallResult> {
    if !c.endpoints().enabled() {
        return Err(err(ErrorCode::Unsupported, "Crucible is not available in this version of Kiln yet."));
    }
    let target = crate::updates::coordinator::targets(dirs)?.into_iter().find(|t| t.library_ref.kind == req.kind && t.library_ref.id == req.id)
        .ok_or_else(|| Error::not_found(format!("{} is not in the library.", req.id)))?;
    // a mod with a source of its own is checked there, never against someone else's pack
    let receipts = crate::updates::receipt::load(dirs)?;
    let own = target.authored.is_some() || receipts.manual(req.kind, &req.id).is_some()
        || receipts.receipt(&target.library_ref).and_then(crate::updates::SourceReceipt::source).is_some()
        || receipts.source(req.kind, &req.id).is_some();
    if own {
        return Err(err(ErrorCode::Refused, format!("{} has an update source of its own: it is updated from there, not from a Crucible pack.", target.name)));
    }
    progress.report(Some(0.0), "reading the pack");
    let (ix, raw) = index_cached(dirs, c, &req.version_id)?;
    let m = ix.mods.iter().find(|m| m.kind == req.kind && m.id == req.id && m.file.as_ref().is_some_and(|f| f.sha256 == req.sha256))
        .ok_or_else(|| err(ErrorCode::NotFound, "This pack no longer carries that version of the mod. Check for updates again."))?.clone();
    let file = m.file.clone().unwrap_or(StoredFile { sha256: String::new(), size: 0, url: None });
    let newer = SemVersion::try_parse(&m.version).zip(SemVersion::try_parse(&target.library_ref.version))
        .is_some_and(|(n, o)| n.compare(&o) == std::cmp::Ordering::Greater);
    if !newer {
        return Err(err(ErrorCode::Refused, format!("{} {} is not newer than the installed {}.", target.name, m.version, target.library_ref.version)));
    }
    let mut got = 0u64;
    let (archives, downloaded) = super::download_parts(dirs, c, &ix, &raw, &[(m.id.clone(), file.clone())], file.size, &mut got, progress)?;
    let archive = archives.get(&file.sha256).cloned().ok_or_else(|| err(ErrorCode::Internal, "the archive was not downloaded"))?;
    // the authors of the installed version and of the new one
    let installed = crate::library::list(dirs, Some(req.kind))?.into_iter().find(|e| e.id == req.id)
        .and_then(|e| e.versions.into_iter().find(|v| v.version == target.library_ref.version && v.hash == target.library_ref.hash))
        .and_then(|v| v.manifest).as_ref().and_then(authors_of);
    let candidate = archive_authors(&archive);
    let authors_changed = installed != candidate;
    if authors_changed && !req.accept_authors {
        return Err(err(ErrorCode::Conflict, format!("{} {} from this pack names other authors than the version you have. Install it only if you trust the pack.", target.name, m.version))
            .with_detail(serde_json::json!({ "installed": installed, "candidate": candidate })));
    }
    progress.report(Some(0.82), "checking the mod");
    // a pack of this one mod: the Library's import of a pack's mods checks its kdh1 as for any pack
    let mut one = ix.clone();
    one.mods = vec![m.clone()];
    one.layer = None;
    one.overrides = Vec::new();
    one.server = None;
    one.dropins = Vec::new();
    one.order.kiln.retain(|id| m.kind == ModKind::Kiln && *id == m.id);
    one.order.late.retain(|id| m.kind == ModKind::Native && *id == m.id);
    let out = root(dirs).join("packs").join(format!("{}.{}-{}.mod.{}", req.version_id, m.kind.as_str(), crate::hash::hex(&crate::util::random_bytes::<4>()?), pack::EXTENSION));
    let done = pack::assemble_for(dirs, &one, &|_| false, &archives, &BTreeMap::new(), &out);
    let imported = done.and_then(|a| {
        let want = |x: &PackMod| x.kind == m.kind && x.id == m.id;
        pack::import_pack_mods(dirs, &a.file, Some(&a.sha256), &want, progress)
    });
    let _ = std::fs::remove_file(&out);
    let (_, new_refs) = imported?;
    let library_ref = m.library_ref();
    // the archive this entry came from: a receipt with no source (a hand import's), so it stays a mod without one
    let _ = crate::updates::receipt::capture_archive(dirs, std::slice::from_ref(&library_ref), &file.sha256);
    progress.report(Some(1.0), "in the Library");
    Ok(InstallResult { from: target.library_ref, imported: new_refs.iter().any(|r| r == &library_ref), library_ref, downloaded, authors_changed })
}

#[cfg(not(feature = "zip"))]
pub fn install(dirs: &DataDirs, c: &Crucible, req: &InstallRequest, progress: &mut dyn Progress) -> Result<InstallResult> {
    let _ = (dirs, c, req, progress);
    Err(err(ErrorCode::Unsupported, "kiln-manage was built without the zip feature"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn authors_compare_without_case_order_or_blanks() {
        let a = authors_of(&serde_json::json!({ "authors": ["Ember", " fox "] }));
        let b = authors_of(&serde_json::json!({ "authors": ["FOX", "ember", ""] }));
        assert_eq!(a, b);
        assert_eq!(authors_of(&serde_json::json!({ "author": "Ember" })), Some(vec!["ember".to_string()]));
        assert_eq!(authors_of(&serde_json::json!({ "authors": "Ember" })), Some(vec!["ember".to_string()]));
        assert_eq!(authors_of(&serde_json::json!({ "id": "x" })), None);
        assert_ne!(a, authors_of(&serde_json::json!({ "authors": ["Mallory"] })));
    }

    #[test]
    fn queries_and_pages_are_plain() {
        assert_eq!(query_escape("Lantern Glow&x=1"), "Lantern%20Glow%26x%3D1");
        assert_eq!(page(Some("https://frostdev.io/kiln/crucible/p/H7QK3MZP")).as_deref(), Some("https://frostdev.io/kiln/crucible/p/H7QK3MZP"));
        assert_eq!(page(Some("https://evil.example/kiln/crucible/p/x")), None);
        assert_eq!(page(Some("https://frostdev.io/kiln/crucible/p/x\"onload")), None);
    }
}
