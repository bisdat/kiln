//! Update checks from Crucible packs (crate::crucible::mod_updates) against the fake service of the parent module: a
//! candidate from a pack the player installed, from the public search, none for a mod with a source of its own, none
//! for a version that is not higher, an install refused for other authors until the player says yes, and nothing
//! asked offline or with Crucible off.

use super::{endpoints, tmp, Fake, Tmp, KEY};
use crate::crucible::mod_updates::{self, CrucibleProvider, InstallRequest};
use crate::crucible::{share, Crucible, Endpoints, ShareRequest};
use crate::manifest::ModKind;
use crate::paths::DataDirs;
use crate::task::NoProgress;
use crate::updates::coordinator::{self, CheckOptions, CheckReport, UpdateProvider};
use crate::updates::{ModUpdateStatus, Provider, SourceOrigin, UpdateState};
use crate::ErrorCode;
use std::path::{Path, PathBuf};

const NOW: i64 = 1_800_000_000;

fn opts() -> CheckOptions {
    CheckOptions { offline: false, refresh: false, automatic: false, now: NOW, api_version: "0.2.3".into() }
}

/// A Kiln mod folder: its manifest names these authors; `extra` goes into the manifest as it is.
fn mod_dir(root: &Path, id: &str, version: &str, authors: &[&str], extra: &str) -> PathBuf {
    let d = root.join(format!("{id}-{version}-{}", authors.join("_")));
    std::fs::create_dir_all(&d).unwrap();
    let authors = serde_json::to_string(authors).unwrap();
    let name = format!("{}{}", id[..1].to_uppercase(), &id[1..]);
    std::fs::write(d.join("kiln.mod.json"), format!(r#"{{ "id": "{id}", "name": "{name}", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both", "authors": {authors}{extra} }}"#)).unwrap();
    std::fs::write(d.join("M.dll"), format!("{id} {version} {}", "x".repeat(2000))).unwrap();
    d
}

fn import(dirs: &DataDirs, paths: &[PathBuf]) -> Vec<crate::library::LibraryRef> {
    let r = crate::library::import(dirs, paths, &mut NoProgress).unwrap();
    r.imported.into_iter().chain(r.existing).collect()
}

/// The creator's profile with these mods in it.
fn add_to_profile(dirs: &DataDirs, pid: &str, paths: &[PathBuf]) {
    let refs = import(dirs, paths);
    let mut p = crate::profile::get(dirs, pid).unwrap();
    for lr in refs {
        p.mods.kiln.push(crate::profile::ProfileMod { id: lr.id.clone(), version: lr.version.clone(), hash: lr.hash.clone(), enabled: true });
    }
    crate::profile::save(dirs, &p).unwrap();
}

fn creator(t: &Tmp, paths: &[PathBuf]) -> (DataDirs, String) {
    let dirs = DataDirs::at(t.0.join("creator"));
    let p = crate::profile::create(&dirs, "Ember run", None).unwrap();
    add_to_profile(&dirs, &p.id, paths);
    (dirs, p.id)
}

/// Shares the creator's profile: (pack id, version id).
fn shared(a: &DataDirs, pid: &str, c: &Crucible) -> (String, String) {
    let r = share(a, c, &ShareRequest { profile: pid.into(), ..Default::default() }, None, &mut NoProgress).unwrap();
    (r.pack.id, r.version.id)
}

fn of<'a>(r: &'a CheckReport, id: &str) -> &'a ModUpdateStatus {
    r.mods.iter().find(|m| m.library_ref.id == id).unwrap_or_else(|| panic!("no status for {id}"))
}

fn check(dirs: &DataDirs, p: &dyn UpdateProvider, o: &CheckOptions) -> CheckReport {
    coordinator::check(dirs, &[p], o, &mut NoProgress).unwrap()
}

fn has_version(dirs: &DataDirs, id: &str, version: &str) -> bool {
    crate::library::list(dirs, Some(ModKind::Kiln)).unwrap().iter().any(|e| e.id == id && e.versions.iter().any(|v| v.version == version))
}

