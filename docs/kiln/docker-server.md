# Docker Dedicated Server

Run a Kiln-modded Enshrouded dedicated server in Docker with coordinated SteamCMD/Kiln updates, safe mod/config syncing, atomic backups, and opt-in Kilnwarden.

- Image: `registry.frostdev.io/kiln/server:latest` (mirror: `ghcr.io/frostdev-ops/kiln-server:latest`)
- Tags: `latest`, `dev`, `beta`, and pinned release tags such as `0.2.0-dev.32.33`
- Base stack: Ubuntu 24.04, SteamCMD, pinned `GE-Proton11-11` Wine (`Graphics=null`), [`kilnctl`](kilnctl.md), and the Kiln server runtime

Enshrouded's own game files (`enshrouded_server.exe` and `.kfc`) are never baked into the container image. SteamCMD downloads and updates app `2278520` inside your persistent `/data` mount at runtime.

## Quick start (Docker Compose)

Copy [`docker/server/compose.yml`](../../docker/server/compose.yml) and [`docker/server/.env.example`](../../docker/server/.env.example) into a folder on your host:

```bash
cp docker/server/compose.yml compose.yml
cp docker/server/.env.example .env
mkdir -p data
docker compose up -d
docker compose logs -f
```

On first start, the container:

1. Drops root privileges to `PUID:PGID` (default `1000:1000`) via `gosu`.
2. Checks Kiln's release feed and build packs, then installs Enshrouded (`2278520`) via SteamCMD into `/data/server`.
3. Deploys Kiln into `/data/server`, initializes the headless Wine prefix in `/data/prefix`, and runs `kilnctl preflight`.
4. Syncs `/data/config`, `/data/mods`, any configured modpack, and optional Kilnwarden.
5. Starts the server via `kilnctl run` with UDP ports `15636` (game) and `15637` (query).

## Volume layout

Mount a single `./data:/data` volume, or mount individual subdirectories under `/data`:

| Container path | Purpose |
|---|---|
| `/data/server` | SteamCMD install of app `2278520`, Kiln runtime, `savegame/`, and `logs/` |
| `/data/mods` | Drop `.kiln` packages, `.zip` archives, or unpacked mod folders here |
| `/data/config` | Optional `enshrouded_server.json`, `kiln.json`, or per-mod config files |
| `/data/backups` | Timestamped `.tar.zst` (or `.tar.gz`) archives + `.manifest.json` metadata |
| `/data/prefix` | Persistent headless Wine prefix (initialized automatically) |
| `/data/state` | Sync manifests, staged Kiln downloads, manager socket, and Kilnwarden generated credentials |

### Dropping mods and configs without exposing `/data/server`

You can expose `/data/mods` and `/data/config` over SFTP/SMB separately from `/data/server`:

- Supported entries in `/data/mods`: `.kiln` files, mod `.zip` archives (including zips wrapping a single `.kiln`, `kiln.mod.json`, `mod.json`, `native.json`, `pack.toml`, or `.dll` plugins), unpacked mod folders, or explicit kind subfolders (`kiln/`, `native/`, `plugins/`, `eml/`, `emf/`, `mods/`, `shroudlink/`).
- Manifest tracking removes mods from `/data/server` when you delete them from `/data/mods`. Symlinks and zip path traversals are rejected.
- Files in `/data/config` sync into `/data/server/kiln/` (`kiln.json` maps to `kiln/kiln.json`; other files map under `kiln/config/`). Deleting a config from `/data/config` removes only files managed by the config syncer and never deletes `kiln/kiln.json` or `kiln/data/` world saves.

## Coordinated updates (SteamCMD + Kiln)

Game patches often change native offsets before Kiln finishes testing build support. By default (`KILN_HOLD_UNSUPPORTED_GAME_UPDATE=true`):

1. The container checks Kiln's update feed (`frostdev.io/kiln/status/feed.json`) and build packs (`downloads/packs/index.json`) first, updating `kilnctl`, the Kiln runtime, and build packs whenever a newer release exists.
2. It queries SteamCMD (`+app_info_print 2278520 +quit`) for the public branch `buildid` without touching live game files.
3. If the remote Steam `buildid` matches a verified build in Kiln's server build support or published build packs:
   - stops the running server cleanly (if running),
   - creates a pre-update backup (`BACKUP_BEFORE_UPDATE=true`),
   - runs SteamCMD `app_update 2278520 validate`,
   - runs `kilnctl deploy`, `kilnctl build-packs`, and `kilnctl preflight`, then starts back up.
