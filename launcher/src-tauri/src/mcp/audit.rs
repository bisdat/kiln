//! What the MCP server writes into launcher.log (area `mcp`): its start, stop and Rotate, every state-changing tool call
//! with its arguments (credentials blanked) and outcome, every confirm popup's answer, and refused requests (once a
//! minute per reason, with the count since). Read-only calls are not logged one by one. launcher.log is the player's own
//! file and is written as it is, like its other lines; a support report redacts it when it is built.

use serde_json::Value;
use std::collections::HashMap;
use std::sync::Mutex;
use std::time::{Duration, Instant};

pub const AREA: &str = "mcp";

/// One line.
pub fn event(line: &str) {
    crate::commands::app::launcher_log(AREA, line);
}

/// A state-changing call (a change or destructive tool): its name, its arguments as the agent sent them (credential
/// fields blanked, at most 600 characters) and what came of it.
pub fn change(tool: &str, args: &Value, outcome: &str) {
    let args = super::redact::secrets(args.clone()).to_string();
    let args: String = args.chars().take(600).collect();
    let outcome: String = outcome.chars().filter(|c| !c.is_control()).take(600).collect();
    event(&format!("tool {tool} {args}: {outcome}"));
}

/// A request the server refused before any tool ran (no token, a foreign Host, a browser's Origin): at most one line a
/// minute per reason, with how many were refused since the last one.
pub fn refused(reason: &'static str) {
    static SEEN: Mutex<Option<HashMap<&'static str, (Instant, u64)>>> = Mutex::new(None);
    let mut g = SEEN.lock().unwrap_or_else(|e| e.into_inner());
    let m = g.get_or_insert_with(HashMap::new);
    let now = Instant::now();
    let e = m.entry(reason).or_insert((now - Duration::from_secs(61), 0));
    e.1 += 1;
    if now.duration_since(e.0) >= Duration::from_secs(60) {
        let n = std::mem::take(&mut e.1);
        e.0 = now;
        drop(g);
        event(&format!("refused {n} request(s): {reason}"));
    }
}
