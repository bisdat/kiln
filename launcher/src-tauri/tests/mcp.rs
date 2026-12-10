//! The launcher's MCP server (crate::mcp, docs/kiln/launcher/mcp.md) end to end, in a process of its own: a scratch data
//! folder, home, Steam root and config folders (set before anything reads them), a server folder known as a game with
//! logs full of things a log must never hand out, a library, a profile, a local and a rented server. The server runs on
//! 127.0.0.1 as the launcher runs it; requests are plain HTTP/1.1 over a socket; `--mcp` runs as the real binary (on
//! Windows as a GUI-subsystem copy, as the release exe is).

use kiln_launcher_lib::mcp::{self, Host};
use kiln_manage::paths::DataDirs;
use serde_json::{Value, json};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::TcpStream;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard, OnceLock};
use std::time::{Duration, Instant};

const USER: &str = "kilntester";
const STEAM_ID: &str = "76561198012345678";
const IP: &str = "203.0.113.7";
const MAIL: &str = "player.one@example.com";
const SECRET: &str = "hunter2secretvalue";
const GAME_ID_HINT: &str = "Enshrouded Dedicated";

struct Fx {
    root: PathBuf,
    data: DataDirs,
    home: PathBuf,
    game_id: String,
}

fn put(p: &Path, text: &str) {
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, text).unwrap();
}

/// The log text every log of the fixture carries: the home folder, the user, a Steam id, an address, a mail address
/// and a secret value.
fn noisy_log(home: &Path) -> String {
    format!(
        "2026-12-09T10:00:00Z I kiln: Kiln 0.2.0-dev.32.35 started from {home}/Games/{GAME_ID_HINT}/kiln\n\
         2026-12-09T10:00:01Z I kiln: steam user {STEAM_ID} on {IP}:15636\n\
         2026-12-09T10:00:02Z W kiln: mail {MAIL} token={SECRET}\n\
         2026-12-09T10:00:03Z I kiln: user {USER} folder C:\\Users\\{USER}\\AppData\n\
         2026-12-09T10:00:04Z E kiln: mod lantern-glow failed: NullReferenceException\n",
        home = home.display()
    )
}

