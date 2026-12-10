//! (0.2.0-dev.32.36) The size cap on every tool's answer ([`super::tools::call`]): an answer longer than [`MAX_BYTES`]
//! is shortened as JSON, never cut as text, so it always parses. The longest arrays lose their last items and the longest
//! strings their end, the biggest first, until the answer fits; the answer then says `"truncated": true` and, in
//! `truncation`, what was shortened (JSON pointers), the cap and the tool or argument that gives the whole data.
//! (32.35 cut a server's task result, 870 capability rows, at 200 KiB of text: the agent got JSON that did not parse.)

use serde_json::{Map, Value, json};
use std::collections::BTreeMap;

/// The most bytes one answer's text carries.
pub const MAX_BYTES: usize = 200 * 1024;

/// A string this short is never shortened (an id, a name, a state).
const MIN_STRING: usize = 64;
/// The most shortened places an answer names (the count of the rest follows).
const MAX_NOTES: usize = 20;

/// What was shortened at one place.
struct Cut {
    what: &'static str,
    was: usize,
    kept: usize,
}

/// `v` as pretty JSON of at most `max` bytes ([`fit_with`] pretty).
pub fn fit(v: Value, max: usize, hint: &str) -> String {
    fit_with(v, max, hint, true)
}

/// `v` as JSON (pretty or compact) of at most `max` bytes: as it is when it fits; else shortened (arrays, strings, and as
/// a last step an object's keys) with `"truncated": true` and a `truncation` note naming `hint` (an object gets both
/// keys; any other value comes back as `{"truncated", "truncation", "value"}`). Valid JSON whatever `v` is.
pub fn fit_with(v: Value, max: usize, hint: &str, pretty: bool) -> String {
    let text = |v: &Value| (if pretty { serde_json::to_string_pretty(v) } else { serde_json::to_string(v) }).unwrap_or_default();
    let whole = text(&v);
    if whole.len() <= max {
        return whole;
    }
    let mut v = v;
    let mut cuts = BTreeMap::new();
    loop {
        let shrunk = shrink(&mut v, &mut String::new(), &mut cuts);
        // the note's own size depends on the cuts: the answer as it goes out is checked once it may fit
        let said = note(&cuts, max, hint);
        if !shrunk || text(&v).len() + text(&said).len() + 64 <= max {
            let out = text(&wrap(v.clone(), said));
            if out.len() <= max {
                return out;
            }
            if !shrunk {
                break;
            }
        }
    }
    // nothing left to shorten (a huge number or key?): the note alone
    let out = text(&json!({"truncated": true, "truncation": {"limitBytes": max, "note": "The answer was too large to shorten: none of it is shown.", "hint": hint}}));
    if out.len() <= max { out } else { r#"{"truncated":true}"#.into() }
}

/// The compact JSON size of `v`.
fn size(v: &Value) -> usize {
    struct Count(usize);
    impl std::io::Write for Count {
        fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
            self.0 += b.len();
            Ok(b.len())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }
    let mut c = Count(0);
    let _ = serde_json::to_writer(&mut c, v);
    c.0
}

fn pointer_push(path: &mut String, key: &str) {
    path.push('/');
    path.push_str(&key.replace('~', "~0").replace('/', "~1"));
}

fn record(cuts: &mut BTreeMap<String, Cut>, path: &str, what: &'static str, was: usize, kept: usize) {
    cuts.entry(path.to_string()).or_insert(Cut { what, was, kept }).kept = kept;
}

/// Shortens the biggest thing in `v` once (halves an array, a string or, when nothing else is left, an object's keys).
/// false: nothing in `v` can be shortened.
fn shrink(v: &mut Value, path: &mut String, cuts: &mut BTreeMap<String, Cut>) -> bool {
    match v {
        Value::String(s) => {
            if s.len() <= MIN_STRING {
                return false;
            }
            let was = cuts.get(path.as_str()).map_or(s.len(), |c| c.was);
            let mut at = s.len() / 2;
            while !s.is_char_boundary(at) {
                at -= 1;
            }
            s.truncate(at);
            record(cuts, path, "bytes", was, at);
            true
        }
        Value::Array(a) => {
            if a.is_empty() {
                return false;
            }
            let sizes: Vec<usize> = a.iter().map(size).collect();
            let total: usize = sizes.iter().sum();
            let (big_at, big) = sizes.iter().copied().enumerate().max_by_key(|(_, n)| *n).unwrap_or((0, 0));
            // one item is most of the array: shorten inside it before dropping items
            if a.len() == 1 || big * 2 > total {
                let len = path.len();
                pointer_push(path, &big_at.to_string());
                let done = shrink(&mut a[big_at], path, cuts);
                path.truncate(len);
                if done {
                    return true;
                }
            }
            let was = cuts.get(path.as_str()).map_or(a.len(), |c| c.was);
            let keep = a.len() / 2;
            a.truncate(keep);
            record(cuts, path, "items", was, keep);
            true
        }
        Value::Object(m) => {
            let mut by_size: Vec<(usize, String)> = m.iter().map(|(k, x)| (size(x), k.clone())).collect();
            by_size.sort_by(|a, b| b.0.cmp(&a.0));
            for (_, k) in &by_size {
                let len = path.len();
                pointer_push(path, k);
                let done = m.get_mut(k).is_some_and(|x| shrink(x, path, cuts));
                path.truncate(len);
                if done {
                    return true;
                }
            }
            if m.len() < 2 {
                return false;
            }
            // only small values left, but very many of them: the object keeps half its keys
            let was = cuts.get(path.as_str()).map_or(m.len(), |c| c.was);
            let keep = m.len() / 2;
            let kept: Map<String, Value> = std::mem::take(m).into_iter().take(keep).collect();
            *m = kept;
            record(cuts, path, "keys", was, keep);
            true
        }
        _ => false,
    }
}

/// The truncation note: the cap, what was shortened, where the whole data is.
fn note(cuts: &BTreeMap<String, Cut>, max: usize, hint: &str) -> Value {
    let places: Vec<Value> = cuts
        .iter()
        .take(MAX_NOTES)
        .map(|(at, c)| {
            let at = if at.is_empty() { "/".to_string() } else { at.clone() };
            json!({"at": at, c.what: c.was, "kept": c.kept})
        })
        .collect();
    let mut note = json!({
        "limitBytes": max,
        "note": "Longer than the cap: each place in cut (a JSON pointer) keeps only its first items or bytes.",
        "cut": places,
        "hint": hint,
    });
    if cuts.len() > MAX_NOTES {
        note["moreCuts"] = (cuts.len() - MAX_NOTES).into();
    }
    note
}

/// `v` with the truncation note.
fn wrap(v: Value, note: Value) -> Value {
    match v {
        Value::Object(mut m) => {
            m.insert("truncated".into(), true.into());
            m.insert("truncation".into(), note);
            Value::Object(m)
        }
        other => json!({"truncated": true, "truncation": note, "value": other}),
    }
}

/// Where a tool's whole data is, for the truncation note.
pub fn hint(tool: &str) -> &'static str {
    match tool {
        "task_get" => "A server task's result is a summary; server_status with \"capabilities\": true (or \"not_ok\", \"missing\", \
                       \"failed\", \"pending\") lists the capability rows. Another task's data: the read tool for it (server_mods, logs_read ...).",
        "server_status" => "Ask for fewer capability rows: \"capabilities\": \"not_ok\", \"missing\", \"failed\" or \"pending\" (leave it out for the counts only).",
        "logs_read" => "Read less: a smaller max_bytes, lines or contains, or page with offset.",
        "mods_list" => "Leave out full, or pass kind; profile_get or package_inspect for one mod.",
        "diagnose" => "Leave out full; logs_read reads one file of the report.",
        "saves_list" => "Leave out include_backups.",
        _ => "Ask for less: the tool's narrower arguments, or the tool that reads one item.",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn huge() -> Value {
        let caps: Vec<Value> = (0..900)
            .map(|i| json!({"name": format!("feature.number_{i}"), "state": if i % 7 == 0 { "unavailable" } else { "available" },
                            "reason": "symbol-missing", "reasonText": format!("the symbol of feature {i} is missing from this game build: {}", "x".repeat(120)),
                            "source": "kiln-core"}))
            .collect();
        let nested: Vec<Value> = (0..50).map(|i| json!([[i, "é".repeat(400)], {"deep": ["ü€😀".repeat(300)]}])).collect();
        json!({
            "id": "lab", "state": "running",
            "boot": {"kiln": "0.2.0-dev.32.35", "services": (0..300).map(|i| format!("kiln.service.{i}")).collect::<Vec<_>>()},
            "capabilities": {"format": 1, "capabilities": caps},
            "log": "line of a very long log\n".repeat(20_000),
            "nested": nested,
        })
    }

    #[test]
    fn a_small_answer_is_as_it_was() {
        let v = json!({"a": [1, 2, 3], "b": "x".repeat(1000)});
        assert_eq!(fit(v.clone(), MAX_BYTES, "h"), serde_json::to_string_pretty(&v).unwrap());
    }

    #[test]
    fn a_huge_answer_stays_valid_json_under_the_cap() {
        let v = huge();
        assert!(serde_json::to_string_pretty(&v).unwrap().len() > 3 * MAX_BYTES);
        for (max, pretty) in [(MAX_BYTES, true), (MAX_BYTES, false), (64 * 1024, true), (8 * 1024, true), (4 * 1024, false)] {
            let out = fit_with(v.clone(), max, hint("task_get"), pretty);
            assert!(out.len() <= max, "{max}: {}", out.len());
            let back: Value = serde_json::from_str(&out).unwrap_or_else(|e| panic!("{max}: {e}"));
            assert_eq!(back["truncated"], true, "{max}");
            assert_eq!(back["truncation"]["limitBytes"], max);
            assert!(back["truncation"]["hint"].as_str().unwrap().contains("server_status"), "{max}");
            // the small fields stay
            assert_eq!((back["id"].as_str(), back["state"].as_str()), (Some("lab"), Some("running")), "{max}");
        }
        let back: Value = serde_json::from_str(&fit(v, MAX_BYTES, "h")).unwrap();
        // the big arrays and strings are shortened, said where, and keep their first items
        let cut = back["truncation"]["cut"].as_array().unwrap();
        let at = |p: &str| cut.iter().find(|c| c["at"] == p).unwrap_or_else(|| panic!("{p}: {cut:?}"));
        assert_eq!(at("/capabilities/capabilities")["items"], 900);
        assert_eq!(at("/log")["bytes"], 24 * 20_000);
        let rows = back["capabilities"]["capabilities"].as_array().unwrap();
        assert!(!rows.is_empty() && rows.len() < 900);
        assert_eq!(rows[0]["name"], "feature.number_0");
        assert!(back["log"].as_str().unwrap().starts_with("line of a very long log\n"));
    }

    #[test]
    fn arrays_strings_and_scalars_at_the_top_are_wrapped() {
        let arr = Value::Array((0..100_000).map(|i| json!({"i": i})).collect());
        let back: Value = serde_json::from_str(&fit(arr, 4096, "h")).unwrap();
        assert_eq!(back["truncated"], true);
        assert!(back["value"].as_array().is_some_and(|a| !a.is_empty() && a[0]["i"] == 0));
        assert_eq!(back["truncation"]["cut"][0]["at"], "/");
        let s = Value::String("ä".repeat(100_000));
        let out = fit(s, 4096, "h");
        assert!(out.len() <= 4096);
        assert!(serde_json::from_str::<Value>(&out).unwrap()["value"].as_str().unwrap().starts_with("ää"));
        // an object of very many small keys keeps some of them
        let many: Map<String, Value> = (0..50_000).map(|i| (format!("k{i}"), Value::from(i))).collect();
        let out = fit(Value::Object(many), 4096, "h");
        assert!(out.len() <= 4096 && serde_json::from_str::<Value>(&out).unwrap()["truncation"]["cut"][0]["keys"] == 50_000, "{out}");
    }

    #[test]
    fn keys_with_slashes_are_escaped_in_pointers() {
        let v = json!({"a/b~c": "z".repeat(10_000)});
        let back: Value = serde_json::from_str(&fit(v, 2048, "h")).unwrap();
        assert_eq!(back["truncation"]["cut"][0]["at"], "/a~1b~0c");
    }
}
