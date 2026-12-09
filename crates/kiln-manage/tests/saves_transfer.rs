// SPDX-License-Identifier: MIT
#![cfg(feature = "zip")]
//! Integration and security tests for portable save & Kiln mod-data export/import (`saves::transfer`).
//! Uses temporary directories exclusively; never touches real player saves.

use kiln_manage::ErrorCode;
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::hash;
use kiln_manage::paths::DataDirs;
use kiln_manage::profile;
use kiln_manage::saves::transfer::{
    self, TRANSFER_FORMAT, TRANSFER_MANIFEST, TransferEntry, TransferManifest, TransferScope,
};
use kiln_manage::saves::{self, BackupReason, SaveDir};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

struct Fixture {
    root: PathBuf,
    dirs: DataDirs,
    install: GameInstall,
    remote: PathBuf,
    local: PathBuf,
}

impl Fixture {
    fn new(name: &str, platform: Platform, steam_id: &str) -> Self {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        let root = std::env::temp_dir().join(format!(
            "kiln-saves-transfer-{name}-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let _ = std::fs::remove_dir_all(&root);
        let dirs = DataDirs::at(root.join("data"));
        let game = root.join("game");
        let remote = root.join(format!("steam/userdata/{steam_id}/1203620/remote"));
        let local = root.join("prefix/drive_c/users/steamuser/Saved Games/keen games/Enshrouded");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        std::fs::write(game.join("enshrouded.exe"), b"MZ").unwrap();
        std::fs::create_dir_all(&remote).unwrap();
        std::fs::create_dir_all(&local).unwrap();
        let install = GameInstall {
            id: format!("client-{name}"),
            kind: GameKind::Client,
            path: game,
            exe: "enshrouded.exe".into(),
            app_id: kiln_manage::CLIENT_APP_ID,
            library: None,
            platform,
            prefix: Some(root.join("prefix")),
            build_id: None,
            exe_sha256: None,
            steam_flavor: None,
            path_mode: PathMode::Copy,
            source: "manual".into(),
        };
        Self {
            root,
            dirs,
            install,
            remote,
            local,
        }
    }

    fn save_dirs(&self, steam_id: &str) -> Vec<SaveDir> {
        vec![
            SaveDir {
                label: format!("steam-{steam_id}"),
                path: self.remote.clone(),
                steam_id: Some(steam_id.to_string()),
                recursive: false,
            },
            SaveDir {
                label: "local".into(),
                path: self.local.clone(),
                steam_id: None,
                recursive: true,
            },
        ]
    }

    fn put(&self, path: &Path, bytes: &[u8]) {
        if let Some(p) = path.parent() {
            std::fs::create_dir_all(p).unwrap();
        }
        std::fs::write(path, bytes).unwrap();
    }
}

impl Drop for Fixture {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.root);
    }
}

fn manifest_sha(entries: &[TransferEntry]) -> String {
    let mut rows: Vec<(&str, &str, &str, &str, u64, &str)> = entries
        .iter()
        .map(|e| {
            (
                e.category.as_str(),
                e.dir.as_str(),
                e.archive_path.as_str(),
                e.rel.as_str(),
                e.size,
                e.sha256.as_str(),
            )
        })
        .collect();
    rows.sort();
    let mut buf = String::new();
    for (category, dir, archive_path, rel, size, sha) in rows {
        buf.push_str(&format!("{category}|{dir}|{archive_path}|{rel}|{size}|{sha}\n"));
    }
    hash::sha256_hex(buf.as_bytes())
}

fn build_transfer_zip(zip_path: &Path, scope: TransferScope, files: &[(&str, &str, &str, &str, &[u8])]) {
    let f = std::fs::File::create(zip_path).unwrap();
    let mut w = zip::ZipWriter::new(f);
    let opts = zip::write::SimpleFileOptions::default().compression_method(zip::CompressionMethod::Deflated);
    let mut entries = Vec::new();
    for &(zip_name, category, dir, rel, data) in files {
        w.start_file(zip_name, opts).unwrap();
        w.write_all(data).unwrap();
        let archive_path = zip_name.replace('\\', "/");
        entries.push(TransferEntry {
            category: category.to_string(),
            dir: dir.to_string(),
            archive_path,
            rel: rel.to_string(),
            size: data.len() as u64,
            sha256: hash::sha256_hex(data),
        });
    }
    let m = TransferManifest {
        format: TRANSFER_FORMAT,
        scope,
        created: "2026-12-09T12:00:00Z".into(),
        source_os: "windows".into(),
        source_platform: Platform::Windows,
        source_game_id: "src-win".into(),
        kiln_version: Some("0.2.0-dev".into()),
        profile: None,
        files: entries.len() as u32,
        bytes: entries.iter().map(|e| e.size).sum(),
        manifest_sha256: manifest_sha(&entries),
        entries,
    };
    w.start_file(TRANSFER_MANIFEST, opts).unwrap();
    w.write_all(&serde_json::to_vec_pretty(&m).unwrap()).unwrap();
    w.finish().unwrap();
}