/// The fixture, once per process (the environment is set before anything in the launcher reads it).
fn fx() -> &'static Fx {
    static FX: OnceLock<Fx> = OnceLock::new();
    FX.get_or_init(|| {
        let root = std::env::temp_dir().join(format!("kiln-launcher-mcp-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let home = root.join("home").join(USER);
        let data = DataDirs::at(home.join(".local/share/Kiln"));
        std::fs::create_dir_all(&data.root).unwrap();
        std::fs::create_dir_all(root.join("steam")).unwrap();
        // SAFETY: the first thing this test process does, before the launcher or any thread reads these.
        unsafe {
            for (k, v) in [
                ("KILN_DATA_DIR", data.root.clone()),
                ("HOME", home.clone()),
                ("USERPROFILE", home.clone()),
                ("XDG_CONFIG_HOME", home.join(".config")),
                ("XDG_DATA_HOME", home.join(".local/share")),
                ("XDG_STATE_HOME", home.join(".local/state")),
                ("APPDATA", home.join("AppData/Roaming")),
                ("LOCALAPPDATA", home.join("AppData/Local")),
                ("KILN_STEAM_ROOTS", root.join("steam")),
            ] {
                std::env::set_var(k, v);
            }
            for k in ["USER", "USERNAME", "LOGNAME"] {
                std::env::set_var(k, USER);
            }
        }
        // the start's gate, as a launcher start opens it
        kiln_launcher_lib::snapshot::startup::start(&data.root, "0.2.0-dev", "dev", None).unwrap();
        // a dedicated server folder known as a game, with Kiln's logs and a crash report
        let game = home.join("Games").join(GAME_ID_HINT);
        put(&game.join("enshrouded_server.exe"), "MZ not a real exe");
        put(&game.join("kiln/logs/kiln.log"), &noisy_log(&home));
        put(&game.join("kiln/logs/proxy.log"), "proxy: loaded\n");
        put(&game.join("kiln/crash-reports/crash-2026-12-09_10-00-05.txt"), &noisy_log(&home));
        put(&game.join("logs/enshrouded_server.log"), &noisy_log(&home));
        let g = kiln_manage::game::add_with(&data, &game, &[]).unwrap();
        // two mods in the library, a profile
        let mut folders = vec![];
        for (name, manifest) in [
            ("glow", r#"{"id": "lantern-glow", "version": "1.9.0", "apiVersion": "0.2", "updates": {"provider": "github", "repository": "example-org/lantern-glow"}}"#),
            ("local", r#"{"id": "local-tweaks", "version": "0.4.0", "apiVersion": "0.2"}"#),
        ] {
            put(&root.join("src").join(name).join("kiln.mod.json"), manifest);
            folders.push(root.join("src").join(name));
        }
        kiln_manage::library::import(&data, &folders, &mut kiln_manage::task::NoProgress).unwrap();
        kiln_manage::profile::create(&data, "Main", None).unwrap();
        // a local server (the Windows runner's record) and a rented one
        let srv = home.join("Servers").join("lab");
        put(&srv.join("enshrouded_server.exe"), "MZ");
        put(&srv.join("logs/enshrouded_server.log"), &noisy_log(&home));
        put(&srv.join("kiln/logs/kiln.log"), &noisy_log(&home));
        use kiln_manage::server::instance::{InstanceKind, ServerInstance, ServerRunner};
        for (id, runner, dir) in [("lab", ServerRunner::Windows, Some(srv.clone())), ("rented", ServerRunner::Rented, None)] {
            let i = ServerInstance {
                id: id.into(), name: format!("{id} server"), kind: InstanceKind::Local, dir, port: 15636, query_port: 15637, wine: None,
                policy: "ask".into(), source: "launcher".into(), remote: None, runner, prefix: None, backup_dir: None, kilnctl: None,
                stop_timeout_s: 90,
            };
            put(&data.root.join("servers").join(format!("{id}.json")), &serde_json::to_string(&i).unwrap());
        }
        Fx { root, data, home, game_id: g.id }
    })
}

/// The tests share the process's one server: one at a time.
fn serial() -> MutexGuard<'static, ()> {
    static M: Mutex<()> = Mutex::new(());
    M.lock().unwrap_or_else(|e| e.into_inner())
}

#[derive(Default)]
struct TestHost {
    events: Mutex<Vec<(String, Value)>>,
}

impl Host for TestHost {
    fn version(&self) -> String {
        "0.2.0-dev.32.35".into()
    }
    fn emit(&self, event: &str, payload: Value) {
        self.events.lock().unwrap().push((event.to_string(), payload));
    }
}

impl TestHost {
    fn seen(&self, event: &str) -> Vec<Value> {
        self.events.lock().unwrap().iter().filter(|(e, _)| e == event).map(|(_, p)| p.clone()).collect()
    }
}

/// The server on, as the switch turns it on; (host, port, token).
fn on(f: &Fx) -> (Arc<TestHost>, u16, String) {
    mcp::stop(None, false);
    let host = Arc::new(TestHost::default());
    let st = mcp::apply(host.clone(), &f.data, true);
    assert!(st.listening, "{st:?}");
    (host, st.port.unwrap(), st.token.unwrap())
}

// ---------------------------------------------------------------- a plain HTTP/1.1 client

struct Resp {
    status: u16,
    headers: Vec<(String, String)>,
    body: String,
}

impl Resp {
    fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(k, _)| k.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
    fn rpc(&self) -> Value {
        if self.header("content-type").is_some_and(|c| c.starts_with("text/event-stream")) {
            for line in self.body.lines() {
                if let Some(d) = line.strip_prefix("data:")
                    && let Ok(v) = serde_json::from_str::<Value>(d.trim())
                    && (v.get("result").is_some() || v.get("error").is_some())
                {
                    return v;
                }
            }
            panic!("no JSON-RPC message in the stream: {}", self.body);
        }
        serde_json::from_str(&self.body).unwrap_or_else(|e| panic!("{e}: {}", self.body))
    }
}

fn http(port: u16, method: &str, path: &str, headers: &[(&str, &str)], body: &[u8]) -> Resp {
    let mut s = TcpStream::connect(("127.0.0.1", port)).unwrap();
    s.set_read_timeout(Some(Duration::from_secs(60))).unwrap();
    let mut req = format!("{method} {path} HTTP/1.1\r\nConnection: close\r\nContent-Length: {}\r\n", body.len());
    if !headers.iter().any(|(k, _)| k.eq_ignore_ascii_case("host")) {
        req.push_str(&format!("Host: 127.0.0.1:{port}\r\n"));
    }
    for (k, v) in headers {
        req.push_str(&format!("{k}: {v}\r\n"));
    }
    req.push_str("\r\n");
    s.write_all(req.as_bytes()).unwrap();
    s.write_all(body).unwrap();
    let mut raw = vec![];
    let _ = s.read_to_end(&mut raw);
    let split = raw.windows(4).position(|w| w == b"\r\n\r\n").unwrap_or_else(|| panic!("no response head: {:?}", String::from_utf8_lossy(&raw)));
    let head = String::from_utf8_lossy(&raw[..split]).into_owned();
    let mut body = raw[split + 4..].to_vec();
    let mut lines = head.lines();
    let status: u16 = lines.next().unwrap().split_whitespace().nth(1).unwrap().parse().unwrap();
    let headers: Vec<(String, String)> = lines.filter_map(|l| l.split_once(':').map(|(k, v)| (k.trim().to_string(), v.trim().to_string()))).collect();
    if headers.iter().any(|(k, v)| k.eq_ignore_ascii_case("transfer-encoding") && v.contains("chunked")) {
        let mut out = vec![];
        let mut rest = &body[..];
        while let Some(p) = rest.windows(2).position(|w| w == b"\r\n") {
            let n = usize::from_str_radix(String::from_utf8_lossy(&rest[..p]).trim(), 16).unwrap_or(0);
            if n == 0 {
                break;
            }
            out.extend_from_slice(&rest[p + 2..p + 2 + n]);
            rest = &rest[p + 2 + n + 2..];
        }
        body = out;
    }
    Resp { status, headers, body: String::from_utf8_lossy(&body).into_owned() }
}

fn post(port: u16, token: Option<&str>, extra: &[(&str, &str)], msg: &Value) -> Resp {
    let auth = token.map(|t| format!("Bearer {t}"));
    let mut h: Vec<(&str, &str)> = vec![("Content-Type", "application/json"), ("Accept", "application/json, text/event-stream")];
    if let Some(a) = &auth {
        h.push(("Authorization", a));
    }
    h.extend_from_slice(extra);
    http(port, "POST", "/mcp", &h, msg.to_string().as_bytes())
}

fn rpc(port: u16, token: &str, method: &str, params: Value) -> Value {
    let r = post(port, Some(token), &[], &json!({"jsonrpc": "2.0", "id": 1, "method": method, "params": params}));
    assert_eq!(r.status, 200, "{method}: {} {}", r.status, r.body);
    assert_eq!(r.header("access-control-allow-origin"), None, "no CORS, ever");
    r.rpc()
}

/// tools/call: (text, isError).
fn call(port: u16, token: &str, name: &str, args: Value) -> (String, bool) {
    let r = rpc(port, token, "tools/call", json!({"name": name, "arguments": args}));
    let text = r["result"]["content"][0]["text"].as_str().unwrap_or_else(|| panic!("{name}: {r}")).to_string();
    (text, r["result"]["isError"] == true)
}

fn connects(port: u16) -> bool {
    TcpStream::connect_timeout(&([127, 0, 0, 1], port).into(), Duration::from_millis(500)).is_ok()
}

/// Nothing a tool answers may hold these.
fn assert_redacted(what: &str, text: &str, f: &Fx, token: &str) {
    let home = f.home.display().to_string();
    // the home folder as text, and as a JSON string holds it (Windows' backslashes escaped)
    let escaped = serde_json::to_string(&home).unwrap().trim_matches('"').to_string();
    for bad in [home, escaped, USER.to_string(), STEAM_ID.into(), IP.into(), MAIL.into(), SECRET.into(), token.into()] {
        assert!(!text.contains(&bad), "{what} hands out {bad:?}:\n{text}");
    }
}

// ---------------------------------------------------------------- tests

#[test]
fn the_switch_is_off_by_default_and_turns_the_server_on_and_off() {
    let f = fx();
    let _s = serial();
    assert!(!kiln_launcher_lib::commands::app::LauncherSettings::default().mcp_enabled, "off by default");
    let st: kiln_launcher_lib::commands::app::LauncherSettings = serde_json::from_str("{}").unwrap();
    assert!(!st.mcp_enabled, "an older settings.json: off");
    mcp::stop(Some(&f.data), true);
    let file = mcp::endpoint::path(&f.data);
    assert!(!file.exists());
    let off = mcp::status(&f.data, false);
    assert!(!off.listening && off.port.is_none() && off.token.is_none(), "{off:?}");
    assert_eq!(off.args, vec!["--mcp".to_string()]);

    let (_host, port, token) = on(f);
    assert!(connects(port));
    // the endpoint file: the port, the token, the user's alone
    let ep: Value = serde_json::from_str(&std::fs::read_to_string(&file).unwrap()).unwrap();
    assert_eq!(ep["port"], port);
    assert_eq!(ep["token"], token.as_str());
    assert_eq!(ep["url"], format!("http://127.0.0.1:{port}/mcp"));
    assert!(token.len() >= 64, "{token}");
    assert_user_only(&file);
    // a second "on" keeps the same server
    assert_eq!(mcp::apply(Arc::new(TestHost::default()), &f.data, true).port, Some(port));

    // off: nothing listens, the token is forgotten
    let st = mcp::apply(Arc::new(TestHost::default()), &f.data, false);
    assert!(!st.listening);
    assert!(!connects(port), "still listening on {port} after the switch went off");
    assert!(!file.exists(), "the endpoint file (its token) stays after off");
    // on again: a new token
    let (_h, port2, token2) = on(f);
    assert_ne!(token2, token);
    assert!(connects(port2));
    // the launcher's exit: closed, the file stays for the next start, which keeps port and token
    mcp::stop(None, false);
    assert!(!connects(port2));
    assert!(file.exists());
    let (_h, port3, token3) = on(f);
    assert_eq!((port3, token3.as_str()), (port2, token2.as_str()), "the next start listens where the last one did");
    mcp::stop(None, false);
    let log = std::fs::read_to_string(f.data.logs().join("launcher.log")).unwrap_or_default();
    assert!(log.contains("mcp: AI assistants' server listening on http://127.0.0.1:"), "{log}");
    assert!(log.contains("switched off; the token is forgotten"), "{log}");
}

#[cfg(unix)]
fn assert_user_only(file: &Path) {
    use std::os::unix::fs::PermissionsExt;
    assert_eq!(std::fs::metadata(file).unwrap().permissions().mode() & 0o777, 0o600);
}

#[cfg(windows)]
fn assert_user_only(file: &Path) {
    // icacls: one entry, the user's, full control, nothing inherited (a protected DACL)
    let out = std::process::Command::new("icacls").arg(file).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout).to_string();
    let path = file.display().to_string();
    let aces: Vec<&str> = text.lines().take_while(|l| !l.trim().is_empty())
        .map(|l| l.strip_prefix(path.as_str()).unwrap_or(l).trim()).filter(|l| !l.is_empty()).collect();
    assert_eq!(aces.len(), 1, "{text}");
    assert!(aces[0].contains("(F)") && !aces[0].contains("(I)"), "{text}");
    for other in ["Everyone", "BUILTIN", "Authenticated Users", "SYSTEM"] {
        assert!(!aces[0].contains(other), "{text}");
    }
}

#[test]
fn every_request_needs_the_token_the_host_and_no_browser() {
    let f = fx();
    let _s = serial();
    let (_host, port, token) = on(f);
    let init = json!({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}}});
    // no token, a wrong one, another scheme
    let r = post(port, None, &[], &init);
    assert_eq!(r.status, 401, "{}", r.body);
    assert!(r.header("www-authenticate").is_some_and(|h| h.starts_with("Bearer")));
    assert_eq!(post(port, Some("kiln-mcp-0000"), &[], &init).status, 401);
    assert_eq!(post(port, Some(&token[..token.len() - 1]), &[], &init).status, 401);
    let basic = format!("Basic {token}");
    assert_eq!(http(port, "POST", "/mcp", &[("Authorization", &basic), ("Content-Type", "application/json")], init.to_string().as_bytes()).status, 401);
    // a foreign Host (DNS rebinding), a Host without the port, a browser's Origin, a CORS preflight: refused with the token
    for host in ["evil.example", &format!("evil.example:{port}"), "127.0.0.1", "localhost", &format!("127.0.0.2:{port}")] {
        let r = post(port, Some(&token), &[("Host", host)], &init);
        assert_eq!(r.status, 403, "Host {host}: {}", r.body);
    }
    for origin in ["https://evil.example", "http://127.0.0.1", "null"] {
        let r = post(port, Some(&token), &[("Origin", origin)], &init);
        assert_eq!(r.status, 403, "Origin {origin}: {}", r.body);
        assert_eq!(r.header("access-control-allow-origin"), None);
    }
    let auth = format!("Bearer {token}");
    let p = http(port, "OPTIONS", "/mcp", &[("Origin", "https://evil.example"), ("Access-Control-Request-Method", "POST"), ("Authorization", &auth)], b"");
    assert_eq!(p.status, 403);
    assert_eq!(p.header("access-control-allow-origin"), None);
    assert_eq!(http(port, "GET", "/other", &[("Authorization", &auth)], b"").status, 404);
    // the right request
    let r = post(port, Some(&token), &[("Host", &format!("localhost:{port}"))], &init);
    assert_eq!(r.status, 200, "{}", r.body);
    let v = r.rpc();
    assert_eq!(v["result"]["serverInfo"]["name"], "kiln-launcher", "{v}");
    assert!(v["result"]["instructions"].as_str().unwrap().contains("status"));
    // the tools: every one read-only in v1, none destructive, none touching the game's launch or accounts
    let list = rpc(port, &token, "tools/list", json!({}));
    let tools = list["result"]["tools"].as_array().unwrap_or_else(|| panic!("{list}"));
    let names: Vec<&str> = tools.iter().map(|t| t["name"].as_str().unwrap()).collect();
    assert_eq!(names, ["status", "profiles_list", "profile_get", "mods_list", "logs_list", "logs_read", "crash_reports", "diagnose", "servers_list",
        "server_status", "server_mods", "server_backups", "saves_list", "updates_check", "task_get"]);
    for t in tools {
        assert_eq!(t["annotations"]["readOnlyHint"], true, "{t}");
        assert_eq!(t["annotations"]["destructiveHint"], false, "{t}");
        assert_eq!(t["inputSchema"]["type"], "object", "{t}");
    }
    assert_eq!(tools.iter().filter(|t| t["annotations"]["openWorldHint"] == true).count(), 1, "only updates_check reaches the internet");
    let unknown = rpc(port, &token, "tools/call", json!({"name": "admin_call", "arguments": {}}));
    assert!(unknown["error"].is_object(), "{unknown}");
    // Rotate: the old token is refused at once, the new one (in the file) works
    let st = mcp::rotate(&f.data).unwrap();
    let new = st.token.unwrap();
    assert_ne!(new, token);
    assert_eq!(post(port, Some(&token), &[], &init).status, 401);
    assert_eq!(post(port, Some(&new), &[], &init).status, 200);
    assert_eq!(mcp::endpoint::read(&mcp::endpoint::path(&f.data)).unwrap().token, new);
    mcp::stop(None, false);
    assert!(mcp::rotate(&f.data).is_err(), "Rotate needs the server on");
}