4. If the new Steam `buildid` does not have verified Kiln support yet and `KILN_HOLD_UNSUPPORTED_GAME_UPDATE=true`:
   - the Enshrouded game update is held,
   - a warning is logged with the local build ID and pending Steam build ID,
   - the server keeps running safely on the current working modded build and retries automatically on the next update check (`UPDATE_CRON` / `UPDATE_CHECK_INTERVAL_MIN` / restart).

On a brand-new empty `/data` mount with no local `enshrouded_server.exe`, initial installation always runs cleanly and logs if build support is still pending. To intentionally override the hold on an existing server, set `KILN_HOLD_UNSUPPORTED_GAME_UPDATE=false` or `ALLOW_UNVERIFIED_GAME_BUILD=true` (when `KILN_POLICY` is unset, `ALLOW_UNVERIFIED_GAME_BUILD=true` also sets `policy = "any"` in the generated `kilnctl` instance config).

## Server configuration (`enshrouded_server.json`)

`SERVER_CONFIG_MODE` controls how `/data/server/enshrouded_server.json` is managed:

- `merge` (default): keeps existing settings edited in-game or via Kilnwarden, merges `/data/config/enshrouded_server.json` whenever you edit it, and applies any explicit environment variables (`SERVER_NAME`, `SERVER_SLOT_COUNT`, `QUERY_PORT`, `SERVER_PASSWORD`, `USER_GROUPS`, `GAME_SETTINGS_*`).
- `env`: regenerates managed keys from environment variables on every start while preserving unmanaged fields.
- `file`: treats `/data/config/enshrouded_server.json` as authoritative and leaves it completely untouched by environment variables.

### User groups and game settings via env

- `SERVER_PASSWORD`: sets the password on the `Friend` group (and creates standard `Admin`/`Friend`/`Guest`/`Visitor` groups on first run if missing).
- `USER_GROUPS`: optional JSON array to replace `userGroups` directly.
- `GAME_SETTINGS_PRESET`: `Default`, `Relaxed`, `Hard`, `Survival`, `Custom`, etc.
- `GAME_SETTINGS_<KEY>`: maps snake case keys into `gameSettings` camelCase booleans, numbers, or strings (for example `GAME_SETTINGS_PLAYER_HEALTH_FACTOR=1.5`). Keys ending in `_MINUTES` automatically convert to Enshrouded nanoseconds (`dayTimeDuration`, `nightTimeDuration`, `fromHungerToStarving`).

## Modpacks and opt-in Kilnwarden

### Crucible or `.kilnpack` modpacks

Set `KILN_MODPACK_URL` to a `.kilnpack` HTTPS URL, a mounted file path under `/data`, or a Crucible pack code/link (`23AB-CDEF`, `kiln://crucible/...`, or `https://frostdev.io/kiln/crucible/...`). Set `KILN_MODPACK_SYNC=on_start` (apply when changed, default), `always` (re-apply every start), or `off`. Optional mod switches use `KILN_MODPACK_OPTIONAL="mod_a=on,mod_b=off"`.

### Opt-in Kilnwarden web panel

`KILNWARDEN_ENABLED` defaults to `false`. When set to `true`:

1. Downloads and installs the latest (or `KILNWARDEN_VERSION`) server release of `frostdev-ops/kilnwarden`.
2. Writes `kiln/data/kilnwarden/settings.json` using `KILNWARDEN_PORT` (default `8080`) and `KILNWARDEN_BIND` (default `0.0.0.0`).
3. Provisions the initial `owner` account (`KILNWARDEN_USERNAME`, default `admin`) in `accounts.json` using PBKDF2-SHA256 (`600000` iterations). If `KILNWARDEN_PASSWORD` is not set, a secure random password is generated once and written with `0600` permissions to `/data/state/kilnwarden-password.txt`.

> Expose `8080/tcp` only over `127.0.0.1` (the Compose default), a VPN/WireGuard network, or a TLS reverse proxy when `KILNWARDEN_ENABLED=true`.

## Atomic backups and restore

Backups archive both `savegame/` (from `saveDirectory` in `enshrouded_server.json`) and `kiln/data/` together using `tar` + `zstd` (default) or `gzip`, accompanied by a `.manifest.json` recording `timestamp`, `reason`, `gameBuild`, `kilnVersion`, `archiveSha256`, and included roots.