#[test]
fn export_kiln_only_and_import_onto_clean_and_populated_target_with_safety_backup() {
    let src = Fixture::new("kiln-only-src", Platform::Windows, "111111");
    let prof = profile::create(&src.dirs, "Deck Ready", None).unwrap();
    profile::activate(&src.dirs, &prof.id, &src.install).unwrap();

    // Populate Kiln character + world mod data across all 5 Kiln save-data roots
    let char_guid = "00112233445566778899aabbccddeeff";
    let world_guid = "abcdef01-2345-6789-abcd-ef0123456789";
    src.put(
        &src.install.path.join(format!("kiln/data/characters/{char_guid}.json")),
        b"{\"mods\":{\"bag\":2}}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/characters/{char_guid}.json.prev")),
        b"{\"mods\":{\"bag\":1}}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/worlds/{world_guid}/manifests/7.json")),
        b"{\"gen\":7}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/worlds/{world_guid}/blobs/ab/deadbeef.json")),
        b"{\"blob\":true}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/worldtables/worlds/{world_guid}.json")),
        b"{\"materials\":[\"ash\"]}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/kiln.build/regions/{world_guid}.json")),
        b"{\"chunks\":[1]}",
    );
    src.put(
        &src.install.path.join(format!("kiln/data/kiln.terrain/{world_guid}/witness.bin")),
        b"TERRAIN-WITNESS",
    );
    // Also create vanilla saves on source (must NOT be included in KilnOnly export)
    src.put(&src.remote.join("world0.ksd"), b"VANILLA-WORLD");
    src.put(&src.remote.join("character0.ksd"), b"VANILLA-CHAR");

    let src_saves = src.save_dirs("111111");
    let summary = transfer::transfer_summary_in(&src.dirs, &src.install, &src_saves).unwrap();
    assert_eq!(summary.character_data_files, 2);
    assert_eq!(summary.world_data_files, 5);
    assert_eq!(summary.vanilla_save_files, 2);
    assert!(summary.steam_cloud);
    assert_eq!(summary.profile.as_ref().map(|p| p.name.as_str()), Some("Deck Ready"));

    let bundle_zip = src.root.join("out/kiln-mod-data.zip");
    let exported = transfer::export_transfer_in(
        &src.dirs,
        &src.install,
        &src_saves,
        &bundle_zip,
        TransferScope::KilnOnly,
        &|| Ok(false),
    )
    .unwrap();
    assert_eq!(exported.scope, TransferScope::KilnOnly);
    assert_eq!(exported.files, 7);
    assert_eq!(exported.character_data_files, 2);
    assert_eq!(exported.world_data_files, 5);
    assert_eq!(exported.vanilla_save_files, 0);

    // Verify zip only has portable forward-slash paths and NO vanilla save files
    {
        let mut za = zip::ZipArchive::new(std::fs::File::open(&bundle_zip).unwrap()).unwrap();
        let names: Vec<String> = (0..za.len())
            .map(|i| za.by_index_raw(i).unwrap().name().unwrap().to_string())
            .collect();
        assert!(names.contains(&TRANSFER_MANIFEST.to_string()));
        assert!(!names.iter().any(|n| n.starts_with("saves/") || n.contains('\\')));
    }

    // 1. Import onto CLEAN target (e.g. Steam Deck where Steam Cloud already synced vanilla world0/char0)
    let clean = Fixture::new("kiln-only-clean", Platform::Proton, "111111");
    clean.put(&clean.remote.join("world0.ksd"), b"CLOUD-SYNCED-WORLD");
    let clean_saves = clean.save_dirs("111111");

    let preview_clean = transfer::inspect_transfer_in(&clean.install, &clean_saves, &bundle_zip).unwrap();
    assert_eq!(preview_clean.format, TRANSFER_FORMAT);
    assert_eq!(preview_clean.scope, TransferScope::KilnOnly);
    assert_eq!(preview_clean.character_data_files, 2);
    assert_eq!(preview_clean.world_data_files, 5);
    assert_eq!(preview_clean.vanilla_save_files, 0);
    assert_eq!(preview_clean.overwrite_count, 0);
    assert!(!preview_clean.steam_cloud_warning);
    assert!(preview_clean.cross_platform); // Windows source -> Proton target

    let imported_clean = transfer::import_transfer_in(
        &clean.dirs,
        &clean.install,
        &clean_saves,
        &bundle_zip,
        false,
        &|| Ok(false),
    )
    .unwrap();
    assert_eq!(imported_clean.imported_files, 7);
    assert_eq!(imported_clean.overwritten_files, 0);
    assert!(imported_clean.backup_id.is_none());
    assert_eq!(
        std::fs::read(clean.install.path.join(format!("kiln/data/characters/{char_guid}.json"))).unwrap(),
        b"{\"mods\":{\"bag\":2}}"
    );
    assert_eq!(
        std::fs::read(clean.install.path.join(format!("kiln/data/worlds/{world_guid}/manifests/7.json"))).unwrap(),
        b"{\"gen\":7}"
    );
    assert_eq!(
        std::fs::read(clean.install.path.join(format!("kiln/data/kiln.terrain/{world_guid}/witness.bin"))).unwrap(),
        b"TERRAIN-WITNESS"
    );
    assert_eq!(
        std::fs::read(clean.remote.join("world0.ksd")).unwrap(),
        b"CLOUD-SYNCED-WORLD",
        "Kiln-only import must not touch vanilla saves"
    );

    // 2. Import onto POPULATED target: refuses without allow_overwrite, then creates safety backup on overwrite!
    let populated = Fixture::new("kiln-only-populated", Platform::Proton, "111111");
    let old_char = b"{\"mods\":{\"bag\":99,\"old\":true}}";
    let old_world = b"{\"gen\":999}";
    let target_char = populated.install.path.join(format!("kiln/data/characters/{char_guid}.json"));
    let target_world = populated.install.path.join(format!("kiln/data/worlds/{world_guid}/manifests/7.json"));
    populated.put(&target_char, old_char);
    populated.put(&target_world, old_world);
    populated.put(&populated.remote.join("world0.ksd"), b"EXISTING-WORLD");
    let pop_saves = populated.save_dirs("111111");

    let preview_pop = transfer::inspect_transfer_in(&populated.install, &pop_saves, &bundle_zip).unwrap();
    assert_eq!(preview_pop.overwrite_count, 2);
    assert_eq!(
        preview_pop.overwrite_files,
        vec![
            format!("kiln/data/characters/{char_guid}.json"),
            format!("kiln/data/worlds/{world_guid}/manifests/7.json"),
        ]
    );

    let conflict = transfer::import_transfer_in(
        &populated.dirs,
        &populated.install,
        &pop_saves,
        &bundle_zip,
        false,
        &|| Ok(false),
    )
    .unwrap_err();
    assert_eq!(conflict.code, ErrorCode::Conflict);
    assert_eq!(std::fs::read(&target_char).unwrap(), old_char);

    let overwritten = transfer::import_transfer_in(
        &populated.dirs,
        &populated.install,
        &pop_saves,
        &bundle_zip,
        true,
        &|| Ok(false),
    )
    .unwrap();
    assert_eq!(overwritten.overwritten_files, 2);
    let backup_id = overwritten.backup_id.expect("automatic pre-import safety backup must exist");

    // Verify new files are in place
    assert_eq!(std::fs::read(&target_char).unwrap(), b"{\"mods\":{\"bag\":2}}");
    assert_eq!(std::fs::read(&target_world).unwrap(), b"{\"gen\":7}");

    // Verify safety backup exists and holds the pre-import files, and restoring it brings them back!
    let backups = saves::backups(&populated.dirs, &populated.install).unwrap();
    let safety = backups.iter().find(|b| b.id == backup_id).unwrap();
    assert_eq!(safety.reason, BackupReason::Restore);
    let restore_dirs = saves::with_kiln_world_dirs(&populated.install, &pop_saves);
    saves::restore_to(&populated.dirs, &populated.install, &restore_dirs, &backup_id).unwrap();
    assert_eq!(std::fs::read(&target_char).unwrap(), old_char);
    assert_eq!(std::fs::read(&target_world).unwrap(), old_world);
}

