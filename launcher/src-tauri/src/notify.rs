//! (0.2.0-dev.32.9) Desktop notifications while the launcher is out of sight (Settings > General > Tray and
//! notifications, "Desktop notifications", on by default). The page knows what needs the player and asks once per event
//! (`tray_notify`, launcher/src/shell/trayNotify.ts): a Kiln update, mod updates, mods that did not start, a game build
//! Kiln has not verified yet. Here, per event key ([`Ledger`]):
//! - **once**: a key is decided once per run of the launcher, whatever the answer (a page loaded again asks again: no
//!   second notification);
//! - **only out of sight** ([`out_of_sight`]): the window hidden (in the tray), minimised, its page hidden, or behind the
//!   running game (not focused while the game runs). An event that comes while the window is in sight is seen there, and
//!   never notified later;
//! - **never spam**: at most [`BURST`] in [`BURST_WINDOW`]; more are dropped (each still once);
//! - **off, or no notifications here** (Steam Deck Game Mode; a Linux without notify-send or gdbus): nothing is shown,
//!   and the key is decided all the same (switching it on later brings no old ones).
//!
//! Shown with what the system already has, as the support replies are (community/posts.rs): Linux `notify-send` with
//! an action (clicking the notification, or its button, brings the launcher forward on the right page: crate::tray::open),
//! without actions where notify-send is older, else the notification service through `gdbus` without a click; Windows a
//! toast through PowerShell whose click does the same (the toast's Activated event, while the PowerShell that showed it
//! waits; the toast expires with that wait). Tauri's notification plugin has no click on the desktop, so it is not used.
//! Words (title, line, the button) come from the page in the launcher's language; nothing else is in a notification.
//!
//! (review) The words hold names from mod manifests and remote catalogs: untrusted. They never become program text:
//! - Windows: the PowerShell script is a constant (`-EncodedCommand`); the toast's XML (its words escaped for XML) and the
//!   app id reach it through environment variables ([`TOAST_XML_VAR`], [`TOAST_APP_VAR`]). A single quote in a word, also
//!   PowerShell's other single quotes (U+2018 to U+201B, which end a '...' string too), is only data there;
//! - Linux: notify-send and gdbus get argument arrays (no shell), the line escaped for the notification's markup (a
//!   name cannot add a link or an image), gdbus's text quoted for GVariant.
//!
//! The processes that wait for a click ([`Waiting`]) are bounded: each at most [`WAIT_MINUTES`], at most [`WAITING_MAX`]
//! at once (a newer one ends the oldest's wait; that notification stays on screen without its click), all ended at the
//! launcher's exit ([`leaving`]). Windows starts PowerShell without a console window (CREATE_NO_WINDOW).

use serde::{Deserialize, Serialize};
use std::collections::{BTreeSet, VecDeque};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tauri::{AppHandle, Manager};

/// At most this many notifications in [`BURST_WINDOW`].
pub const BURST: usize = 3;
pub const BURST_WINDOW: Duration = Duration::from_secs(60);
/// Keys remembered (the oldest go first past this).
const REMEMBER: usize = 512;
/// How long a notification's click is waited for (Windows: the toast expires then too; Linux: notify-send is ended).
const WAIT_MINUTES: u32 = 30;
/// At most this many notifications wait for a click at once (each holds a process: PowerShell is not small).
const WAITING_MAX: usize = BURST;
/// How often a waiting process is looked at (a click acts at most this late).
const WAIT_POLL: Duration = Duration::from_millis(250);
/// A notify-send that fails within this is an older one (no --action or --wait): a plain one is shown instead. One that
/// failed later did show its notification (a notification service that went away): never a second one.
#[cfg_attr(not(target_os = "linux"), allow(dead_code))]
const QUICK_FAIL: Duration = Duration::from_secs(5);
/// Windows: the toast's XML and its app id, for the constant script ([`toast_script`]).
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
const TOAST_XML_VAR: &str = "KILN_TOAST_XML";
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
const TOAST_APP_VAR: &str = "KILN_TOAST_APP";