- Scheduled interval: `BACKUP_CRON="0 */4 * * *"` (`BACKUP_ENABLED=true`).
- Lifecycle hooks: `BACKUP_ON_START=false`, `BACKUP_BEFORE_UPDATE=true`, `BACKUP_ON_STOP=true`.
- Retention: `BACKUP_KEEP=20` keeps the newest 20 managed archives and never touches unrelated files.

Manual commands from the host:

```bash
docker exec kiln-enshrouded kiln-backup
docker exec kiln-enshrouded kiln-backup list
docker stop kiln-enshrouded
docker compose run --rm --entrypoint /usr/local/bin/kiln-backup enshrouded --offline restore /data/backups/enshrouded-kiln-....tar.zst
```

## Migrating from `mornedhels/enshrouded-server`

If you already run `mornedhels/enshrouded-server` with an existing data volume:

1. Stop and back up your existing container and save folder.
2. Copy or move your server directory (`enshrouded_server.exe`, `savegame/`, `enshrouded_server.json`) into `./data/server/`, or place your custom `enshrouded_server.json` into `./data/config/enshrouded_server.json`.
3. Keep your existing `PUID`, `PGID`, `GAME_PORT`, `QUERY_PORT`, `SERVER_NAME`, `SERVER_SLOT_COUNT`, `SERVER_PASSWORD`, and `BACKUP_CRON` environment variables. If you mount an existing `enshrouded_server.json`, `SERVER_CONFIG_MODE=merge` preserves all existing `gameSettings` and `userGroups`.
4. Start the container with `docker compose up -d`. Kiln automatically deploys onto the existing server directory without wiping `savegame/` or `enshrouded_server.json`.

## Kernel `ntsync` performance boost (Linux 6.14+)

If your Docker host runs Linux 6.14 or newer with the `ntsync` kernel module loaded (`/dev/ntsync` present), uncomment `devices: ["/dev/ntsync:/dev/ntsync"]` in `compose.yml`. When the container detects read/write access to `/dev/ntsync`, it automatically sets `require_ntsync = true` in the generated `kilnctl` instance config; otherwise it falls back cleanly with `require_ntsync = false` unless `REQUIRE_NTSYNC=true` is explicitly forced.

## Day-to-day CLI helpers

All wrappers drop privileges to `PUID:PGID` cleanly when invoked via `docker exec`:

| Command | Action |
|---|---|
| `docker exec kiln-enshrouded kiln-cmd status` | Show `kilnctl status` for the running instance |
| `docker exec kiln-enshrouded kiln-cmd preflight` | Validate Wine prefix, server files, and Kiln deploy state |
| `docker exec kiln-enshrouded kiln-cmd restart` | Clean stop, config/mod sync, and restart |
| `docker exec kiln-enshrouded kiln-update` | Trigger a coordinated Kiln + SteamCMD update check |
| `docker exec kiln-enshrouded kiln-update --dry-run` | Print what an update check would do without modifying files |
| `docker exec kiln-enshrouded kiln-sync` | Re-sync `/data/mods`, `/data/config`, modpack, and Kilnwarden |
| `docker exec kiln-enshrouded kiln-backup` | Run an immediate atomic backup |
| `docker exec kiln-enshrouded kiln-healthcheck` | Run the container health check (`kilnctl status` + UDP `A2S_INFO`) |

## Multi-server scaling

Run multiple independent modded servers on the same host by copying the Compose folder (or defining multiple services) with separate `/data` directories and distinct host ports (`15636`/`15637`, `15638`/`15639`, and `8080`, `8081` for Kilnwarden). You can also split `/data/mods` or `/data/backups` per service while sharing the same `registry.frostdev.io/kiln/server` image.

## All environment variables

