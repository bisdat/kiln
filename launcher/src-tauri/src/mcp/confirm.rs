//! The confirm popup: a destructive tool (and a package not built on this PC) runs only after the player clicks Yes in
//! the launcher. [`ask`] sends `kiln://mcp-confirm` with the question to the page and waits for `mcp_confirm_answer`;
//! no answer within the time (the player is away, the page is closed) is No. Every answer goes into launcher.log.
//! `mcp_status` lists the questions still open, for a page that was reloaded while one waited.

use super::host::Host;
use kiln_manage::Error;
use serde::Serialize;
use std::collections::HashMap;
use std::sync::Mutex;
use std::time::Duration;
use tokio::sync::oneshot;

/// The event: `{state: "ask", ...Ask}` to show a question, `{state: "gone", id}` when it is no longer open.
pub const EVENT: &str = "kiln://mcp-confirm";
/// How long a question waits for the player.
pub const TIMEOUT: Duration = Duration::from_secs(120);

/// One question for the player.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Ask {
    pub id: String,
    /// The tool that asks (`server_remove`).
    pub tool: String,
    /// What will happen, in one sentence ("Remove the server Lab and its files").
    pub title: String,
    /// What it touches, one line each (names, folders, sizes).
    pub details: Vec<String>,
    pub timeout_s: u64,
}

/// What became of a question.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Answer {
    Yes,
    No,
    /// Nobody answered in time.
    TimedOut,
}

type Waiting = HashMap<String, (u64, Ask, oneshot::Sender<bool>)>;
static PENDING: Mutex<Option<Waiting>> = Mutex::new(None);
static SEQ: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);

fn pending_map<R>(f: impl FnOnce(&mut Waiting) -> R) -> R {
    let mut g = PENDING.lock().unwrap_or_else(|e| e.into_inner());
    f(g.get_or_insert_with(HashMap::new))
}

/// Asks the player and waits for the answer (at most `timeout`).
pub async fn ask(host: &dyn Host, tool: &str, title: &str, details: Vec<String>, timeout: Duration) -> Answer {
    let id = match kiln_manage::util::random_bytes::<8>() {
        Ok(b) => format!("ask-{}", kiln_manage::hash::hex(&b)),
        Err(_) => return Answer::No,
    };
    let ask = Ask { id: id.clone(), tool: tool.to_string(), title: title.to_string(), details, timeout_s: timeout.as_secs() };
    let (tx, rx) = oneshot::channel();
    let seq = SEQ.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    pending_map(|m| m.insert(id.clone(), (seq, ask.clone(), tx)));
    let mut shown = serde_json::to_value(&ask).unwrap_or_default();
    shown["state"] = "ask".into();
    host.emit(EVENT, shown);
    let answer = match tokio::time::timeout(timeout, rx).await {
        Ok(Ok(true)) => Answer::Yes,
        Ok(Ok(false)) => Answer::No,
        Ok(Err(_)) | Err(_) => Answer::TimedOut,
    };
    pending_map(|m| m.remove(&id));
    host.emit(EVENT, serde_json::json!({"state": "gone", "id": id}));
    super::audit::event(&format!("{tool}: the player was asked \"{title}\": {}", match answer {
        Answer::Yes => "yes",
        Answer::No => "no",
        Answer::TimedOut => "no answer (refused)",
    }));
    answer
}

/// The player's click (`mcp_confirm_answer`).
pub fn answer(id: &str, yes: bool) -> Result<(), Error> {
    match pending_map(|m| m.remove(id)) {
        Some((_, _, tx)) => {
            let _ = tx.send(yes);
            Ok(())
        }
        None => Err(Error::not_found("That question is no longer open.")),
    }
}

/// The questions waiting now, oldest first.
pub fn pending() -> Vec<Ask> {
    let mut v: Vec<(u64, Ask)> = pending_map(|m| m.values().map(|(n, a, _)| (*n, a.clone())).collect());
    v.sort_by_key(|(n, _)| *n);
    v.into_iter().map(|(_, a)| a).collect()
}