/// What a notification is about: the page it opens (launcher/src/shell/trayNotify.ts `routeOf`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum Target {
    /// A Kiln update (the launcher's, with the Kiln it brings): Play, the update's notice open.
    Update,
    /// Mod updates: the main list.
    Mods,
    /// Mods that did not start: Play, where the strip says which and why.
    Start,
    /// A game build Kiln has not verified: Play, where the banner says it.
    Build,
    /// A launcher announcement from the live status feed: Play, where the banner is shown.
    Notice,
    /// (0.2.0-dev.32.35) A question from the player's AI assistant (crate::mcp::confirm): the launcher comes forward where
    /// it was; the question's popup shows on every page.
    Ask,
}

/// `tray_notify`'s request.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Note {
    /// One per event ("kiln-update:available:0.2.0-dev.32.9", "mod-start:<game>:<pid>:<written>").
    pub key: String,
    pub target: Target,
    pub title: String,
    pub body: String,
    /// The button's word ("Open Kiln Launcher").
    pub action: String,
    /// The page's own visibility (document.visibilityState): a Wayland compositor does not say when a window is
    /// minimised, the page may.
    #[serde(default = "yes")]
    pub page_visible: bool,
    /// The game runs: a launcher window without the focus is behind it then.
    #[serde(default)]
    pub game_running: bool,
    /// Already said in the game. Remember the key without showing it, also across frontend reloads.
    #[serde(default)]
    pub quiet: bool,
}

fn yes() -> bool {
    true
}

/// What became of a request.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Verdict {
    /// Shown.
    Shown,
    /// This event was decided before.
    Again,
    /// The player sees it in the launcher, or the game already said it (`Note.quiet`).
    InSight,
    /// "Desktop notifications" is off.
    Off,
    /// No notifications on this system.
    Unsupported,
    /// Too many just now.
    TooMany,
}

/// The main window as the system says it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WindowSeen {
    pub visible: bool,
    pub minimized: bool,
    pub focused: bool,
}

/// The launcher is out of the player's sight: hidden (the tray), minimised, its page hidden, or behind the running game.
pub fn out_of_sight(w: WindowSeen, page_visible: bool, game_running: bool) -> bool {
    !w.visible || w.minimized || !page_visible || (game_running && !w.focused)
}

/// Whether this event still needs a desktop notification. Quiet decisions reach the ledger but never the OS.
fn desktop_wanted(note: &Note, w: WindowSeen) -> bool {
    !note.quiet && out_of_sight(w, note.page_visible, note.game_running)
}

/// The events decided this run and the last notifications' times.
#[derive(Debug, Default)]
pub struct Ledger {
    seen: BTreeSet<String>,
    order: VecDeque<String>,
    shown: VecDeque<Instant>,
}

impl Ledger {
    pub const fn new() -> Ledger {
        Ledger { seen: BTreeSet::new(), order: VecDeque::new(), shown: VecDeque::new() }
    }

    /// Decides the event `key` at `now`: once, whatever the answer (see the module docs).
    pub fn admit(&mut self, key: &str, now: Instant, supported: bool, enabled: bool, away: bool) -> Verdict {
        if self.seen.contains(key) {
            return Verdict::Again;
        }
        self.seen.insert(key.to_string());
        self.order.push_back(key.to_string());
        while self.order.len() > REMEMBER {
            if let Some(old) = self.order.pop_front() {
                self.seen.remove(&old);
            }
        }
        if !supported {
            return Verdict::Unsupported;
        }
        if !enabled {
            return Verdict::Off;
        }
        if !away {
            return Verdict::InSight;
        }
        while self.shown.front().is_some_and(|t| now.saturating_duration_since(*t) >= BURST_WINDOW) {
            self.shown.pop_front();
        }
        if self.shown.len() >= BURST {
            return Verdict::TooMany;
        }
        self.shown.push_back(now);
        Verdict::Shown
    }
}

static LEDGER: Mutex<Ledger> = Mutex::new(Ledger::new());

/// A text for a notification: no control characters, no direction overrides (a name cannot turn the rest of the line
/// around), no characters XML refuses, at most `max` characters (it can show on a locked screen; the page sends only
/// names and counts).
pub fn clean(s: &str, max: usize) -> String {
    let unwanted = |c: char| c.is_control() || matches!(c, '\u{200E}' | '\u{200F}' | '\u{202A}'..='\u{202E}' | '\u{2066}'..='\u{2069}' | '\u{FFFE}' | '\u{FFFF}');
    s.chars().filter(|&c| !unwanted(c)).take(max).collect::<String>().trim().to_string()
}

