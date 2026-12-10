//! Everything a tool answers goes through the support report's redaction (kiln_manage::report): secret-looking fields
//! blanked (`redact_json`: tokens, passwords, keys, hosts, addresses, urls, account names), then every string and key
//! through `redact` (the home folder as `<home>`, the user and machine names, Steam ids and account names, IP and MAC
//! addresses, mail addresses, secret values in text). Logs also lose the player names they name.

use kiln_manage::report::{self, Redactor};
use serde_json::Value;

/// This machine's redactor (its home folder, user, machine name and Steam accounts).
pub fn redactor() -> Redactor {
    Redactor::current(&crate::state::steam_roots())
}

pub fn text(s: &str, r: &Redactor) -> String {
    report::redact(s, r)
}

/// `v` redacted: secret fields blanked, then each string (and each object key) redacted as text.
pub fn value(mut v: Value, r: &Redactor) -> Value {
    report::redact_json(&mut v);
    walk(v, r)
}

fn walk(v: Value, r: &Redactor) -> Value {
    match v {
        Value::String(s) => Value::String(text(&s, r)),
        Value::Array(a) => Value::Array(a.into_iter().map(|x| walk(x, r)).collect()),
        Value::Object(m) => Value::Object(m.into_iter().map(|(k, x)| (text(&k, r), walk(x, r))).collect()),
        other => other,
    }
}

/// A log's text: its player names too (`Redactor::add_players_from`), as the support report does for logs.
pub fn log_text(s: &str) -> String {
    let mut r = redactor();
    r.add_players_from(s);
    text(s, &r)
}
