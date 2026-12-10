//! Source receipts through the real library import: an imported archive binds every entry it gave to the archive's
//! digest, a folder binds nothing, and the coordinator reads a mod's source from the manifest in its library folder.
#![cfg(feature = "zip")]

use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::task::NoProgress;
use kiln_manage::updates::coordinator::{self, CheckOptions};
use kiln_manage::updates::receipt::{self, ReceiptProvider};
use kiln_manage::updates::{Provider, SourceOrigin, UpdateState};
use std::io::Write;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn tmp(tag: &str) -> Tmp {
    let p = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("updates-receipts-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p)
}

fn zip_of(path: &Path, files: &[(&str, &str)]) {
    let mut z = zip::ZipWriter::new(std::fs::File::create(path).unwrap());
    for (name, text) in files {
        z.start_file(*name, zip::write::SimpleFileOptions::default()).unwrap();
        z.write_all(text.as_bytes()).unwrap();
    }
    z.finish().unwrap();
}

fn kiln_manifest(id: &str, version: &str, extra: &str) -> String {
    format!(r#"{{"id": "{id}", "name": "{id}", "version": "{version}", "apiVersion": "0.2"{extra}}}"#)
}

fn by_id<'a>(refs: &'a [LibraryRef], id: &str) -> &'a LibraryRef {
    refs.iter().find(|r| r.id == id).unwrap_or_else(|| panic!("{id} was not imported: {refs:?}"))
}