/// Linux: a notification's line for the notification service's markup (`body-markup`: GNOME, KDE, dunst, mako): a name
/// with `<a href>` or `<img>` stays text.
#[cfg_attr(not(any(target_os = "linux", test)), allow(dead_code))]
pub(crate) fn markup_text(s: &str) -> String {
    s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;")
}

/// gdbus: a GVariant string literal.
#[cfg_attr(not(any(target_os = "linux", test)), allow(dead_code))]
fn gvariant_str(s: &str) -> String {
    format!("'{}'", s.replace('\\', "\\\\").replace('\'', "\\'"))
}

// ---------------------------------------------------------------- the processes that wait for a click

/// A notification's process while it waits for a click.
struct Waiter {
    id: u64,
    child: Mutex<std::process::Child>,
    /// Ended by the launcher (its exit, a newer notification, the time limit), not by itself.
    ended: AtomicBool,
}

impl Waiter {
    fn end(&self) {
        self.ended.store(true, Ordering::SeqCst);
        let mut c = self.child.lock().unwrap_or_else(|e| e.into_inner());
        let _ = c.kill();
        // reaped here: no zombie, and the waiting thread reads the status this left
        let _ = c.wait();
    }
}

/// What became of a notification's process.
#[derive(Debug, PartialEq, Eq)]
enum Ran {
    /// It ended by itself: whether it succeeded, what it printed, and whether that was quick ([`QUICK_FAIL`]).
    Done { ok: bool, out: String, quick: bool },
    /// The launcher ended it (the time limit, a newer notification, the launcher's exit).
    Ended,
    /// It could not start, or the launcher is quitting.
    NotStarted,
}

/// The processes waiting for a click: at most `max` at once, none past its limit, none after [`Waiting::end_all`].
struct Waiting {
    list: Mutex<Vec<Arc<Waiter>>>,
    leaving: AtomicBool,
    next: AtomicU64,
    max: usize,
}

impl Waiting {
    const fn new(max: usize) -> Waiting {
        Waiting { list: Mutex::new(Vec::new()), leaving: AtomicBool::new(false), next: AtomicU64::new(1), max }
    }

    fn leaving(&self) -> bool {
        self.leaving.load(Ordering::SeqCst)
    }

    /// Starts `cmd` (stdout read when it ends: these print a word) and waits for it, at most `limit`.
    fn run(&self, mut cmd: Command, limit: Duration) -> Ran {
        if self.leaving() {
            return Ran::NotStarted;
        }
        let started = Instant::now();
        let Ok(child) = cmd.stdout(Stdio::piped()).spawn() else { return Ran::NotStarted };
        let w = Arc::new(Waiter { id: self.next.fetch_add(1, Ordering::SeqCst), child: Mutex::new(child), ended: AtomicBool::new(false) });
        let out_of_room = {
            let mut list = self.list.lock().unwrap_or_else(|e| e.into_inner());
            list.push(w.clone());
            let over = list.len().saturating_sub(self.max);
            list.drain(..over).collect::<Vec<_>>()
        };
        for old in out_of_room {
            old.end();
        }
        // the exit may have ended the others just before this one was listed
        if self.leaving() {
            w.end();
        }
        loop {
            let polled = w.child.lock().unwrap_or_else(|e| e.into_inner()).try_wait();
            match polled {
                Ok(Some(_)) => break,
                Ok(None) if started.elapsed() < limit => std::thread::sleep(WAIT_POLL),
                _ => {
                    w.end();
                    break;
                }
            }
        }
        self.list.lock().unwrap_or_else(|e| e.into_inner()).retain(|x| x.id != w.id);
        if w.ended.load(Ordering::SeqCst) {
            return Ran::Ended;
        }
        let mut c = w.child.lock().unwrap_or_else(|e| e.into_inner());
        let ok = c.try_wait().ok().flatten().is_some_and(|s| s.success());
        let mut out = String::new();
        if let Some(o) = c.stdout.take() {
            use std::io::Read;
            let _ = o.take(64 * 1024).read_to_string(&mut out);
        }
        Ran::Done { ok, out, quick: started.elapsed() < QUICK_FAIL }
    }