| Variable | Default | Purpose |
|---|---|---|
| `PUID`, `PGID`, `TZ` | `1000`, `1000`, `UTC` | Non-root UID/GID inside container and timezone |
| `DATA_DIR` | `/data` | Base mount path (`SERVER_DIR`, `MODS_DIR`, `CONFIG_DIR`, `BACKUP_DIR`, `PREFIX_DIR`, `STATE_DIR`) |
| `KILN_INSTANCE_NAME` | `enshrouded` | `kilnctl` instance name |
| `KILN_CHANNEL`, `KILN_VERSION` | `dev`, `latest` | Kiln release channel (`dev`/`beta`) and pinned version or `latest` |
| `UPDATE_ON_START` | `true` | Run coordinated update check before starting the server |
| `KILN_HOLD_UNSUPPORTED_GAME_UPDATE` | `true` | Hold Steam game updates until Kiln publishes verified build support |
| `ALLOW_UNVERIFIED_GAME_BUILD` | `false` | Allow Steam update/start even without a verified Kiln build record |
| `UPDATE_CRON`, `UPDATE_CHECK_INTERVAL_MIN` | empty, `0` | Background UTC cron or polling interval for coordinated updates |
| `KILN_POLICY`, `KILN_SAMPLES`, `KILN_ENABLE` | `ask` (`any` if unverified allowed), `false`, `true` | `kilnctl` build policy, sample mod deployment, and Kiln enable switch |
| `REQUIRE_NTSYNC` | `auto` | `auto` (use `/dev/ntsync` if RW), `true`, or `false` |
| `WINEDEBUG`, `STOP_TIMEOUT` | `-all`, `90` | Wine debug flags and graceful stop timeout in seconds |
| `SERVER_CONFIG_MODE` | `merge` | `merge`, `env`, or `file` |
| `SERVER_NAME`, `SERVER_SLOT_COUNT`, `GAME_PORT`, `QUERY_PORT` | `Kiln Enshrouded Server`, `16`, `15636`, `15637` | Core server metadata and UDP ports |
| `SERVER_PASSWORD`, `USER_GROUPS`, `GAME_SETTINGS_*` | unset | Password (`Friend` group), custom JSON `userGroups`, and game rule overrides |
| `KILN_MODPACK_URL`, `KILN_MODPACK_SYNC` | unset, `on_start` | Crucible / `.kilnpack` URL or path and sync mode (`on_start`, `always`, `off`) |
| `KILN_MODPACK_OPTIONAL`, `KILN_MODPACK_APPLY_SETTINGS`, `KILN_MODPACK_ALLOW_HTTP` | unset, `true`, `false` | Optional mod switches, pack settings toggle, and plaintext HTTP opt-in |
| `KILNWARDEN_ENABLED`, `KILNWARDEN_VERSION`, `KILNWARDEN_EDITION` | `false`, `latest`, `github` | Enable/pin Kilnwarden web admin mod (`github` or `nexus`) |
| `KILNWARDEN_PORT`, `KILNWARDEN_BIND`, `KILNWARDEN_USERNAME`, `KILNWARDEN_PASSWORD` | `8080`, `0.0.0.0`, `admin`, auto | Kilnwarden bind settings and owner account credentials |
| `BACKUP_ENABLED`, `BACKUP_CRON`, `BACKUP_COMPRESSION`, `BACKUP_KEEP` | `true`, `0 */4 * * *`, `zstd`, `20` | Scheduled backups of `savegame/` + `kiln/data/`, compression (`zstd`/`gzip`), retention count |
| `BACKUP_ON_START`, `BACKUP_BEFORE_UPDATE`, `BACKUP_ON_STOP` | `false`, `true`, `true` | Lifecycle backup triggers |
| `HEALTHCHECK_QUERY`, `HEALTHCHECK_TIMEOUT`, `PREFLIGHT_ON_START` | `true`, `3`, `true` | Toggle UDP `A2S_INFO` health query and startup `kilnctl preflight` |
| `AUTO_RESTART`, `RESTART_ON_EXIT`, `MAX_CRASH_RESTARTS` | `true`, `true`, `10` | Process supervision backoff and restart limits |

## Building from source or release artifacts

```bash
# Build using the latest Frostdev dev release artifacts
./docker/server/build.sh --channel dev

# Build directly from a staged release directory or Cargo workspace build
./docker/server/build.sh --release-dir /path/to/release --ghcr
./docker/server/build.sh --from-source --bundle /path/to/kiln-runtime-*.zip

# Push to registry.frostdev.io (16 MiB chunked uploads via scripts/oci_push.py;
# auto-loads ~/.config/kiln-release/registry.env when env vars are unset)
./docker/server/push.sh --release-dir /path/to/release --channel dev --ghcr
```

## See also

- [Dedicated Servers](dedicated-servers.md)
- [Your own Linux server](linux-server.md)
- [kilnctl CLI reference](kilnctl.md)
- [Build Packs](build-packs.md)