#[test]
fn an_imported_archive_binds_every_entry_it_gave_and_a_folder_binds_nothing() {
    let t = tmp("import");
    let dirs = DataDirs::at(t.0.join("data"));
    // one zip with two mods: a Kiln mod and a native mod
    let zip = t.0.join("glow-bundle-1.2.0.zip");
    zip_of(&zip, &[
        ("lantern-glow/kiln.mod.json", &kiln_manifest("lantern-glow", "1.2.0", "")),
        ("lantern-glow/notes.txt", "hello"),
        ("glow-native/native.json", r#"{"id": "glow-native", "version": "0.3.0", "dlls": ["glow.dll"]}"#),
        ("glow-native/glow.dll", "not really a dll"),
    ]);
    let digest = kiln_manage::hash::sha256_file(&zip).unwrap().0;
    let report = library::import(&dirs, std::slice::from_ref(&zip), &mut NoProgress).unwrap();
    assert_eq!(report.imported.len(), 2, "{report:?}");
    let (glow, native) = (by_id(&report.imported, "lantern-glow").clone(), by_id(&report.imported, "glow-native").clone());
    assert_eq!((glow.kind, native.kind), (ModKind::Kiln, ModKind::Native));
    let file = receipt::load(&dirs).unwrap();
    assert_eq!(file.receipts.len(), 2);
    for r in [&glow, &native] {
        let x = file.receipt(r).unwrap_or_else(|| panic!("no receipt for {}", r.id));
        assert_eq!((x.provider, x.artifact_sha256.as_deref()), (ReceiptProvider::Local, Some(digest.as_str())), "{}", r.id);
        assert_eq!((x.release_id.as_ref(), x.asset_id.as_ref(), x.file_chain_id.as_ref()), (None, None, None));
        assert_eq!((x.mod_id.as_str(), x.installed_version.as_str()), (r.id.as_str(), r.version.as_str()));
    }
    // the receipt file holds no path of this PC (the import record does; the receipt is about bytes)
    let text = std::fs::read_to_string(receipt::path_of(&dirs)).unwrap();
    assert!(!text.contains(&t.0.display().to_string()) && !text.contains("glow-bundle"), "{text}");

    // a mod copied in as a folder: imported, and nothing is claimed about where its bytes came from
    let folder = t.0.join("src/night-sky");
    std::fs::create_dir_all(&folder).unwrap();
    std::fs::write(folder.join("kiln.mod.json"), kiln_manifest("night-sky", "2.0.0", "")).unwrap();
    let report = library::import(&dirs, std::slice::from_ref(&folder), &mut NoProgress).unwrap();
    let sky = by_id(&report.imported, "night-sky").clone();
    let file = receipt::load(&dirs).unwrap();
    assert!(file.receipt(&sky).is_none(), "a folder import has no archive to bind");
    assert_eq!(file.receipts.len(), 2);

    // the same bytes again in another archive (the same mod zipped by itself): the entry exists already, and its
    // receipt names the archive seen last; the other entry keeps the first archive's digest
    let again = t.0.join("lantern-glow-1.2.0.zip");
    zip_of(&again, &[("lantern-glow/kiln.mod.json", &kiln_manifest("lantern-glow", "1.2.0", "")), ("lantern-glow/notes.txt", "hello")]);
    let digest2 = kiln_manage::hash::sha256_file(&again).unwrap().0;
    assert_ne!(digest, digest2);
    let report = library::import(&dirs, std::slice::from_ref(&again), &mut NoProgress).unwrap();
    assert_eq!((report.imported.len(), report.existing.as_slice()), (0, std::slice::from_ref(&glow)));
    let file = receipt::load(&dirs).unwrap();
    assert_eq!(file.receipt(&glow).unwrap().artifact_sha256.as_deref(), Some(digest2.as_str()));
    assert_eq!(file.receipt(&native).unwrap().artifact_sha256.as_deref(), Some(digest.as_str()));

    // an import still works when the receipts cannot be written (a newer Kiln's file is left alone)
    let newer = r#"{"format": 2, "policyVersion": 9, "receipts": []}"#;
    std::fs::write(receipt::path_of(&dirs), newer).unwrap();
    let third = t.0.join("extra-1.0.0.zip");
    zip_of(&third, &[("extra/kiln.mod.json", &kiln_manifest("extra", "1.0.0", ""))]);
    let report = library::import(&dirs, std::slice::from_ref(&third), &mut NoProgress).unwrap();
    assert_eq!(report.imported.len(), 1);
    assert_eq!(std::fs::read_to_string(receipt::path_of(&dirs)).unwrap(), newer);
}

#[test]
fn an_imported_kiln_package_records_its_archive_receipt_and_target_hash() {
    let t = tmp("kiln-package");
    let dirs = DataDirs::at(t.0.join("data"));
    let pkg = t.0.join("storage-terminal-0.9.2.kiln");
    zip_of(&pkg, &[
        ("kiln.mod.json", &kiln_manifest("storage-terminal", "0.9.2", r#", "updates": {"provider": "github", "repository": "example-org/storage-terminal", "asset": "storage-terminal-{version}.zip"}"#)),
        ("StorageTerminal.dll", "dll bytes"),
    ]);
    let pkg_sha = kiln_manage::hash::sha256_file(&pkg).unwrap().0;
    let report = library::import(&dirs, std::slice::from_ref(&pkg), &mut NoProgress).unwrap();
    assert_eq!(report.imported.len(), 1);
    let r = &report.imported[0];
    let file = receipt::load(&dirs).unwrap();
    let rec = file.receipt(r).expect("importing a .kiln package records a receipt");
    assert_eq!((rec.provider, rec.artifact_sha256.as_deref()), (ReceiptProvider::Local, Some(pkg_sha.as_str())));

    // An enclosing release .zip containing that .kiln records the outer .zip's digest in the receipt
    // while coordinator::targets still sees the verified inner .kiln digest as package_sha256.
    let release_zip = t.0.join("storage-terminal-0.9.2.zip");
    {
        let mut z = zip::ZipWriter::new(std::fs::File::create(&release_zip).unwrap());
        z.start_file("storage-terminal-0.9.2.kiln", zip::write::SimpleFileOptions::default()).unwrap();
        z.write_all(&std::fs::read(&pkg).unwrap()).unwrap();
        z.finish().unwrap();
    }
    let zip_sha = kiln_manage::hash::sha256_file(&release_zip).unwrap().0;
    assert_ne!(zip_sha, pkg_sha);
    let again = library::import(&dirs, std::slice::from_ref(&release_zip), &mut NoProgress).unwrap();
    assert_eq!(again.existing, vec![r.clone()]);
    assert_eq!(receipt::load(&dirs).unwrap().receipt(r).unwrap().artifact_sha256.as_deref(), Some(zip_sha.as_str()));

    let targets = coordinator::targets(&dirs).unwrap();
    let target = targets.iter().find(|x| x.library_ref == *r).unwrap();
    assert_eq!(target.package_sha256.as_deref(), Some(pkg_sha.as_str()));

    // Tampering with <id>.kiln on disk (different bytes, symlink, or missing file) must fail closed (package_sha256 = None).
    let folder = library::path_of(&dirs, r).unwrap();
    let pkg_on_disk = folder.join("storage-terminal.kiln");
    let orig_bytes = std::fs::read(&pkg_on_disk).unwrap();
    std::fs::write(&pkg_on_disk, b"tampered package bytes").unwrap();
    assert_eq!(coordinator::targets(&dirs).unwrap().iter().find(|x| x.library_ref == *r).unwrap().package_sha256, None);
    std::fs::remove_file(&pkg_on_disk).unwrap();
    assert_eq!(coordinator::targets(&dirs).unwrap().iter().find(|x| x.library_ref == *r).unwrap().package_sha256, None);
    #[cfg(unix)]
    {
        let decoy = t.0.join("decoy.kiln");
        std::fs::write(&decoy, &orig_bytes).unwrap();
        std::os::unix::fs::symlink(&decoy, &pkg_on_disk).unwrap();
        assert_eq!(coordinator::targets(&dirs).unwrap().iter().find(|x| x.library_ref == *r).unwrap().package_sha256, None);
        let _ = std::fs::remove_file(&pkg_on_disk);
    }
    let _ = orig_bytes;
}

#[test]
fn the_coordinator_reads_each_mods_source_from_its_library_folder() {
    let t = tmp("targets");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = t.0.join("src");
    let write = |dir: &str, file: &str, text: &str| {
        std::fs::create_dir_all(src.join(dir)).unwrap();
        std::fs::write(src.join(dir).join(file), text).unwrap();
        src.join(dir)
    };
    let folders = vec![
        // declares a GitHub repository
        write("glow", "kiln.mod.json", &kiln_manifest("lantern-glow", "1.2.0", r#", "updates": {"provider": "github", "repository": "example-org/lantern-glow", "asset": "lantern-glow-{version}.zip"}"#)),
        // declares nothing, but has a homepage: no source is guessed from it
        write("plain", "kiln.mod.json", &kiln_manifest("plain", "0.1.0", r#", "url": "https://github.com/example-org/plain""#)),
        // an "updates" Kiln cannot read: the mod is imported like any other, and has no source
        write("broken", "kiln.mod.json", &kiln_manifest("broken", "0.1.0", r#", "updates": {"provider": "github", "repository": "https://github.com/example-org/broken"}"#)),
        // a native mod declares one too
        write("native", "native.json", r#"{"id": "glow-native", "version": "0.3.0", "dlls": ["glow.dll"], "updates": {"provider": "nexus", "gameId": 5811, "modId": 310, "fileChainId": "90310"}}"#),
        // two versions of one mod: the newest is the installed one
        write("old", "kiln.mod.json", &kiln_manifest("twice", "1.0.0", "")),
        write("new", "kiln.mod.json", &kiln_manifest("twice", "1.1.0", r#", "updates": {"provider": "github", "repository": "example-org/twice"}"#)),
    ];
    std::fs::write(src.join("native/glow.dll"), "x").unwrap();
    let report = library::import(&dirs, &folders, &mut NoProgress).unwrap();
    assert_eq!((report.imported.len(), report.skipped.len()), (6, 0), "{report:?}");

    let targets = coordinator::targets(&dirs).unwrap();
    assert_eq!(targets.iter().map(|t| (t.library_ref.id.as_str(), t.library_ref.version.as_str())).collect::<Vec<_>>(),
        [("broken", "0.1.0"), ("lantern-glow", "1.2.0"), ("plain", "0.1.0"), ("twice", "1.1.0"), ("glow-native", "0.3.0")]);
    // no provider is given: a mod with a source is "disabled" (nobody to ask), one without is "unsupported"
    let opts = CheckOptions { offline: true, refresh: false, automatic: false, now: 1_800_000_000, api_version: "0.2.3".into() };
    let r = coordinator::check(&dirs, &[], &opts, &mut NoProgress).unwrap();
    assert_eq!(r.mods.len(), 5);
    let of = |id: &str| r.mods.iter().find(|m| m.library_ref.id == id).unwrap();
    for (id, provider, destination) in [("lantern-glow", Provider::Github, "example-org/lantern-glow"), ("twice", Provider::Github, "example-org/twice"),
        ("glow-native", Provider::Nexus, "enshrouded/310/90310")] {
        let s = of(id);
        let source = s.source.as_ref().unwrap_or_else(|| panic!("{id} has no source"));
        assert_eq!((s.state, source.provider, source.destination.as_str(), source.origin), (UpdateState::Disabled, provider, destination, SourceOrigin::Manifest), "{id}");
    }
    for id in ["plain", "broken"] {
        assert_eq!((of(id).state, of(id).source.as_ref()), (UpdateState::Unsupported, None), "{id}");
    }
    // the sources seen are the accepted ones from now on
    let file = receipt::load(&dirs).unwrap();
    assert_eq!(file.sources.len(), 3);
    assert_eq!(file.source(ModKind::Kiln, "twice").unwrap().identity.destination, "example-org/twice");
}

#[test]
fn launcher_update_policy_bump_preserves_manual_and_manifest_github_sources() {
    use kiln_manage::manifest::{UpdateChannel, UpdatesSpec};
    use kiln_manage::net::fake::{FakeTransport, Reply};
    use kiln_manage::net::Method;
    use kiln_manage::updates::github::{self, GithubProvider};
    use kiln_manage::updates::UnknownReason;

    let t = tmp("policy-upgrade");
    let dirs = DataDirs::at(t.0.join("data"));
    let now = 1_800_000_000;

    // 1. A packaged .kiln mod with a manifest GitHub source.
    let pkg_v1 = t.0.join("ledger-0.8.4.kiln");
    zip_of(&pkg_v1, &[
        ("kiln.mod.json", &kiln_manifest("flamebound-ledger", "0.8.4", r#", "updates": {"provider": "github", "repository": "frostdev-ops/kiln-ledger"}"#)),
        ("Ledger.dll", "v1"),
    ]);
    // 2. A folder Kiln mod with no manifest updates (will get a manual GitHub source).
    let manual_dir = t.0.join("src/custom-tweaks");
    std::fs::create_dir_all(&manual_dir).unwrap();
    std::fs::write(manual_dir.join("kiln.mod.json"), kiln_manifest("custom-tweaks", "1.0.0", "")).unwrap();
    // 3. A manifest GitHub mod overridden by a manual GitHub fork.
    let override_dir = t.0.join("src/forked-mod");
    std::fs::create_dir_all(&override_dir).unwrap();
    std::fs::write(override_dir.join("kiln.mod.json"), kiln_manifest("forked-mod", "1.0.0", r#", "updates": {"provider": "github", "repository": "upstream/forked-mod"}"#)).unwrap();

    let report = library::import(&dirs, &[pkg_v1.clone(), manual_dir, override_dir], &mut NoProgress).unwrap();
    assert_eq!(report.imported.len(), 3);

    let manual_spec = UpdatesSpec::Github {
        repository: "Player-Org/Custom-Tweaks".into(),
        tag_pattern: "rel-{version}".into(),
        asset: Some("custom-tweaks-{version}.zip".into()),
        channel: UpdateChannel::Prerelease,
    };
    let fork_spec = UpdatesSpec::Github {
        repository: "Player-Org/Forked-Mod".into(),
        tag_pattern: "v{version}".into(),
        asset: None,
        channel: UpdateChannel::Stable,
    };
    receipt::set_manual_source(&dirs, ModKind::Kiln, "custom-tweaks", &manual_spec, false, now).unwrap();
    receipt::set_manual_source(&dirs, ModKind::Kiln, "forked-mod", &fork_spec, true, now).unwrap();
    // Accept the manifest source as pre-32.34 did.
    receipt::update(&dirs, |f| {
        f.accept(
            ModKind::Kiln,
            "flamebound-ledger",
            &UpdatesSpec::Github { repository: "frostdev-ops/kiln-ledger".into(), tag_pattern: "v{version}".into(), asset: None, channel: UpdateChannel::Stable },
            SourceOrigin::Manifest,
            now,
        );
        (true, ())
    }).unwrap();

    // Simulate pre-32.34 on-disk files with policyVersion: 2 in both receipts.json and cache.json.
    let mut receipts_json: serde_json::Value = serde_json::from_slice(&std::fs::read(receipt::path_of(&dirs)).unwrap()).unwrap();
    receipts_json["policyVersion"] = serde_json::json!(2);
    for rec in receipts_json["receipts"].as_array_mut().unwrap() {
        rec["policyVersion"] = serde_json::json!(2);
    }
    std::fs::write(receipt::path_of(&dirs), serde_json::to_vec_pretty(&receipts_json).unwrap()).unwrap();
    let old_cache = serde_json::json!({
        "format": 1,
        "entries": {
            "github|player-org/custom-tweaks|rel-{version}|custom-tweaks-{version}.zip|custom-tweaks|prerelease|p2": {
                "provider": "github", "destination": "player-org/custom-tweaks",
                "tagPattern": "rel-{version}", "asset": "custom-tweaks-{version}.zip",
                "modId": "custom-tweaks", "channel": "prerelease", "policyVersion": 2,
                "lastSuccess": now - 60, "lastAttempt": now - 60, "etag": null, "lastModified": null,
                "responseDigest": null, "selectionCoverage": "complete", "nextAllowedAt": null,
                "status": "ok", "reason": null, "failures": 0,
                "receipt": {"version": "1.0.0", "hash": "kdh1:old", "artifactSha256": null, "releaseId": null},
                "selection": null
            }
        },
        "limits": {}
    });
    std::fs::write(kiln_manage::updates::cache::path_of(&dirs), serde_json::to_vec_pretty(&old_cache).unwrap()).unwrap();

    // Startup offline check after upgrading launcher to current POLICY_VERSION (3):
    // cache entries from policyVersion 2 are dropped (state = unknown/not_checked),
    // but EVERY manual and manifest GitHub source + pageUrl MUST remain intact.
    let fake = FakeTransport::new();
    let gh = GithubProvider::new(&dirs, &fake, &github::user_agent());
    let offline = CheckOptions { offline: true, refresh: false, automatic: false, now: now + 300, api_version: "0.2.54".into() };
    let r = coordinator::check(&dirs, &[&gh], &offline, &mut NoProgress).unwrap();
    let of = |r: &coordinator::CheckReport, id: &str| r.mods.iter().find(|m| m.library_ref.id == id).unwrap().clone();

    let s_ledger = of(&r, "flamebound-ledger");
    assert_eq!((s_ledger.state, s_ledger.reason), (UpdateState::Unknown, Some(UnknownReason::NotChecked)));
    let src_ledger = s_ledger.source.as_ref().expect("manifest GitHub source kept after upgrade");
    assert_eq!((src_ledger.provider, src_ledger.destination.as_str(), src_ledger.origin), (Provider::Github, "frostdev-ops/kiln-ledger", SourceOrigin::Manifest));
    assert_eq!(s_ledger.page_url.as_deref(), Some("https://github.com/frostdev-ops/kiln-ledger/releases"));

    let s_manual = of(&r, "custom-tweaks");
    assert_eq!((s_manual.state, s_manual.reason), (UpdateState::Unknown, Some(UnknownReason::NotChecked)));
    let src_manual = s_manual.source.as_ref().expect("manual GitHub source kept after upgrade");
    assert_eq!((src_manual.provider, src_manual.destination.as_str(), src_manual.origin), (Provider::Github, "Player-Org/Custom-Tweaks", SourceOrigin::Manual));
    assert_eq!(src_manual.spec.as_ref(), Some(&manual_spec));
    assert_eq!(s_manual.page_url.as_deref(), Some("https://github.com/Player-Org/Custom-Tweaks/releases"));

    let s_fork = of(&r, "forked-mod");
    let src_fork = s_fork.source.as_ref().expect("manual override kept over manifest after upgrade");
    assert_eq!((src_fork.destination.as_str(), src_fork.origin), ("Player-Org/Forked-Mod", SourceOrigin::Manual));
    assert_eq!(s_fork.page_url.as_deref(), Some("https://github.com/Player-Org/Forked-Mod/releases"));

    // Updating the .kiln mod to v0.8.5 and re-checking still preserves all manual and manifest sources.
    let pkg_v2 = t.0.join("ledger-0.8.5.kiln");
    zip_of(&pkg_v2, &[
        ("kiln.mod.json", &kiln_manifest("flamebound-ledger", "0.8.5", r#", "updates": {"provider": "github", "repository": "frostdev-ops/kiln-ledger"}"#)),
        ("Ledger.dll", "v2"),
    ]);
    library::import(&dirs, std::slice::from_ref(&pkg_v2), &mut NoProgress).unwrap();
    let v2_sha = kiln_manage::hash::sha256_file(&pkg_v2).unwrap().0;
    fake.reply(Method::Get, "https://api.github.com/repos/frostdev-ops/kiln-ledger/releases?per_page=100&page=1",
        Reply::json(200, &serde_json::json!([{"id": 10, "tag_name": "v0.8.5", "draft": false, "prerelease": false,
            "assets": [{"id": 100, "name": "ledger-0.8.5.kiln", "size": 100, "digest": format!("sha256:{v2_sha}")}]}]).to_string()));
    fake.reply(Method::Get, "https://api.github.com/repos/Player-Org/Custom-Tweaks/releases?per_page=100&page=1",
        Reply::json(200, &serde_json::json!([{"id": 20, "tag_name": "rel-1.1.0", "draft": false, "prerelease": true,
            "assets": [{"id": 200, "name": "custom-tweaks-1.1.0.zip", "size": 100}]}]).to_string()));
    fake.reply(Method::Get, "https://api.github.com/repos/Player-Org/Forked-Mod/releases?per_page=100&page=1",
        Reply::json(200, &serde_json::json!([{"id": 30, "tag_name": "v1.2.0", "draft": false, "prerelease": false, "assets": []}]).to_string()));

    let online = CheckOptions { offline: false, refresh: false, automatic: false, now: now + 600, api_version: "0.2.54".into() };
    let r = coordinator::check(&dirs, &[&gh], &online, &mut NoProgress).unwrap();
    assert_eq!(of(&r, "flamebound-ledger").state, UpdateState::Current);
    assert_eq!((of(&r, "custom-tweaks").state, of(&r, "custom-tweaks").candidate_version.as_deref()), (UpdateState::Available, Some("1.1.0")));
    assert_eq!((of(&r, "forked-mod").state, of(&r, "forked-mod").candidate_version.as_deref()), (UpdateState::Available, Some("1.2.0")));
}