    /// Every process still waiting ends now, and none starts after.
    fn end_all(&self) {
        self.leaving.store(true, Ordering::SeqCst);
        let all = std::mem::take(&mut *self.list.lock().unwrap_or_else(|e| e.into_inner()));
        for w in all {
            w.end();
        }
    }

    #[cfg(all(test, unix))]
    fn waiting(&self) -> usize {
        self.list.lock().unwrap_or_else(|e| e.into_inner()).len()
    }
}

static WAITING: Waiting = Waiting::new(WAITING_MAX);

/// The limit of one notification's wait for its click.
fn wait_limit() -> Duration {
    Duration::from_secs(u64::from(WAIT_MINUTES) * 60)
}

/// At the launcher's exit (`RunEvent::Exit`): every notification still waiting for a click lets go of its process (no
/// PowerShell or notify-send outlives the launcher), and no new one is shown.
pub fn leaving() {
    WAITING.end_all();
}

/// Notifications can be shown here: Windows (PowerShell's toasts); Linux outside Game Mode with notify-send or gdbus.
pub fn supported() -> bool {
    #[cfg(windows)]
    return true;
    #[cfg(target_os = "linux")]
    return !crate::deck::detect::current().gamescope
        && (kiln_manage::util::which("notify-send").is_some() || kiln_manage::util::which("gdbus").is_some());
    #[cfg(not(any(windows, target_os = "linux")))]
    return false;
}

/// `tray_notify`: decides the event and shows it when it is to be shown (on its own thread: nothing waits for it).
pub fn notify(app: &AppHandle, note: Note) -> Verdict {
    let w = app.get_webview_window("main").map(|w| WindowSeen {
        visible: w.is_visible().unwrap_or(true),
        minimized: w.is_minimized().unwrap_or(false),
        focused: w.is_focused().unwrap_or(true),
    });
    // no main window: the launcher is quitting
    let away = w.is_some_and(|w| desktop_wanted(&note, w));
    let enabled = crate::state::read_settings().map(|s| s.desktop_notifications).unwrap_or(true);
    let verdict = LEDGER.lock().unwrap_or_else(|e| e.into_inner()).admit(&note.key, Instant::now(), supported(), enabled, away);
    if verdict == Verdict::Shown {
        // the key holds mod ids and versions from catalogs: one clean line in launcher.log
        crate::commands::app::launcher_log("notify", &format!("a desktop notification ({:?}): {}", note.target, clean(&note.key, 200)));
        let (title, body, action) = (clean(&note.title, 120), clean(&note.body, 300), clean(&note.action, 40));
        let (app, target) = (app.clone(), note.target);
        let _ = std::thread::Builder::new().name("kiln-notify".into()).spawn(move || {
            show(&app, &title, &body, &action, move |app| crate::tray::open(app, Some(target)));
        });
    }
    verdict
}

#[cfg(target_os = "linux")]
fn show(app: &AppHandle, title: &str, body: &str, action: &str, then: impl FnOnce(&AppHandle)) {
    // the line as text in the server's markup (servers without markup show it as it is)
    let body = &markup_text(body);
    if let Some(exe) = kiln_manage::util::which("notify-send") {
        // notify-send waits (--wait) and prints the action's key: "default" is a click on the notification itself, "open"
        // its button (servers that draw buttons). A server that keeps notifications until dismissed (GNOME's list, mako)
        // keeps it waiting: WAITING ends it after its limit.
        let mut cmd = kiln_manage::hostenv::command(&exe);
        cmd.args(["--app-name=Kiln Launcher", "--icon=kiln-launcher", "--hint=string:desktop-entry:kiln-launcher",
                &format!("--action=default={action}"), &format!("--action=open={action}"), "--wait", "--", title, body])
            .stdin(Stdio::null()).stderr(Stdio::null());
        match WAITING.run(cmd, wait_limit()) {
            Ran::Done { ok: true, out, .. } => {
                if matches!(out.trim(), "default" | "open") {
                    then(app);
                }
                return;
            }
            // shown, then ended by the launcher (its limit, newer ones, the exit), or failed after a while: never twice
            Ran::Ended | Ran::Done { quick: false, .. } => return,
            Ran::NotStarted if WAITING.leaving() => return,
            // an older notify-send without actions (it refused the options at once): a plain one
            Ran::Done { .. } | Ran::NotStarted => {
                if kiln_manage::hostenv::command(&exe).args(["--app-name=Kiln Launcher", "--icon=kiln-launcher", "--", title, body])
                    .stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).status().is_ok_and(|s| s.success())
                {
                    return;
                }
            }
        }
    }
    // the notification service without notify-send: no click
    if let Some(exe) = kiln_manage::util::which("gdbus") {
        let _ = kiln_manage::hostenv::command(&exe)
            .args(["call", "--session", "--dest", "org.freedesktop.Notifications", "--object-path", "/org/freedesktop/Notifications",
                "--method", "org.freedesktop.Notifications.Notify", "'Kiln Launcher'", "0", "'kiln-launcher'", &gvariant_str(title),
                &gvariant_str(body), "[]", "{}", "10000"])
            .stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).status();
    }
}

