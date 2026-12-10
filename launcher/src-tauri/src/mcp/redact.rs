//! (0.2.0-dev.32.36) What a tool answers is the launcher's data as it is: the player's own assistant on this PC sees what
//! the launcher's pages show, paths, the home folder, user and machine names, Steam ids, IP addresses, URLs and logs as
//! they are on disk ([`secrets`] blanks only the values of credential fields: tokens, passwords, keys; launcher.log's
//! audit lines too, super::audit). The support report's redaction (kiln_manage::report) is not used here: it stays on
//! the report that is saved, uploaded or posted (Logs > Save report, Get help), which redacts launcher.log with the rest.

use serde_json::Value;

/// What a credential field's value becomes in an answer.
pub const SECRET: &str = "<secret>";

/// A field that holds a credential: a token, a password, a key, a cookie (never a path, a name, an id, an address or a
/// URL, which answers carry as they are).
pub fn is_credential_key(key: &str) -> bool {
    let k: String = key.to_ascii_lowercase().chars().filter(|c| !matches!(c, '_' | '-')).collect();
    const PART: &[&str] = &["token", "password", "passwd", "passphrase", "secret", "apikey", "cookie", "credential", "privatekey"];
    PART.iter().any(|p| k.contains(p)) || k == "authorization"
}

/// A tool's answer: the string and number values of credential fields ([`is_credential_key`]) anywhere in `v` become
/// [`SECRET`]; everything else stays as it is.
pub fn secrets(mut v: Value) -> Value {
    blank(&mut v);
    v
}

fn blank(v: &mut Value) {
    match v {
        Value::Object(m) => {
            for (k, x) in m.iter_mut() {
                if is_credential_key(k) && (x.is_string() || x.is_number()) {
                    *x = Value::String(SECRET.into());
                } else {
                    blank(x);
                }
            }
        }
        Value::Array(a) => a.iter_mut().for_each(blank),
        _ => {}
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn only_credentials_are_blanked() {
        let v = secrets(json!({
            "path": "/home/kilntester/Games/Enshrouded", "steamId": "76561198012345678", "ip": "203.0.113.7",
            "pageUrl": "https://github.com/example-org/lantern-glow/releases/tag/v2.0.0", "host": "lab-pc", "userName": "kilntester",
            "admin": {"token": "abc", "rconPassword": "hunter2", "api_key": "k", "count": 3},
            "list": [{"sessionCookie": "c", "name": "lantern-glow"}],
        }));
        assert_eq!(v["path"], "/home/kilntester/Games/Enshrouded");
        assert_eq!(v["steamId"], "76561198012345678");
        assert_eq!(v["ip"], "203.0.113.7");
        assert_eq!(v["pageUrl"], "https://github.com/example-org/lantern-glow/releases/tag/v2.0.0");
        assert_eq!((v["host"].as_str(), v["userName"].as_str()), (Some("lab-pc"), Some("kilntester")));
        assert_eq!((v["admin"]["token"].as_str(), v["admin"]["rconPassword"].as_str(), v["admin"]["api_key"].as_str()), (Some(SECRET), Some(SECRET), Some(SECRET)));
        assert_eq!(v["admin"]["count"], 3);
        assert_eq!((v["list"][0]["sessionCookie"].as_str(), v["list"][0]["name"].as_str()), (Some(SECRET), Some("lantern-glow")));
    }
}
