//! The read-only tools. Each calls the function its Tauri command calls (crate::commands::*), so an agent sees what
//! the launcher's pages see; [`super::tools::call`] redacts every answer. Servers: this PC's only (remote and rented
//! servers stay in the launcher's own pages).

use super::tools::{Ctx, Kind, ToolDef, boolean, int, obj, opt_bool, opt_str, opt_u64, st, str_arg, to_value};
use crate::commands::logs::LogTarget;
use crate::commands::{app, game, library, logs, profile, saves, server, updates};
use kiln_manage::server::instance::{ServerInstance, ServerRunner};
use kiln_manage::{Error, ErrorCode};
use serde_json::{Value, json};
use std::sync::Arc;

fn read(name: &'static str, title: &'static str, description: &'static str, schema: Value, gate: &'static str, run: super::tools::Run) -> ToolDef {
    ToolDef { name, title, description, schema, kind: Kind::Read, open_world: false, gate, run, question: None }
}

fn target_props() -> Value {
    json!({
        "game_id": st("A game's id (status lists them)."),
        "server_id": st("A server's id on this PC (servers_list)."),
    })
}

pub fn tools() -> Vec<ToolDef> {
    vec![
        read("status", "Kiln Launcher status",
            "Start here. The launcher (version, data folder), each game it knows (id, folder, build, running, Kiln installed and its version, \
             the active profile, a Steam update), the servers on this PC and the launcher's running tasks. With game_id: that game's whole status \
             (Kiln's install state, files missing or changed, the last boot, newer mods, how it starts).",
            obj(json!({"game_id": st("One game's whole status (an id from status).")}), &[]), "game_list",
            |c, a| Box::pin(status(c, a))),
        read("profiles_list", "List mod profiles", "The mod profiles: id, name, game, how many mods, whether one is active.",
            obj(json!({}), &[]), "profile_list", |c, a| Box::pin(profiles_list(c, a))),
        read("profile_get", "Read a mod profile", "One profile: its mods in load order with versions and on/off, its settings.",
            obj(json!({"profile_id": st("The profile's id (profiles_list).")}), &["profile_id"]), "profile_get",
            |c, a| Box::pin(profile_get(c, a))),
        read("mods_list", "List the mod library", "Every mod in the launcher's library (all kinds, or one): id, name, version, kind, source, size.",
            obj(json!({"kind": st("Only this kind: kiln, native, plugin, emf, eml, xhl, shroudforge, set, greeneye ...")}), &[]), "library_list",
            |c, a| Box::pin(mods_list(c, a))),
        read("logs_list", "List log files", "A game's or local server's log files (kiln.log, proxy.log, mod logs, crash reports, the game's own log) and launcher.log, with sizes.",
            obj(target_props(), &[]), "logs_list", |c, a| Box::pin(logs_list(c, a))),
        read("logs_read", "Read a log (tail)",
            "The end of one log file (a name from logs_list; launcher.log too), redacted: at most max_bytes (default 32 KiB, at most 256 KiB), \
             optionally only its last `lines` lines or the lines containing a text. `offset` reads from that byte on instead (paging: `next`).",
            obj({
                let mut p = target_props();
                p["file"] = st("The log's name as logs_list gives it (kiln/logs/kiln.log, launcher.log ...).");
                p["max_bytes"] = int("Bytes to read (default 32768).", 1, 262_144);
                p["offset"] = int("Read from this byte instead of the end.", 0, u64::MAX >> 1);
                p["lines"] = int("Only the last this many lines.", 1, 5000);
                p["contains"] = st("Only lines containing this text (case ignored), as the redacted text has it (<user>, <steamid> ...).");
                p
            }, &["file"]), "logs_read", |c, a| Box::pin(logs_read(c, a))),
        read("crash_reports", "List crash reports", "Kiln's crash reports of a game or local server, newest first (read one with logs_read).",
            obj(target_props(), &[]), "logs_crash_reports", |c, a| Box::pin(crash_reports(c, a))),
        read("diagnose", "Diagnose (support report)",
            "What the launcher's support report says, nothing written or sent: its short summary and findings (each with what to do) for a game, \
             a local server or (neither) the launcher and system. full: also the whole summary.txt and the files a report would hold.",
            obj({
                let mut p = target_props();
                p["full"] = boolean("Also summary.txt and the report's file list.");
                p
            }, &[]), "report_summary", |c, a| Box::pin(diagnose(c, a))),
        read("servers_list", "List servers", "The dedicated servers the launcher knows: id, name, runner, folder, port. Remote and rented ones are listed but managed in the launcher only.",
            obj(json!({}), &[]), "server_list", |c, a| Box::pin(servers_list(c, a))),
        read("server_status", "Server status", "A local server's state: running, pid, uptime, players, Kiln's version and boot, capabilities, the game build.",
            obj(json!({"server_id": st("The server's id (servers_list).")}), &["server_id"]), "server_status",
            |c, a| Box::pin(server_status(c, a))),
        read("server_mods", "Server mods", "The mods in a local server's kiln/mods: id, version, on/off, where each came from.",
            obj(json!({"server_id": st("The server's id (servers_list).")}), &["server_id"]), "server_mods",
            |c, a| Box::pin(server_mods(c, a))),
        read("server_backups", "Server backups", "A local server's world backups: name, when, size.",
            obj(json!({"server_id": st("The server's id (servers_list).")}), &["server_id"]), "server_backups",
            |c, a| Box::pin(server_backups(c, a))),
        read("saves_list", "List save slots", "A game's save slots (character and world files) with their times and sizes.",
            obj(json!({"game_id": st("The game's id (status).")}), &["game_id"]), "saves_list", |c, a| Box::pin(saves_list(c, a))),
        read("saves_backups", "List save backups",
            "A game's save backups (the launcher's, made before launches, packs and restores, and by hand): id, when, why, note, files, size. \
             saves_restore and saves_delete take the id.",
            obj(json!({"game_id": st("The game's id (status).")}), &["game_id"]), "saves_backups", |c, a| Box::pin(saves_backups(c, a))),
        {
            let mut u = read("updates_check", "Check for mod updates",
                "Looks for newer versions of the installed mods at their sources (GitHub, Nexus Mods), as the launcher's Check for updates: \
                 a notice and a link per mod, nothing downloaded or installed. offline: only what is remembered, no request.",
                obj(json!({"offline": boolean("Ask no source; answer from what is remembered."),
                           "refresh": boolean("Ask again although a recent answer is remembered.")}), &[]), "updates_check",
                |c, a| Box::pin(updates_check(c, a)));
            u.open_world = true;
            u
        },
        read("task_get", "A task's progress",
            "A launcher task (a long job another tool started): state (running, done, failed, canceled), progress, message, result or error. \
             wait_s: wait up to that many seconds for it to end.",
            obj(json!({"task_id": st("The task id a tool answered with."), "wait_s": int("Wait up to this many seconds (default 0).", 0, 60)}), &["task_id"]),
            "task_get", |c, a| Box::pin(task_get(c, a))),
    ]
}