#[test]
fn export_full_bundle_and_round_trip_across_platforms_and_steam_ids() {
    let src = Fixture::new("full-src", Platform::Windows, "111111");
    let world_guid = "11223344-5566-7788-99aa-bbccddeeff00";
    src.put(&src.remote.join("world0.ksd"), b"SV2C-WORLD0");
    src.put(&src.remote.join("character0.ksd"), b"SV2C-CHAR0");
    src.put(&src.remote.join("global.ksd"), b"MACHINE-SPECIFIC-GLOBAL");
    src.put(&src.remote.join("user_settings.json"), b"{\"res\":\"4k\"}");
    src.put(&src.local.join("0/character1.ksd"), b"SV2C-LOCAL-CHAR1");
    src.put(
        &src.install.path.join(format!("kiln/data/worlds/{world_guid}/manifests/3.json")),
        b"{\"gen\":3}",
    );
    src.put(
        &src.install.path.join("kiln/data/characters/aabbccdd.json"),
        b"{\"mods\":{\"x\":1}}",
    );

    let full_zip = src.root.join("full-wipe-recovery.zip");
    let src_saves = src.save_dirs("111111");
    let exported = transfer::export_transfer_in(
        &src.dirs,
        &src.install,
        &src_saves,
        &full_zip,
        TransferScope::Full,
        &|| Ok(false),
    )
    .unwrap();
    assert_eq!(exported.scope, TransferScope::Full);
    assert_eq!(exported.character_data_files, 1);
    assert_eq!(exported.world_data_files, 1);
    assert_eq!(exported.vanilla_save_files, 3);
    assert_eq!(exported.files, 5);

    // Import onto target with DIFFERENT Steam ID and target machine settings preserved
    let dst = Fixture::new("full-dst", Platform::Proton, "999999");
    dst.put(&dst.remote.join("global.ksd"), b"DECK-GLOBAL");
    dst.put(&dst.remote.join("user_settings.json"), b"{\"res\":\"1280x800\"}");
    let dst_saves = dst.save_dirs("999999");

    let preview = transfer::inspect_transfer_in(&dst.install, &dst_saves, &full_zip).unwrap();
    assert_eq!(preview.scope, TransferScope::Full);
    assert_eq!(preview.vanilla_save_files, 3);
    assert_eq!(preview.overwrite_count, 0);
    assert!(preview.steam_cloud_warning);

    let imported = transfer::import_transfer_in(
        &dst.dirs,
        &dst.install,
        &dst_saves,
        &full_zip,
        false,
        &|| Ok(false),
    )
    .unwrap();
    assert_eq!(imported.imported_files, 5);
    assert!(imported.steam_cloud_warning);
    assert_eq!(std::fs::read(dst.remote.join("world0.ksd")).unwrap(), b"SV2C-WORLD0");
    assert_eq!(std::fs::read(dst.remote.join("character0.ksd")).unwrap(), b"SV2C-CHAR0");
    assert_eq!(dst.local.join("0/character1.ksd").is_file(), true);
    assert_eq!(std::fs::read(dst.local.join("0/character1.ksd")).unwrap(), b"SV2C-LOCAL-CHAR1");
    assert_eq!(
        std::fs::read(dst.install.path.join(format!("kiln/data/worlds/{world_guid}/manifests/3.json"))).unwrap(),
        b"{\"gen\":3}"
    );
    assert_eq!(
        std::fs::read(dst.install.path.join("kiln/data/characters/aabbccdd.json")).unwrap(),
        b"{\"mods\":{\"x\":1}}"
    );
    assert_eq!(std::fs::read(dst.remote.join("global.ksd")).unwrap(), b"DECK-GLOBAL");
    assert_eq!(
        std::fs::read(dst.remote.join("user_settings.json")).unwrap(),
        b"{\"res\":\"1280x800\"}"
    );
}