#[test]
fn every_read_tool_answers_redacted() {
    let f = fx();
    let _s = serial();
    let (host, port, token) = on(f);
    let g = f.game_id.as_str();
    let ok = |name: &str, args: Value| -> String {
        let (text, err) = call(port, &token, name, args.clone());
        assert!(!err, "{name} {args}: {text}");
        assert_redacted(name, &text, f, &token);
        text
    };
    let status = ok("status", json!({}));
    let sv: Value = serde_json::from_str(&status).unwrap();
    assert_eq!(sv["games"][0]["id"], g, "{status}");
    assert!(status.contains("<home>"), "the paths say <home>: {status}");
    assert_eq!(sv["launcher"]["version"], "0.2.0-dev.32.35");
    assert!(sv["servers"].as_array().unwrap().iter().any(|s| s["id"] == "lab" && s["thisPc"] == true), "{status}");
    assert!(sv["servers"].as_array().unwrap().iter().any(|s| s["id"] == "rented" && s["thisPc"] == false), "{status}");
    ok("status", json!({"game_id": g}));
    let profiles = ok("profiles_list", json!({}));
    let pv: Value = serde_json::from_str(&profiles).unwrap();
    let pid = pv[0]["id"].as_str().unwrap_or_else(|| panic!("{profiles}")).to_string();
    assert!(ok("profile_get", json!({"profile_id": pid})).contains("Main"));
    let mods = ok("mods_list", json!({}));
    assert!(mods.contains("lantern-glow") && mods.contains("local-tweaks"), "{mods}");
    assert!(!ok("mods_list", json!({"kind": "native"})).contains("lantern-glow"));
    let logs = ok("logs_list", json!({"game_id": g}));
    assert!(logs.contains("kiln/logs/kiln.log") && logs.contains("kiln/crash-reports/"), "{logs}");
    // a log: the tail, redacted (home, user, Steam id, address, mail, secret)
    let log = ok("logs_read", json!({"game_id": g, "file": "kiln/logs/kiln.log"}));
    for token in ["<home>", "<user>", "<steamid>", "<ip>"] {
        assert!(log.contains(token), "{token} missing: {log}");
    }
    assert!(log.contains("NullReferenceException"));
    let last = ok("logs_read", json!({"game_id": g, "file": "kiln/logs/kiln.log", "lines": 1}));
    let lv: Value = serde_json::from_str(&last).unwrap();
    assert_eq!(lv["text"].as_str().unwrap().lines().count(), 1, "{last}");
    let only = ok("logs_read", json!({"game_id": g, "file": "kiln/logs/kiln.log", "contains": "nullreference"}));
    assert!(serde_json::from_str::<Value>(&only).unwrap()["text"].as_str().unwrap().starts_with("2026-12-09T10:00:04Z E"), "{only}");
    let small = ok("logs_read", json!({"game_id": g, "file": "logs/enshrouded_server.log", "max_bytes": 100}));
    assert!(serde_json::from_str::<Value>(&small).unwrap()["text"].as_str().unwrap().len() <= 120, "{small}");
    // the launcher's own log, which holds the server's lines
    assert!(ok("logs_read", json!({"file": "launcher.log"})).contains("mcp: AI assistants"));
    let (e, err) = call(port, &token, "logs_read", json!({"game_id": g, "file": "../../../etc/passwd"}));
    assert!(err, "{e}");
    let crashes = ok("crash_reports", json!({"game_id": g}));
    assert!(crashes.contains("crash-2026-12-09_10-00-05.txt"), "{crashes}");
    let crash = ok("logs_read", json!({"game_id": g, "file": "kiln/crash-reports/crash-2026-12-09_10-00-05.txt"}));
    assert!(crash.contains("<steamid>"), "{crash}");
    let d = ok("diagnose", json!({"game_id": g}));
    let dv: Value = serde_json::from_str(&d).unwrap();
    assert!(dv["summary"].as_str().is_some_and(|s| !s.is_empty()), "{d}");
    assert!(dv["findings"].is_array(), "{d}");
    let full = ok("diagnose", json!({"game_id": g, "full": true}));
    assert!(full.contains("summary.txt"), "{}", &full[..full.len().min(2000)]);
    ok("diagnose", json!({}));
    let servers = ok("servers_list", json!({}));
    assert!(servers.contains("\"lab\"") && servers.contains("<home>"), "{servers}");
    ok("server_status", json!({"server_id": "lab"}));
    ok("server_mods", json!({"server_id": "lab"}));
    ok("server_backups", json!({"server_id": "lab"}));
    let slog = ok("logs_read", json!({"server_id": "lab", "file": "kiln/logs/kiln.log"}));
    assert!(slog.contains("<steamid>"), "{slog}");
    // a rented server stays in the launcher's own pages
    for (tool, args) in [("server_status", json!({"server_id": "rented"})), ("logs_list", json!({"server_id": "rented"})), ("server_mods", json!({"server_id": "rented"}))] {
        let (text, err) = call(port, &token, tool, args);
        assert!(err && text.contains("remote or rented"), "{tool}: {text}");
    }
    // saves: a server folder has none of the client's slots, but the call answers through the command all the same
    let (saves, _) = call(port, &token, "saves_list", json!({"game_id": g}));
    assert_redacted("saves_list", &saves, f, &token);
    // the mod update check, offline: what is remembered, and the launcher's pages hear it
    let u = ok("updates_check", json!({"offline": true}));
    assert!(u.contains("lantern-glow"), "{u}");
    assert_eq!(host.seen("kiln://mod-updates").len(), 1);
    // a task id nobody started; bad arguments
    let (t, err) = call(port, &token, "task_get", json!({"task_id": "nope-1"}));
    assert!(err && t.contains("not_found"), "{t}");
    let (t, err) = call(port, &token, "profile_get", json!({}));
    assert!(err && t.contains("profile_id"), "{t}");
    let (t, err) = call(port, &token, "logs_list", json!({"game_id": g, "server_id": "lab"}));
    assert!(err && t.contains("not both"), "{t}");
    mcp::stop(None, false);
}