// ---------------------------------------------------------------- arguments

/// A game or a local server (logs, crash reports, diagnose).
fn target(a: &Value) -> Result<Option<LogTarget>, Error> {
    match (opt_str(a, "game_id")?, opt_str(a, "server_id")?) {
        (Some(g), None) => Ok(Some(LogTarget::Game(g))),
        (None, Some(s)) => Ok(Some(LogTarget::Server(s))),
        (None, None) => Ok(None),
        (Some(_), Some(_)) => Err(Error::invalid("Give \"game_id\" or \"server_id\", not both.")),
    }
}

fn no_target() -> Error {
    Error::invalid("Give \"game_id\" (status lists the games) or \"server_id\" (servers_list).")
}

fn remote(i: &ServerInstance) -> bool {
    matches!(i.runner, ServerRunner::Remote | ServerRunner::Rented)
}

/// A server on this PC: remote and rented ones are refused (they stay in the launcher's own pages in this version).
pub(super) async fn local_server(id: String) -> Result<String, Error> {
    let i = server::server_get(id.clone()).await?;
    if remote(&i) {
        return Err(Error::new(ErrorCode::Unsupported, format!("{} is a remote or rented server: the AI tools work with this PC's servers only.", i.name)));
    }
    Ok(id)
}

async fn checked_target(a: &Value) -> Result<Option<LogTarget>, Error> {
    match target(a)? {
        Some(LogTarget::Server(id)) => Ok(Some(LogTarget::Server(local_server(id).await?))),
        t => Ok(t),
    }
}