#[test]
fn cross_platform_backslash_zip_entries_normalize_and_import_cleanly() {
    let dst = Fixture::new("backslash", Platform::Proton, "111111");
    let zip_path = dst.root.join("win-repacked.zip");
    build_transfer_zip(
        &zip_path,
        TransferScope::Full,
        &[
            ("kiln\\data\\characters\\hero.json", "kiln-characters", "kiln-characters", "hero.json", b"{\"hp\":10}"),
            ("kiln\\data\\worlds\\w1\\manifests\\1.json", "kiln-worlds", "kiln-worlds", "w1/manifests/1.json", b"{\"g\":1}"),
            ("saves\\local\\0\\character0.ksd", "save", "local", "0/character0.ksd", b"CHAR0"),
        ],
    );

    let saves = dst.save_dirs("111111");
    let preview = transfer::inspect_transfer_in(&dst.install, &saves, &zip_path).unwrap();
    assert_eq!(preview.total_files, 3);
    let res = transfer::import_transfer_in(&dst.dirs, &dst.install, &saves, &zip_path, false, &|| Ok(false)).unwrap();
    assert_eq!(res.imported_files, 3);
    assert_eq!(std::fs::read(dst.install.path.join("kiln/data/characters/hero.json")).unwrap(), b"{\"hp\":10}");
    assert_eq!(std::fs::read(dst.install.path.join("kiln/data/worlds/w1/manifests/1.json")).unwrap(), b"{\"g\":1}");
    assert_eq!(std::fs::read(dst.local.join("0/character0.ksd")).unwrap(), b"CHAR0");
}