#[cfg(windows)]
fn show(app: &AppHandle, title: &str, body: &str, action: &str, then: impl FnOnce(&AppHandle)) {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    // Windows' own PowerShell by its full path (not a powershell.exe found first next to the launcher or on PATH)
    let ps = std::env::var_os("SystemRoot").map(std::path::PathBuf::from)
        .map(|r| r.join("System32").join("WindowsPowerShell").join("v1.0").join("powershell.exe"))
        .filter(|p| p.is_file())
        .unwrap_or_else(|| "powershell.exe".into());
    let mut cmd = Command::new(ps);
    // the script is a constant; the words reach it only as data (module docs)
    cmd.args(["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-EncodedCommand", &encoded_command(&toast_script())])
        .env(TOAST_XML_VAR, toast_xml(title, body, action))
        .env(TOAST_APP_VAR, app_id(app))
        .creation_flags(CREATE_NO_WINDOW)
        .stdin(Stdio::null()).stderr(Stdio::null());
    // the script ends by itself after WAIT_MINUTES; a minute more before it is ended
    if let Ran::Done { out, .. } = WAITING.run(cmd, wait_limit() + Duration::from_secs(60))
        && out.lines().any(|l| l.trim() == "go")
    {
        then(app);
    }
}

#[cfg(not(any(target_os = "linux", windows)))]
fn show(_app: &AppHandle, _title: &str, _body: &str, _action: &str, _then: impl FnOnce(&AppHandle)) {}

/// Windows: the toast's app: the launcher's own (its Start menu shortcut carries the bundle id as its AppUserModelID:
/// Tauri's NSIS installer sets it) when that shortcut is there, else PowerShell's (a portable copy, a development run).
#[cfg(windows)]
fn app_id(app: &AppHandle) -> String {
    let installed = std::env::var_os("APPDATA").map(std::path::PathBuf::from)
        .map(|d| d.join("Microsoft").join("Windows").join("Start Menu").join("Programs").join("Kiln Launcher.lnk"))
        .is_some_and(|p| p.is_file());
    if installed { app.config().identifier.clone() } else { POWERSHELL_APP_ID.to_string() }
}

/// PowerShell's own AppUserModelID: a desktop program without a Start menu shortcut of its own may show toasts under it.
#[cfg(windows)]
const POWERSHELL_APP_ID: &str = "{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\WindowsPowerShell\\v1.0\\powershell.exe";

/// The toast's XML: the title, the line, one button; a click on the toast or its button activates it (foreground).
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn toast_xml(title: &str, body: &str, action: &str) -> String {
    let x = |s: &str| s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;").replace('\'', "&apos;");
    format!(
        "<toast launch=\"kiln-open\"><visual><binding template=\"ToastGeneric\"><text>{}</text><text>{}</text></binding></visual><actions><action content=\"{}\" arguments=\"kiln-open\"/></actions></toast>",
        x(title), x(body), x(action))
}