// ---------------------------------------------------------------- tools

async fn status(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    if let Some(id) = opt_str(&a, "game_id")? {
        return to_value(game::game_status(id).await?);
    }
    let mut games = Vec::new();
    for g in game::game_list().await? {
        let s = game::game_status(g.id.clone()).await.and_then(to_value);
        let mut v = json!({"id": g.id, "kind": g.kind, "path": g.path, "exe": g.exe, "platform": g.platform, "buildId": g.build_id, "source": g.source});
        match s {
            Ok(s) => {
                v["running"] = s["running"].clone();
                v["kiln"] = json!({
                    "installed": s["runtime"]["installed"],
                    "runtime": s["runtime"]["receipt"]["runtime"],
                    "upgradeAvailable": s["runtime"]["upgradeAvailable"],
                    "missingFiles": s["runtime"]["missingFiles"].as_array().map_or(0, Vec::len),
                    "modifiedFiles": s["runtime"]["modified"].as_array().map_or(0, Vec::len),
                });
                v["activeProfile"] = s["activeProfile"].clone();
                v["steamUpdating"] = s["steamUpdating"].clone();
                v["build"] = s["build"].clone();
                v["newerMods"] = s["newerMods"].as_array().map_or(0, Vec::len).into();
            }
            Err(e) => v["statusError"] = e.message.into(),
        }
        games.push(v);
    }
    let servers: Vec<Value> = server::server_list().await.unwrap_or_default().into_iter()
        .map(|i| json!({"id": i.id, "name": i.name, "runner": i.runner, "dir": i.dir, "port": i.port, "thisPc": !remote(&i)}))
        .collect();
    let tasks: Vec<Value> = app::task_list().await.unwrap_or_default().into_iter()
        .filter(|t| matches!(t.state, app::TaskState::Queued | app::TaskState::Running))
        .map(|t| json!({"id": t.id, "kind": t.kind, "title": t.title, "progress": t.progress, "message": t.message}))
        .collect();
    let data = crate::folder::current().located().map(|l| l.dirs.root.display().to_string()).ok();
    Ok(json!({
        "launcher": {
            "version": ctx.host.version(), "kiln": kiln_manage::VERSION, "platform": std::env::consts::OS, "arch": std::env::consts::ARCH,
            "distribution": crate::distribution::CURRENT, "dataFolder": data,
        },
        "games": games,
        "servers": servers,
        "runningTasks": tasks,
    }))
}

async fn profiles_list(_: Arc<Ctx>, _: Value) -> Result<Value, Error> {
    to_value(profile::profile_list().await?)
}

async fn profile_get(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(profile::profile_get(str_arg(&a, "profile_id")?).await?)
}

async fn mods_list(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let kind = match opt_str(&a, "kind")? {
        None => None,
        Some(k) => Some(serde_json::from_value(Value::String(k.to_ascii_lowercase())).map_err(|_| Error::invalid(format!("No mod kind \"{k}\".")))?),
    };
    to_value(library::library_list(kind).await?)
}

async fn logs_list(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let t = checked_target(&a).await?.ok_or_else(no_target)?;
    to_value(logs::logs_list(t).await?)
}

/// The default and the most bytes `logs_read` reads.
pub const LOG_DEFAULT: u64 = 32 * 1024;
pub const LOG_MAX: u64 = 256 * 1024;