#[test]
fn security_rejects_zip_slip_absolute_symlink_reparse_executables_tampered_and_corrupt() {
    let dst = Fixture::new("security", Platform::Proton, "111111");
    let saves = dst.save_dirs("111111");
    let opts = zip::write::SimpleFileOptions::default().compression_method(zip::CompressionMethod::Deflated);

    // 1. Zip-slip traversal
    let slip = dst.root.join("slip.zip");
    {
        let mut w = zip::ZipWriter::new(std::fs::File::create(&slip).unwrap());
        w.start_file("../../outside.json", opts).unwrap();
        w.write_all(b"evil").unwrap();
        w.finish().unwrap();
    }
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &slip).unwrap_err().code,
        ErrorCode::Refused
    );
    assert!(!dst.root.join("outside.json").exists());

    // 2. Absolute path
    let abs = dst.root.join("abs.zip");
    {
        let mut w = zip::ZipWriter::new(std::fs::File::create(&abs).unwrap());
        w.start_file("/etc/passwd", opts).unwrap();
        w.write_all(b"evil").unwrap();
        w.finish().unwrap();
    }
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &abs).unwrap_err().code,
        ErrorCode::Refused
    );

    // 3. Symlink entry
    let sym = dst.root.join("symlink.zip");
    {
        let mut w = zip::ZipWriter::new(std::fs::File::create(&sym).unwrap());
        w.add_symlink("kiln/data/characters/link.json", "../../secret.txt", opts).unwrap();
        w.finish().unwrap();
    }
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &sym).unwrap_err().code,
        ErrorCode::Refused
    );

    // 4. Windows reparse point attribute (0x400) in zip external attributes
    let reparse = dst.root.join("reparse.zip");
    build_transfer_zip(
        &reparse,
        TransferScope::KilnOnly,
        &[("kiln/data/characters/c.json", "kiln-characters", "kiln-characters", "c.json", b"{}")],
    );
    {
        use std::io::{Read, Seek, SeekFrom, Write as _};
        let mut f = std::fs::OpenOptions::new().read(true).write(true).open(&reparse).unwrap();
        let central_start = {
            let mut z = zip::ZipArchive::new(f.try_clone().unwrap()).unwrap();
            z.by_index_raw(0).unwrap().central_header_start()
        };
        f.seek(SeekFrom::Start(central_start + 38)).unwrap();
        let mut attrs = [0u8; 4];
        f.read_exact(&mut attrs).unwrap();
        let updated = u32::from_le_bytes(attrs) | 0x400;
        f.seek(SeekFrom::Start(central_start + 38)).unwrap();
        f.write_all(&updated.to_le_bytes()).unwrap();
    }
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &reparse).unwrap_err().code,
        ErrorCode::Refused
    );

    // 5. Unexpected DLL / EXE inside archive (even if listed in forged manifest!)
    for (bad_zip_name, cat, dir, rel, scope) in [
        ("mods/evil.dll", "kiln-characters", "kiln-characters", "evil.dll", TransferScope::KilnOnly),
        ("kiln/data/worlds/w1/evil.dll", "kiln-worlds", "kiln-worlds", "w1/evil.dll", TransferScope::KilnOnly),
        ("kiln/data/characters/evil.exe", "kiln-characters", "kiln-characters", "evil.exe", TransferScope::KilnOnly),
        ("saves/steam-111111/evil.exe", "save", "steam-111111", "evil.exe", TransferScope::Full),
        ("saves/steam-111111/world0.ksd", "save", "steam-111111", "world0.ksd", TransferScope::KilnOnly),
    ] {
        let p = dst.root.join("bad-entry.zip");
        build_transfer_zip(&p, scope, &[(bad_zip_name, cat, dir, rel, b"MZ-PAYLOAD")]);
        let err = transfer::inspect_transfer_in(&dst.install, &saves, &p).unwrap_err();
        assert_eq!(err.code, ErrorCode::Refused, "expected Refused for {bad_zip_name}");
    }

    // 6. Tampered content / forged manifest hash mismatch
    let tampered = dst.root.join("tampered.zip");
    {
        let mut w = zip::ZipWriter::new(std::fs::File::create(&tampered).unwrap());
        let data = b"tampered-bytes";
        w.start_file("kiln/data/characters/c.json", opts).unwrap();
        w.write_all(data).unwrap();
        let entry = TransferEntry {
            category: "kiln-characters".into(),
            dir: "kiln-characters".into(),
            archive_path: "kiln/data/characters/c.json".into(),
            rel: "c.json".into(),
            size: data.len() as u64,
            sha256: "0".repeat(64),
        };
        let m = TransferManifest {
            format: TRANSFER_FORMAT,
            scope: TransferScope::KilnOnly,
            created: "2026-12-09T12:00:00Z".into(),
            source_os: "linux".into(),
            source_platform: Platform::Proton,
            source_game_id: "g".into(),
            kiln_version: None,
            profile: None,
            files: 1,
            bytes: data.len() as u64,
            manifest_sha256: manifest_sha(std::slice::from_ref(&entry)),
            entries: vec![entry],
        };
        w.start_file(TRANSFER_MANIFEST, opts).unwrap();
        w.write_all(&serde_json::to_vec(&m).unwrap()).unwrap();
        w.finish().unwrap();
    }
    assert_eq!(
        transfer::import_transfer_in(&dst.dirs, &dst.install, &saves, &tampered, true, &|| Ok(false))
            .unwrap_err()
            .code,
        ErrorCode::HashMismatch
    );
    assert!(!dst.install.path.join("kiln/data/characters/c.json").exists());

    // 7. Missing manifest
    let no_manifest = dst.root.join("no-manifest.zip");
    {
        let mut w = zip::ZipWriter::new(std::fs::File::create(&no_manifest).unwrap());
        w.start_file("kiln/data/characters/c.json", opts).unwrap();
        w.write_all(b"{}").unwrap();
        w.finish().unwrap();
    }
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &no_manifest).unwrap_err().code,
        ErrorCode::Schema
    );

    // 8. Corrupt non-zip file
    let corrupt = dst.root.join("corrupt.zip");
    std::fs::write(&corrupt, b"not-a-zip-at-all").unwrap();
    assert_eq!(
        transfer::inspect_transfer_in(&dst.install, &saves, &corrupt).unwrap_err().code,
        ErrorCode::Parse
    );
}

#[test]
fn running_game_refuses_export_and_import() {
    let fx = Fixture::new("running", Platform::Proton, "111111");
    fx.put(&fx.install.path.join("kiln/data/characters/c.json"), b"{\"v\":1}");
    let saves = fx.save_dirs("111111");
    let zip_path = fx.root.join("running.zip");

    let exp_err = transfer::export_transfer_in(
        &fx.dirs,
        &fx.install,
        &saves,
        &zip_path,
        TransferScope::KilnOnly,
        &|| Ok(true),
    )
    .unwrap_err();
    assert_eq!(exp_err.code, ErrorCode::GameRunning);
    assert!(!zip_path.exists());

    // Export while stopped, then refuse import while running
    transfer::export_transfer_in(
        &fx.dirs,
        &fx.install,
        &saves,
        &zip_path,
        TransferScope::KilnOnly,
        &|| Ok(false),
    )
    .unwrap();
    let imp_err = transfer::import_transfer_in(
        &fx.dirs,
        &fx.install,
        &saves,
        &zip_path,
        true,
        &|| Ok(true),
    )
    .unwrap_err();
    assert_eq!(imp_err.code, ErrorCode::GameRunning);
}