#[test]
fn a_newer_version_in_an_installed_pack_is_offered_and_installs_into_the_library() {
    let t = tmp("mu-installed");
    let fake = Fake::new();
    let ep = endpoints(&fake.signer.key);
    let ca = Crucible::new(&ep, &fake, "0").with_session(Some(KEY.into()));
    let src = t.0.join("src");
    let (a, pid) = creator(&t, &[mod_dir(&src, "gamma", "1.0.0", &["Ember"], "")]);
    let (pack_id, v1) = shared(&a, &pid, &ca);

    // the player installs the pack (gamma), and has alpha 1.0.0 of their own, with no update source
    let b = DataDirs::at(t.0.join("player"));
    let cb = Crucible::new(&ep, &fake, "0");
    crate::crucible::install(&b, &cb, None, &crate::crucible::InstallRequest { target: v1, consent: true, ..Default::default() }, None, false, &mut NoProgress).unwrap();
    import(&b, &[mod_dir(&t.0.join("own"), "alpha", "1.0.0", &["Ember"], "")]);
    // the creator puts alpha 1.1.0 into the pack: its next version
    add_to_profile(&a, &pid, &[mod_dir(&src, "alpha", "1.1.0", &["Ember"], "")]);
    let (_, v2) = shared(&a, &pid, &ca);

    let before = fake.sent().len();
    let provider = CrucibleProvider::new(&b, Crucible::new(&ep, &fake, "0"));
    let r = check(&b, &provider, &opts());
    let alpha = of(&r, "alpha");
    assert_eq!((alpha.state, alpha.candidate_version.as_deref(), alpha.installed_version.as_str()), (UpdateState::Available, Some("1.1.0"), "1.0.0"));
    assert!(alpha.is_consistent());
    let s = alpha.source.as_ref().unwrap();
    assert_eq!((s.provider, s.origin, s.authenticated), (Provider::Crucible, SourceOrigin::Crucible, false));
    let cr = s.crucible.as_ref().unwrap();
    assert_eq!((cr.pack_id.as_str(), cr.version_id.as_str(), cr.creator.as_deref(), cr.installed), (pack_id.as_str(), v2.as_str(), Some("Emberfox"), true));
    assert_eq!(s.destination, cr.pack_name);
    assert!(alpha.page_url.as_deref().is_some_and(|u| u.starts_with("https://frostdev.io/kiln/crucible/")), "{:?}", alpha.page_url);
    let sha = alpha.candidate_identity.as_ref().and_then(|c| c.artifact_sha256.clone()).unwrap();
    assert_eq!(sha.len(), 64);
    // gamma: the same version as the pack's; the pack's own layer: never a candidate
    assert_eq!(of(&r, "gamma").state, UpdateState::Unsupported);
    assert!(r.mods.iter().filter(|m| m.library_ref.id.starts_with("pack.")).all(|m| m.state == UpdateState::Unsupported));
    // alpha was found in the installed pack: only gamma (nothing newer there) was looked up by search
    let sent: Vec<String> = fake.sent()[before..].to_vec();
    assert_eq!(sent.iter().filter(|x| x.contains("/search")).count(), 1, "{sent:?}");
    // nothing was downloaded or installed by the check
    assert!(!sent.iter().any(|x| x.contains("/f/")), "{sent:?}");
    assert!(!has_version(&b, "alpha", "1.1.0"));

    // the player's Install: the archive from the CDN into the Crucible cache, then the Library
    let req = InstallRequest { kind: ModKind::Kiln, id: "alpha".into(), version_id: v2.clone(), sha256: sha.clone(), accept_authors: false };
    let done = mod_updates::install(&b, &cb, &req, &mut NoProgress).unwrap();
    assert_eq!((done.from.version.as_str(), done.library_ref.version.as_str(), done.imported, done.authors_changed), ("1.0.0", "1.1.0", true, false));
    assert!(done.downloaded > 0);
    assert!(b.root.join("crucible/cache/f").join(format!("{sha}.zip")).is_file());
    assert!(has_version(&b, "alpha", "1.1.0") && has_version(&b, "alpha", "1.0.0"));
    // an archive that is not the one the notice named is refused
    let e = mod_updates::install(&b, &cb, &InstallRequest { sha256: "0".repeat(64), ..req }, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::NotFound);
    // installed: the newest version is the pack's, nothing newer is offered
    let r = check(&b, &provider, &opts());
    assert_eq!((of(&r, "alpha").state, of(&r, "alpha").installed_version.as_str()), (UpdateState::Unsupported, "1.1.0"));
}