/// The PowerShell that shows the toast and waits for its click (prints "go"), its dismissal by the player, a failure, or
/// the end of [`WAIT_MINUTES`] (the toast expires then: a click after nobody waits does nothing). A constant: the toast's
/// XML and the app id come from the environment ([`TOAST_XML_VAR`], [`TOAST_APP_VAR`]), so no word is ever script text.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn toast_script() -> String {
    format!(
        "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] > $null\n\
         [Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom.XmlDocument, ContentType = WindowsRuntime] > $null\n\
         $d = New-Object Windows.Data.Xml.Dom.XmlDocument\n\
         $d.LoadXml($env:{xml})\n\
         $t = [Windows.UI.Notifications.ToastNotification]::new($d)\n\
         $t.ExpirationTime = [DateTimeOffset]::Now.AddMinutes({m})\n\
         Register-ObjectEvent -InputObject $t -EventName Activated -SourceIdentifier kilnGo > $null\n\
         Register-ObjectEvent -InputObject $t -EventName Dismissed -SourceIdentifier kilnGone > $null\n\
         Register-ObjectEvent -InputObject $t -EventName Failed -SourceIdentifier kilnFailed > $null\n\
         [Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($env:{id}).Show($t)\n\
         $until = [DateTime]::Now.AddMinutes({m})\n\
         while ([DateTime]::Now -lt $until) {{\n\
         \x20 $e = Wait-Event -Timeout 60\n\
         \x20 if (-not $e) {{ continue }}\n\
         \x20 Remove-Event -EventIdentifier $e.EventIdentifier\n\
         \x20 if ($e.SourceIdentifier -eq 'kilnGo') {{ 'go'; break }}\n\
         \x20 if ($e.SourceIdentifier -eq 'kilnFailed') {{ break }}\n\
         \x20 if ($e.SourceIdentifier -eq 'kilnGone' -and [string]$e.SourceEventArgs.Reason -ne 'TimedOut') {{ break }}\n\
         }}\n",
        xml = TOAST_XML_VAR, id = TOAST_APP_VAR, m = WAIT_MINUTES)
}

/// `-EncodedCommand`: the script as base64 of its UTF-16LE (no quoting of the script on the command line at all).
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn encoded_command(script: &str) -> String {
    let bytes: Vec<u8> = script.encode_utf16().flat_map(|u| u.to_le_bytes()).collect();
    base64(&bytes)
}