#[test]
fn a_destructive_tool_needs_confirm_and_the_players_yes() {
    use kiln_launcher_lib::mcp::tools::{Kind, ToolDef, obj};
    static RAN: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
    let f = fx();
    let _s = serial();
    mcp::stop(None, false);
    let fake = ToolDef {
        name: "test_remove", title: "Remove a test thing", description: "A destructive tool for this test.",
        schema: obj(json!({"what": {"type": "string"}, "confirm": mcp::tools::confirm_prop()}), &["what"]), kind: Kind::Destructive,
        open_world: false, gate: "server_remove",
        run: |_, a| Box::pin(async move {
            RAN.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
            Ok(json!({"removed": a["what"]}))
        }),
        question: Some(|a| Ok((format!("Remove {}", a["what"].as_str().unwrap_or("?")), vec![format!("{}/x", std::env::var("HOME").unwrap())]))),
    };
    let host = Arc::new(TestHost::default());
    let port = mcp::start_with(host.clone(), &f.data, vec![fake]).unwrap();
    let token = mcp::endpoint::read(&mcp::endpoint::path(&f.data)).unwrap().token;
    let list = rpc(port, &token, "tools/list", json!({}));
    assert_eq!(list["result"]["tools"][0]["annotations"]["destructiveHint"], true, "{list}");
    // no confirm: refused, nothing asked, nothing run
    let (t, err) = call(port, &token, "test_remove", json!({"what": "lab"}));
    assert!(err && t.contains("consent_required") && t.contains("\"confirm\": true"), "{t}");
    assert!(host.seen(mcp::confirm::EVENT).is_empty());
    // confirm: the launcher asks; the player says no, then yes
    let answer = |yes: bool| {
        let h = host.clone();
        std::thread::spawn(move || {
            let until = Instant::now() + Duration::from_secs(20);
            loop {
                if let Some(a) = h.seen(mcp::confirm::EVENT).iter().rev().find(|a| a["state"] == "ask") {
                    let id = a["id"].as_str().unwrap().to_string();
                    if mcp::confirm::pending().iter().any(|p| p.id == id) {
                        mcp::confirm::answer(&id, yes).unwrap();
                        return a.clone();
                    }
                }
                assert!(Instant::now() < until, "no question came");
                std::thread::sleep(Duration::from_millis(20));
            }
        })
    };
    let no = answer(false);
    let (t, err) = call(port, &token, "test_remove", json!({"what": "lab", "confirm": true}));
    let asked = no.join().unwrap();
    assert!(err && t.contains("said no"), "{t}");
    assert_eq!(asked["title"], "Remove lab");
    assert_eq!(asked["tool"], "test_remove");
    assert_eq!(RAN.load(std::sync::atomic::Ordering::SeqCst), 0);
    assert!(host.seen(mcp::confirm::EVENT).iter().any(|e| e["state"] == "gone"));
    let yes = answer(true);
    let (t, err) = call(port, &token, "test_remove", json!({"what": "lab", "confirm": true}));
    yes.join().unwrap();
    assert!(!err && t.contains("\"removed\": \"lab\""), "{t}");
    assert_eq!(RAN.load(std::sync::atomic::Ordering::SeqCst), 1);
    assert!(mcp::confirm::answer("ask-gone", true).is_err(), "an answer to no open question");
    // launcher.log: every state-changing call with its outcome, every answer
    let log = std::fs::read_to_string(f.data.logs().join("launcher.log")).unwrap();
    assert!(log.contains("tool test_remove {\"confirm\":true,\"what\":\"lab\"}: done"), "{log}");
    assert!(log.contains("tool test_remove {\"what\":\"lab\"}: refused or failed: [consent_required]"), "{log}");
    assert!(log.contains("test_remove: the player was asked \"Remove lab\": no"), "{log}");
    assert!(log.contains("test_remove: the player was asked \"Remove lab\": yes"), "{log}");
    mcp::stop(None, false);
    // nobody answers: no
    let h = TestHost::default();
    let a = tauri::async_runtime::block_on(mcp::confirm::ask(&h, "test_remove", "Remove lab", vec![], Duration::from_millis(200)));
    assert_eq!(a, mcp::confirm::Answer::TimedOut);
    assert!(mcp::confirm::pending().is_empty());
}