/// A public pack that carries the newer version of a mod the player has (no installed pack). Its manifest names other
/// authors: the install is refused until the player says yes to that as well.
#[test]
fn a_public_pack_found_by_search_is_shown_with_its_credit_and_other_authors_need_a_second_yes() {
    let t = tmp("mu-search");
    let fake = Fake::new();
    let ep = endpoints(&fake.signer.key);
    let ca = Crucible::new(&ep, &fake, "0").with_session(Some(KEY.into()));
    let (a, pid) = creator(&t, &[mod_dir(&t.0.join("src"), "alpha", "1.1.0", &["Mallory"], "")]);
    let (pack_id, vid) = shared(&a, &pid, &ca);
    {
        let mut s = fake.s.lock().unwrap();
        s.public.insert(pack_id.clone());
        for m in s.versions.get_mut(&vid).unwrap().2["mods"].as_array_mut().unwrap() {
            m["credit"] = serde_json::json!({ "author": "Mallory", "source": "https://example.com/alpha" });
        }
    }
    let b = DataDirs::at(t.0.join("player"));
    import(&b, &[mod_dir(&t.0.join("own"), "alpha", "1.0.0", &["Ember"], "")]);

    let before = fake.sent().len();
    let provider = CrucibleProvider::new(&b, Crucible::new(&ep, &fake, "0"));
    let r = check(&b, &provider, &opts());
    let alpha = of(&r, "alpha");
    assert_eq!((alpha.state, alpha.candidate_version.as_deref()), (UpdateState::Available, Some("1.1.0")));
    let cr = alpha.source.as_ref().unwrap().crucible.clone().unwrap();
    assert_eq!((cr.pack_id.as_str(), cr.installed, cr.creator.as_deref()), (pack_id.as_str(), false, Some("Emberfox")));
    let credit = cr.credit.unwrap();
    assert_eq!((credit.author.as_str(), credit.source.as_str()), ("Mallory", "https://example.com/alpha"));
    assert!(cr.size > 0);
    assert!(fake.sent()[before..].iter().any(|x| x.contains("/search")), "the public search was asked");
    // the index is kept by its version id: a second check reads no index again
    let before = fake.sent().len();
    check(&b, &provider, &opts());
    assert!(!fake.sent()[before..].iter().any(|x| x.contains("/m/")), "{:?}", &fake.sent()[before..]);

    let cb = Crucible::new(&ep, &fake, "0");
    let sha = alpha.candidate_identity.as_ref().unwrap().artifact_sha256.clone().unwrap();
    let req = InstallRequest { kind: ModKind::Kiln, id: "alpha".into(), version_id: vid, sha256: sha, accept_authors: false };
    let e = mod_updates::install(&b, &cb, &req, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Conflict, "{e:?}");
    assert_eq!(e.detail, Some(serde_json::json!({ "installed": ["ember"], "candidate": ["mallory"] })));
    assert!(!has_version(&b, "alpha", "1.1.0"), "nothing went into the Library");
    let done = mod_updates::install(&b, &cb, &InstallRequest { accept_authors: true, ..req }, &mut NoProgress).unwrap();
    assert!(done.authors_changed && done.imported);
    assert!(has_version(&b, "alpha", "1.1.0"));
}