#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn base64(bytes: &[u8]) -> String {
    const A: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(bytes.len().div_ceil(3) * 4);
    for c in bytes.chunks(3) {
        let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
        out.push(A[(n >> 18) as usize & 63] as char);
        out.push(A[(n >> 12) as usize & 63] as char);
        out.push(if c.len() > 1 { A[(n >> 6) as usize & 63] as char } else { '=' });
        out.push(if c.len() > 2 { A[n as usize & 63] as char } else { '=' });
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    const SHOWN: WindowSeen = WindowSeen { visible: true, minimized: false, focused: true };

    #[test]
    fn out_of_sight_is_hidden_minimised_a_hidden_page_or_behind_the_running_game() {
        assert!(!out_of_sight(SHOWN, true, false), "in front");
        assert!(!out_of_sight(SHOWN, true, true), "in front while the game runs (a second screen)");
        assert!(!out_of_sight(WindowSeen { focused: false, ..SHOWN }, true, false), "beside other windows, no game");
        assert!(out_of_sight(WindowSeen { visible: false, ..SHOWN }, true, false), "hidden in the tray");
        assert!(out_of_sight(WindowSeen { minimized: true, ..SHOWN }, true, false), "minimised");
        assert!(out_of_sight(SHOWN, false, false), "the page says it is hidden (Wayland's minimise)");
        assert!(out_of_sight(WindowSeen { focused: false, ..SHOWN }, true, true), "behind the running game");
    }

    #[test]
    fn each_event_is_decided_once_whatever_the_answer() {
        let mut l = Ledger::new();
        let t = Instant::now();
        assert_eq!(l.admit("kiln-update:available:1", t, true, true, true), Verdict::Shown);
        assert_eq!(l.admit("kiln-update:available:1", t, true, true, true), Verdict::Again, "never twice");
        assert_eq!(l.admit("mod-start:a", t, true, true, false), Verdict::InSight);
        assert_eq!(l.admit("mod-start:a", t, true, true, true), Verdict::Again, "seen in the window: never notified later");
        assert_eq!(l.admit("build:x", t, true, false, true), Verdict::Off);
        assert_eq!(l.admit("build:x", t, true, true, true), Verdict::Again, "switched on later: no old ones");
        assert_eq!(l.admit("mods:y", t, false, true, true), Verdict::Unsupported);
        assert_eq!(l.admit("mods:y", t, true, true, true), Verdict::Again);
    }

    #[test]
    fn quiet_game_notices_survive_a_frontend_reload_without_using_the_burst() {
        let mut l = Ledger::new();
        let t = Instant::now();
        let mut n: Note = serde_json::from_str(r#"{"key":"mod-start:a","target":"start","title":"t","body":"b","action":"a","pageVisible":false,"gameRunning":true,"quiet":true}"#).unwrap();
        let hidden = WindowSeen { visible: false, ..SHOWN };
        assert!(n.quiet);
        assert!(!desktop_wanted(&n, hidden));
        assert_eq!(l.admit(&n.key, t, true, true, desktop_wanted(&n, hidden)), Verdict::InSight);
        // The game closes and the frontend reloads: its new NotifyMemory sends the same start, no longer quiet.
        n.game_running = false;
        n.quiet = false;
        assert!(desktop_wanted(&n, hidden));
        assert_eq!(l.admit(&n.key, t, true, true, desktop_wanted(&n, hidden)), Verdict::Again);
        // Failures first learned after a different start closed still show.
        n.key = "mod-start:b".into();
        assert_eq!(l.admit(&n.key, t, true, true, desktop_wanted(&n, hidden)), Verdict::Shown);
        for i in 1..BURST {
            assert_eq!(l.admit(&format!("update:{i}"), t, true, true, true), Verdict::Shown);
        }
    }

    #[test]
    fn never_more_than_a_burst_in_a_minute() {
        let mut l = Ledger::new();
        let t = Instant::now();
        for i in 0..BURST {
            assert_eq!(l.admit(&format!("k{i}"), t, true, true, true), Verdict::Shown);
        }
        assert_eq!(l.admit("one-too-many", t + Duration::from_secs(10), true, true, true), Verdict::TooMany);
        assert_eq!(l.admit("one-too-many", t + BURST_WINDOW * 2, true, true, true), Verdict::Again, "dropped, still once");
        assert_eq!(l.admit("later", t + BURST_WINDOW, true, true, true), Verdict::Shown, "a minute on: room again");
        // decisions that show nothing take no room
        let mut l = Ledger::new();
        for i in 0..10 {
            assert_eq!(l.admit(&format!("s{i}"), t, true, true, false), Verdict::InSight);
        }
        assert_eq!(l.admit("away", t, true, true, true), Verdict::Shown);
    }

    #[test]
    fn the_ledger_forgets_the_oldest_keys_past_its_size() {
        let mut l = Ledger::new();
        let t = Instant::now();
        for i in 0..REMEMBER + 5 {
            l.admit(&format!("k{i}"), t, true, true, false);
        }
        assert_eq!(l.seen.len(), REMEMBER);
        assert_eq!(l.admit(&format!("k{}", REMEMBER + 4), t, true, true, false), Verdict::Again);
    }

    #[test]
    fn a_request_reads_as_the_page_sends_it() {
        let n: Note = serde_json::from_str(r#"{"key":"mods:a@2","target":"mods","title":"Mod updates","body":"2 mods","action":"Open Kiln Launcher","pageVisible":false,"gameRunning":true}"#).unwrap();
        assert_eq!(n.target, Target::Mods);
        assert!(!n.page_visible && n.game_running);
        let n: Note = serde_json::from_str(r#"{"key":"k","target":"build","title":"t","body":"b","action":"a"}"#).unwrap();
        assert!(n.page_visible && !n.game_running && !n.quiet, "an older page: visible, no game, not quiet");
        assert_eq!(serde_json::to_value(Verdict::InSight).unwrap(), "inSight");
    }

    #[test]
    fn texts_lose_control_characters_and_their_tail() {
        assert_eq!(clean("Kiln\n0.2.0\u{7}", 120), "Kiln0.2.0");
        assert_eq!(clean("abcdef", 3), "abc");
        // (review) a direction override in a mod name cannot turn the line around; XML's refused characters go
        assert_eq!(clean("Vein\u{202E}gnp.exe\u{2066}x\u{FFFF}", 120), "Veingnp.exex");
    }

    /// (review) The words are untrusted (mod manifests, catalogs): the script never holds them. PowerShell ends a '...'
    /// string at ' and at U+2018 to U+201B as well, so doubling ' alone was not enough.
    #[test]
    fn the_toast_script_is_a_constant_and_its_words_reach_it_as_data() {
        let script = toast_script();
        assert!(script.contains("$d.LoadXml($env:KILN_TOAST_XML)"), "{script}");
        assert!(script.contains("CreateToastNotifier($env:KILN_TOAST_APP)"));
        assert!(script.contains("'go'; break"));
        assert!(script.contains("AddMinutes(30)"));
        // nothing of a word can be in it: it takes none
        for evil in ["x\u{2019}); Start-Process calc; (\u{2018}", "x'); Start-Process calc; ('", "$(Start-Process calc)"] {
            let xml = toast_xml(evil, evil, evil);
            assert!(!script.contains(evil));
            assert!(!xml.contains('\''), "{xml}");
        }
        let xml = toast_xml("Mods <did not> start", "\"Vein\" & 'Ore'", "Open");
        assert!(xml.contains("Mods &lt;did not&gt; start"));
        assert!(xml.contains("&quot;Vein&quot; &amp; &apos;Ore&apos;"));
        assert!(!xml.contains("<did"), "a word cannot add an element");
        assert_eq!(base64(b""), "");
        assert_eq!(base64(b"f"), "Zg==");
        assert_eq!(base64(b"fo"), "Zm8=");
        assert_eq!(base64(b"foo"), "Zm9v");
        assert_eq!(base64(b"foobar"), "Zm9vYmFy");
        // "a" in UTF-16LE is 61 00
        assert_eq!(encoded_command("a"), "YQA=");
    }

    #[test]
    fn linux_lines_stay_text_in_the_markup_and_gdbus_quotes_its_strings() {
        assert_eq!(markup_text("<a href=\"https://x\">Vein</a> & <img src=\"file:///etc/passwd\">"),
            "&lt;a href=\"https://x\"&gt;Vein&lt;/a&gt; &amp; &lt;img src=\"file:///etc/passwd\"&gt;");
        assert_eq!(gvariant_str("It's a \\ b"), "'It\\'s a \\\\ b'");
    }

    #[cfg(unix)]
    fn sleeper(secs: &str) -> Command {
        let mut c = Command::new("sleep");
        c.arg(secs).stdin(Stdio::null()).stderr(Stdio::null());
        c
    }

    /// (review) A notification's process never waits for ever, never outlives the launcher, and only a few wait at once.
    #[cfg(unix)]
    #[test]
    fn waiting_processes_end_by_their_limit_by_newer_ones_and_at_the_exit() {
        // by itself: its word
        let w = Waiting::new(2);
        let mut c = Command::new("sh");
        c.args(["-c", "echo default"]).stdin(Stdio::null());
        assert_eq!(w.run(c, Duration::from_secs(20)), Ran::Done { ok: true, out: "default\n".into(), quick: true });
        let mut c = Command::new("sh");
        c.args(["-c", "exit 3"]).stdin(Stdio::null());
        assert!(matches!(w.run(c, Duration::from_secs(20)), Ran::Done { ok: false, quick: true, .. }));
        // its limit
        let t = Instant::now();
        assert_eq!(w.run(sleeper("30"), Duration::from_millis(300)), Ran::Ended);
        assert!(t.elapsed() < Duration::from_secs(5));
        assert_eq!(w.waiting(), 0);
        // a newer one past the room ends the oldest
        let w = Arc::new(Waiting::new(1));
        let first = { let w = w.clone(); std::thread::spawn(move || w.run(sleeper("30"), Duration::from_secs(60))) };
        while w.waiting() < 1 { std::thread::sleep(Duration::from_millis(20)); }
        let second = { let w = w.clone(); std::thread::spawn(move || w.run(sleeper("30"), Duration::from_secs(60))) };
        assert_eq!(first.join().unwrap(), Ran::Ended);
        while w.waiting() < 1 { std::thread::sleep(Duration::from_millis(20)); }
        // the exit ends the rest, and nothing starts after it
        let t = Instant::now();
        w.end_all();
        assert_eq!(second.join().unwrap(), Ran::Ended);
        assert!(t.elapsed() < Duration::from_secs(5));
        assert_eq!(w.waiting(), 0);
        assert_eq!(w.run(sleeper("30"), Duration::from_secs(60)), Ran::NotStarted);
    }
}