/// `kiln-launcher --mcp` as an MCP client starts it: stdin and stdout pipes, one JSON-RPC message per line. On Windows a
/// copy of the binary marked as a GUI program (the release exe's subsystem), to prove such an exe keeps the pipes.
#[test]
fn the_stdio_bridge_relays_and_says_when_the_launcher_is_off() {
    let f = fx();
    let _s = serial();
    let (_host, _port, _token) = on(f);
    let exe = bridge_exe(f);
    let mut child = std::process::Command::new(&exe)
        .arg("--mcp")
        .stdin(std::process::Stdio::piped())
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::null())
        .spawn()
        .unwrap();
    let mut stdin = child.stdin.take().unwrap();
    let (tx, rx) = std::sync::mpsc::channel::<String>();
    let stdout = child.stdout.take().unwrap();
    std::thread::spawn(move || {
        for l in BufReader::new(stdout).lines().map_while(Result::ok) {
            let _ = tx.send(l);
        }
    });
    let ask = |stdin: &mut std::process::ChildStdin, msg: Value| -> Value {
        writeln!(stdin, "{msg}").unwrap();
        stdin.flush().unwrap();
        let line = rx.recv_timeout(Duration::from_secs(60)).expect("an answer line on stdout");
        serde_json::from_str(&line).unwrap_or_else(|e| panic!("{e}: {line}"))
    };
    let init = ask(&mut stdin, json!({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}}}));
    assert_eq!(init["id"], 1);
    assert_eq!(init["result"]["serverInfo"]["name"], "kiln-launcher", "{init}");
    writeln!(stdin, "{}", json!({"jsonrpc": "2.0", "method": "notifications/initialized"})).unwrap();
    let list = ask(&mut stdin, json!({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}));
    assert_eq!(list["id"], 2);
    assert_eq!(list["result"]["tools"].as_array().map(Vec::len), Some(15), "{list}");
    let st = ask(&mut stdin, json!({"jsonrpc": "2.0", "id": "three", "method": "tools/call", "params": {"name": "status", "arguments": {}}}));
    assert_eq!(st["id"], "three");
    assert!(st["result"]["content"][0]["text"].as_str().unwrap().contains(&f.game_id), "{st}");
    // a Rotate needs nothing from the client: the bridge reads the file again
    mcp::rotate(&f.data).unwrap();
    let again = ask(&mut stdin, json!({"jsonrpc": "2.0", "id": 4, "method": "tools/list"}));
    assert!(again["result"]["tools"].is_array(), "{again}");
    // the switch off: every request gets an error that says what to do
    mcp::apply(Arc::new(TestHost::default()), &f.data, false);
    let off = ask(&mut stdin, json!({"jsonrpc": "2.0", "id": 5, "method": "tools/list"}));
    assert_eq!(off["id"], 5);
    assert!(off["error"]["message"].as_str().unwrap().contains("Let AI assistants manage Kiln"), "{off}");
    // stdin ends: the bridge ends
    drop(stdin);
    let deadline = Instant::now() + Duration::from_secs(20);
    loop {
        if let Some(s) = child.try_wait().unwrap() {
            assert!(s.success(), "{s}");
            break;
        }
        assert!(Instant::now() < deadline, "the bridge did not end with its stdin");
        std::thread::sleep(Duration::from_millis(50));
    }
}

/// The launcher binary `--mcp` runs as: on Windows a copy whose PE header says GUI subsystem (2), as the release build's
/// `windows_subsystem = "windows"` makes it.
fn bridge_exe(f: &Fx) -> PathBuf {
    let exe = PathBuf::from(env!("CARGO_BIN_EXE_kiln-launcher"));
    if !cfg!(windows) {
        return exe;
    }
    let mut b = std::fs::read(&exe).unwrap();
    let pe = u32::from_le_bytes(b[0x3c..0x40].try_into().unwrap()) as usize;
    assert_eq!(&b[pe..pe + 4], b"PE\0\0");
    let subsystem = pe + 24 + 68;
    assert_eq!(u16::from_le_bytes([b[subsystem], b[subsystem + 1]]), 3, "the test binary is a console program");
    b[subsystem..subsystem + 2].copy_from_slice(&2u16.to_le_bytes());
    let gui = f.root.join("kiln-launcher-gui.exe");
    std::fs::write(&gui, b).unwrap();
    gui
}