async fn logs_read(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let file = str_arg(&a, "file")?;
    let t = checked_target(&a).await?;
    // launcher.log needs no game or server: any target reads the same file (commands::logs::logs_read)
    let t = match t {
        Some(t) => t,
        None if file == logs::LAUNCHER_LOG => LogTarget::Game(String::new()),
        None => return Err(no_target()),
    };
    let max = opt_u64(&a, "max_bytes", LOG_MAX)?.unwrap_or(LOG_DEFAULT).clamp(1, LOG_MAX);
    let offset = opt_u64(&a, "offset", u64::MAX >> 1)?;
    let lines = opt_u64(&a, "lines", 5000)?;
    let contains = opt_str(&a, "contains")?.map(|c| c.to_lowercase());
    let mut chunk = logs::logs_read(t, file, offset, Some(max)).await?;
    // redacted before the filters: `contains` on the raw text would tell an agent whether a name, a Steam id or an
    // address it guesses is in the log (one guess at a time), although no answer shows it
    let mut text = super::redact::log_text(&std::mem::take(&mut chunk.text));
    if let Some(c) = &contains {
        text = text.lines().filter(|l| l.to_lowercase().contains(c.as_str())).map(|l| format!("{l}\n")).collect();
    }
    if let Some(n) = lines {
        let all: Vec<&str> = text.lines().collect();
        let from = all.len().saturating_sub(n as usize);
        text = all[from..].iter().map(|l| format!("{l}\n")).collect();
    }
    chunk.text = text;
    to_value(chunk)
}

async fn crash_reports(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let t = checked_target(&a).await?.ok_or_else(no_target)?;
    to_value(logs::logs_crash_reports(t).await?)
}

async fn diagnose(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let t = checked_target(&a).await?;
    let full = opt_bool(&a, "full")?.unwrap_or(false);
    let snap = logs::report_app_snap_of(ctx.host.version());
    let r = crate::state::blocking(move || logs::build_report(snap, t)).await?;
    let mut v = json!({"summary": r.short, "findings": r.findings, "errors": r.errors});
    if full {
        let c = kiln_manage::report::contents(&r);
        v["summaryTxt"] = r.summary.clone().into();
        v["files"] = c.files.iter().map(|f| json!({"path": f.path, "about": f.about, "size": f.size})).collect::<Vec<_>>().into();
        v["never"] = to_value(&c.never)?;
    }
    Ok(v)
}

async fn servers_list(_: Arc<Ctx>, _: Value) -> Result<Value, Error> {
    let list = server::server_list().await?;
    Ok(list.into_iter().map(|i| {
        let this_pc = !remote(&i);
        let mut v = to_value(&i).unwrap_or_default();
        v["thisPc"] = this_pc.into();
        v
    }).collect::<Vec<_>>().into())
}

async fn server_status(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(server::server_status(local_server(str_arg(&a, "server_id")?).await?).await?)
}

async fn server_mods(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(server::server_mods(local_server(str_arg(&a, "server_id")?).await?).await?)
}

async fn server_backups(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(server::server_backups(local_server(str_arg(&a, "server_id")?).await?).await?)
}

async fn saves_list(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(saves::saves_list(str_arg(&a, "game_id")?).await?)
}

async fn saves_backups(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    to_value(saves::saves_backups(str_arg(&a, "game_id")?).await?)
}

async fn updates_check(ctx: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let request = updates::UpdatesRequest {
        offline: opt_bool(&a, "offline")?.unwrap_or(false),
        refresh: opt_bool(&a, "refresh")?.unwrap_or(false),
        ..Default::default()
    };
    let report = to_value(updates::check(request).await?)?;
    // the launcher's pages show the same result at once, as after their own check
    ctx.host.emit(updates::EVENT, report.clone());
    Ok(report)
}

async fn task_get(_: Arc<Ctx>, a: Value) -> Result<Value, Error> {
    let id = str_arg(&a, "task_id")?;
    let wait = opt_u64(&a, "wait_s", 60)?.unwrap_or(0);
    let until = std::time::Instant::now() + std::time::Duration::from_secs(wait);
    loop {
        let t = app::task_get(id.clone()).await?;
        let ended = !matches!(t.state, app::TaskState::Queued | app::TaskState::Running);
        if ended || std::time::Instant::now() >= until {
            return to_value(t);
        }
        tokio::time::sleep(std::time::Duration::from_millis(250)).await;
    }
}