#[test]
fn a_mod_with_its_own_source_and_versions_that_are_not_higher_get_no_candidate() {
    let t = tmp("mu-none");
    let fake = Fake::new();
    let ep = endpoints(&fake.signer.key);
    let ca = Crucible::new(&ep, &fake, "0").with_session(Some(KEY.into()));
    let src = t.0.join("src");
    let (a, pid) = creator(&t, &[mod_dir(&src, "alpha", "1.1.0", &["Ember"], ""), mod_dir(&src, "beta", "1.0.0", &["Ember"], ""),
        mod_dir(&src, "delta", "2.0.0", &["Ember"], "")]);
    let (pack_id, vid) = shared(&a, &pid, &ca);
    fake.s.lock().unwrap().public.insert(pack_id);
    let b = DataDirs::at(t.0.join("player"));
    let own = t.0.join("own");
    import(&b, &[
        // its manifest names a GitHub repository: checked there, never against a pack
        mod_dir(&own, "delta", "1.0.0", &["Ember"], r#", "updates": { "provider": "github", "repository": "ember/delta" }"#),
        // the same version as the pack's (other bytes), and a higher one
        mod_dir(&own, "alpha", "1.1.0", &["Someone"], ""),
        mod_dir(&own, "beta", "2.0.0", &["Ember"], ""),
    ]);
    let provider = CrucibleProvider::new(&b, Crucible::new(&ep, &fake, "0"));
    let before = fake.sent().len();
    let r = check(&b, &provider, &opts());
    let delta = of(&r, "delta");
    assert_eq!((delta.source.as_ref().unwrap().provider, delta.state), (Provider::Github, UpdateState::Disabled), "its own provider, off here");
    assert_eq!(of(&r, "alpha").state, UpdateState::Unsupported);
    assert_eq!(of(&r, "beta").state, UpdateState::Unsupported);
    // alpha and beta were looked up; delta, with a source of its own, was not
    let sent = fake.sent()[before..].to_vec();
    assert_eq!(sent.iter().filter(|x| x.contains("/search")).count(), 2, "{sent:?}");
    // the install of a mod with its own source is refused, whatever a pack carries
    let sha = crate::crucible::Crucible::new(&ep, &fake, "0").index(&vid).unwrap().0.mods.iter().find(|m| m.id == "delta").unwrap().file.clone().unwrap().sha256;
    let e = mod_updates::install(&b, &Crucible::new(&ep, &fake, "0"), &InstallRequest { kind: ModKind::Kiln, id: "delta".into(), version_id: vid, sha256: sha, accept_authors: true }, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert!(!has_version(&b, "delta", "2.0.0"));
}

#[test]
fn offline_or_with_crucible_off_nothing_is_asked() {
    let t = tmp("mu-offline");
    let fake = Fake::new();
    let ep = endpoints(&fake.signer.key);
    let ca = Crucible::new(&ep, &fake, "0").with_session(Some(KEY.into()));
    let (a, pid) = creator(&t, &[mod_dir(&t.0.join("src"), "alpha", "1.1.0", &["Ember"], "")]);
    let (pack_id, _) = shared(&a, &pid, &ca);
    fake.s.lock().unwrap().public.insert(pack_id);
    let b = DataDirs::at(t.0.join("player"));
    import(&b, &[mod_dir(&t.0.join("own"), "alpha", "1.0.0", &["Ember"], "")]);
    let provider = CrucibleProvider::new(&b, Crucible::new(&ep, &fake, "0"));

    // offline, nothing found before: no request, no candidate
    let before = fake.sent().len();
    let r = check(&b, &provider, &CheckOptions { offline: true, ..opts() });
    assert_eq!(fake.sent().len(), before);
    assert_eq!(of(&r, "alpha").state, UpdateState::Unsupported);

    // Crucible off in this build (no signing key): no request either, online or not
    let off = Endpoints { keys: Vec::new(), ..ep.clone() };
    let none = CrucibleProvider::new(&b, Crucible::new(&off, &fake, "0"));
    assert!(!none.enabled());
    let r = check(&b, &none, &opts());
    assert_eq!(fake.sent().len(), before);
    assert_eq!(of(&r, "alpha").state, UpdateState::Unsupported);

    // online once: found; offline afterwards: the same answer from what was found, no request; a day later, stale
    let r = check(&b, &provider, &opts());
    assert_eq!(of(&r, "alpha").state, UpdateState::Available);
    let before = fake.sent().len();
    let again = check(&b, &provider, &CheckOptions { offline: true, now: NOW + 60, ..opts() });
    assert_eq!(fake.sent().len(), before);
    assert_eq!((of(&again, "alpha").state, of(&again, "alpha").stale), (UpdateState::Available, false));
    let later = check(&b, &provider, &CheckOptions { offline: true, now: NOW + 3 * 24 * 3600, ..opts() });
    assert_eq!((of(&later, "alpha").state, of(&later, "alpha").stale), (UpdateState::Available, true));
    assert!(of(&later, "alpha").is_consistent());
    // the daily check does not ask again about a mod asked within the day
    check(&b, &provider, &CheckOptions { automatic: true, now: NOW + 120, ..opts() });
    assert_eq!(fake.sent().len(), before);
    // with Crucible off, even what was found before is not shown
    let r = check(&b, &none, &CheckOptions { offline: true, ..opts() });
    assert_eq!(of(&r, "alpha").state, UpdateState::Unsupported);
}
