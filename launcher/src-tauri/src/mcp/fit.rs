//! (0.2.0-dev.32.36) The size cap on every tool's answer ([`super::tools::call`]): an answer longer than the cap is
//! shortened as JSON, never cut as text, so it always parses. The biggest arrays lose their last items and the biggest
//! strings their end (as little as the cap needs, at most half of each per pass), an object's keys only when nothing
//! inside it can be shortened; the answer then says `"truncated": true` and, in `truncation`, what was shortened (JSON
//! pointers), the cap and the tool or argument that gives the whole data.
//! The cap is measured as the answer goes out: its text is a JSON string inside the MCP message (the JSON-RPC response),
//! where every quote, backslash and line break of the text is escaped once more ([`wire_len`]), so the whole message
//! stays within [`MAX_BYTES`] (32.35 cut the text itself at 200 KiB, 870 capability rows of a server's task result: the
//! agent got JSON that did not parse).

use serde_json::{Map, Value, json};
use std::collections::BTreeMap;

/// The most bytes one tool call's MCP message carries: the JSON-RPC response with the answer's text in it.
pub const MAX_BYTES: usize = 200 * 1024;
/// Room kept for the message around the text (`{"jsonrpc":"2.0","id":..,"result":{"content":[{"type":"text","text":..}],
/// "isError":false}}`, an SSE `data:` line).
pub const ENVELOPE: usize = 1024;
/// The most bytes an answer's text takes inside the MCP message ([`wire_len`]).
pub const TEXT_MAX: usize = MAX_BYTES - ENVELOPE;

/// A string this short is never shortened (an id, a name, a state, a sha256).
const MIN_STRING: usize = 64;
/// The most shortened places an answer names (the count of the rest follows).
const MAX_NOTES: usize = 20;
/// The longest JSON pointer a note shows whole.
const MAX_POINTER: usize = 200;
/// What a pass takes away beyond the excess: room for the note's own growth.
const SLACK: usize = 2048;
/// A bound on the passes. Each pass shortens something (so they end anyway) and takes at least the excess when it can,
/// else up to half of every array and string: a few passes, even for answers of many megabytes.
const MAX_PASSES: usize = 100;

/// The bytes text `s` takes as a JSON string's content (serde_json's escapes: `\"`, `\\`, `\n` ..., `\u00XX`): an
/// answer's text inside the MCP message.
pub fn wire_len(s: &str) -> usize {
    s.bytes().map(escaped).sum()
}

fn escaped(b: u8) -> usize {
    match b {
        b'"' | b'\\' | b'\n' | b'\r' | b'\t' | 0x08 | 0x0c => 2,
        0..=0x1f => 6,
        _ => 1,
    }
}

/// The bytes a string value `s` of an answer takes in the MCP message: escaped in the answer's JSON, and that escaped
/// once more (a quote becomes `\\\"`).
pub fn nested_wire_len(s: &str) -> usize {
    s.bytes().map(nested).sum()
}

fn nested(b: u8) -> usize {
    match b {
        b'"' | b'\\' => 4,
        b'\n' | b'\r' | b'\t' | 0x08 | 0x0c => 3,
        0..=0x1f => 7,
        _ => 1,
    }
}

/// The end of the longest start of text `s` that takes at most `budget` bytes in the MCP message ([`wire_len`]), at a
/// character.
pub fn prefix_within(s: &str, budget: usize) -> usize {
    let (mut cost, mut at) = (0, 0);
    for b in s.bytes() {
        if cost + escaped(b) > budget {
            break;
        }
        cost += escaped(b);
        at += 1;
    }
    while !s.is_char_boundary(at) {
        at -= 1;
    }
    at
}

/// The part of a string value `text` (a log) that takes at most `budget` bytes in the MCP message
/// ([`nested_wire_len`]): its last whole lines (`tail`) or its first; one line longer than that is cut at a character.
pub fn lines_within(text: &str, budget: usize, tail: bool) -> std::ops::Range<usize> {
    let b = text.as_bytes();
    if nested_wire_len(text) <= budget {
        return 0..b.len();
    }
    let mut cost = 0;
    if tail {
        let mut at = b.len();
        while at > 0 && cost + nested(b[at - 1]) <= budget {
            at -= 1;
            cost += nested(b[at]);
        }
        // the first line that starts at or after `at` (b[at - 1] exists: the whole text did not fit)
        let mut from = match b[at - 1..].iter().position(|&c| c == b'\n') {
            Some(q) if at + q < b.len() => at + q,
            _ => at,
        };
        while !text.is_char_boundary(from) {
            from += 1;
        }
        from..b.len()
    } else {
        let mut at = 0;
        while at < b.len() && cost + nested(b[at]) <= budget {
            cost += nested(b[at]);
            at += 1;
        }
        let mut to = match b[..at].iter().rposition(|&c| c == b'\n') {
            Some(q) if q > 0 => q + 1,
            _ => at,
        };
        while !text.is_char_boundary(to) {
            to -= 1;
        }
        0..to
    }
}

/// What was shortened at one place.
struct Cut {
    what: &'static str,
    was: usize,
    kept: usize,
}

/// `v` as pretty JSON of at most `max` bytes in the MCP message ([`fit_with`] pretty).
pub fn fit(v: Value, max: usize, hint: &str) -> String {
    fit_with(v, max, hint, true)
}

/// `v` as JSON (pretty or compact) of at most `max` bytes in the MCP message ([`wire_len`]): as it is when it fits;
/// else shortened (arrays, strings, and when nothing else is left an object's keys) with `"truncated": true` and a
/// `truncation` note naming `hint` (an object gets both keys; any other value comes back as
/// `{"truncated", "truncation", "value"}`). Valid JSON whatever `v` is.
pub fn fit_with(v: Value, max: usize, hint: &str, pretty: bool) -> String {
    let text = |v: &Value| (if pretty { serde_json::to_string_pretty(v) } else { serde_json::to_string(v) }).unwrap_or_default();
    let whole = text(&v);
    let mut len = wire_len(&whole);
    if len <= max {
        return whole;
    }
    let wrapped = !v.is_object();
    let mut v = v;
    let mut cuts = BTreeMap::new();
    for _ in 0..MAX_PASSES {
        // what goes out is measured with its note (whose size depends on the cuts): a pass takes the excess and some room
        if shrink(&mut v, &mut String::new(), &mut cuts, len.saturating_sub(max) + SLACK) == 0 {
            break;
        }
        let out = text(&wrap(v.clone(), note(&v, &cuts, wrapped, max, hint)));
        len = wire_len(&out);
        if len <= max {
            return out;
        }
    }
    // nothing left to shorten (a huge key or number?): the note alone
    let out = text(&json!({"truncated": true, "truncation": {"limitBytes": max, "note": "The answer was too large to shorten: none of it is shown.", "hint": hint}}));
    if wire_len(&out) <= max { out } else { r#"{"truncated":true}"#.into() }
}

/// The compact JSON size of `v` in the MCP message (its bytes escaped once more).
fn size(v: &Value) -> usize {
    struct Count(usize);
    impl std::io::Write for Count {
        fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
            self.0 += b.iter().map(|&c| escaped(c)).sum::<usize>();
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

/// Shortens what is biggest in `v` by about `need` bytes, at most half of each array, string or object's keys (an
/// object's keys only when nothing inside it shortens). The bytes taken away (about); 0: nothing in `v` shortens.
fn shrink(v: &mut Value, path: &mut String, cuts: &mut BTreeMap<String, Cut>, need: usize) -> usize {
    match v {
        Value::String(s) => {
            if s.len() <= MIN_STRING {
                return 0;
            }
            let was = cuts.get(path.as_str()).map_or(s.len(), |c| c.was);
            let mut at = (s.len() / 2).max(s.len().saturating_sub(need));
            while !s.is_char_boundary(at) {
                at -= 1;
            }
            let removed = nested_wire_len(&s[at..]);
            s.truncate(at);
            record(cuts, path, "bytes", was, at);
            removed
        }
        Value::Array(a) => {
            if a.is_empty() {
                return 0;
            }
            let sizes: Vec<usize> = a.iter().map(size).collect();
            let total: usize = sizes.iter().sum();
            let (big_at, big) = sizes.iter().copied().enumerate().max_by_key(|&(_, n)| n).unwrap_or((0, 0));
            // one item is most of the array: shorten inside it before dropping items
            if a.len() == 1 || big * 2 > total {
                let len = path.len();
                pointer_push(path, &big_at.to_string());
                let removed = shrink(&mut a[big_at], path, cuts, need);
                path.truncate(len);
                if removed > 0 {
                    return removed;
                }
            }
            let was = cuts.get(path.as_str()).map_or(a.len(), |c| c.was);
            let floor = a.len() / 2;
            let mut removed = 0;
            while a.len() > floor && removed < need {
                removed += sizes[a.len() - 1] + 1;
                a.pop();
            }
            record(cuts, path, "items", was, a.len());
            removed
        }
        Value::Object(m) => {
            let mut by_size: Vec<(usize, String)> = m.iter().map(|(k, x)| (size(x), k.clone())).collect();
            by_size.sort_by(|a, b| b.0.cmp(&a.0));
            let mut removed = 0;
            for (_, k) in &by_size {
                if removed >= need {
                    break;
                }
                let len = path.len();
                pointer_push(path, k);
                if let Some(x) = m.get_mut(k) {
                    removed += shrink(x, path, cuts, need - removed);
                }
                path.truncate(len);
            }
            if removed > 0 || m.len() < 2 {
                return removed;
            }
            // only small values left, but very many of them: the object keeps its first keys (at least half)
            let was = cuts.get(path.as_str()).map_or(m.len(), |c| c.was);
            let floor = m.len() / 2;
            let keys: Vec<String> = m.keys().cloned().collect();
            for k in keys.iter().rev() {
                if m.len() <= floor || removed >= need {
                    break;
                }
                // the last key: no other key moves (serde_json's preserve_order removes by swapping)
                if let Some(x) = m.remove(k) {
                    removed += size(&x) + nested_wire_len(k) + 8;
                }
            }
            record(cuts, path, "keys", was, m.len());
            removed
        }
        _ => 0,
    }
}

/// The truncation note: the cap, what was shortened (places still in the answer: one inside items or keys dropped
/// later is gone), where the whole data is.
fn note(v: &Value, cuts: &BTreeMap<String, Cut>, wrapped: bool, max: usize, hint: &str) -> Value {
    let live: Vec<(&String, &Cut)> = cuts.iter().filter(|(at, _)| v.pointer(at).is_some()).collect();
    let places: Vec<Value> = live
        .iter()
        .take(MAX_NOTES)
        .map(|(at, c)| {
            let mut at = if wrapped { format!("/value{at}") } else if at.is_empty() { "/".to_string() } else { (*at).clone() };
            if at.len() > MAX_POINTER {
                let mut i = MAX_POINTER;
                while !at.is_char_boundary(i) {
                    i -= 1;
                }
                at.truncate(i);
                at.push_str("...");
            }
            json!({"at": at, c.what: c.was, "kept": c.kept})
        })
        .collect();
    let mut note = json!({
        "limitBytes": max,
        "note": "Longer than the cap: each place in cut (a JSON pointer into this answer; \"/\" is the answer itself) keeps only its first items, keys or bytes.",
        "cut": places,
        "hint": hint,
    });
    if live.len() > MAX_NOTES {
        note["moreCuts"] = (live.len() - MAX_NOTES).into();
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
    use std::time::{Duration, Instant};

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

    /// `out` is JSON within `max` bytes in the MCP message, and the message itself (the text as a JSON string) is too.
    fn valid(out: &str, max: usize, what: &str) -> Value {
        assert!(wire_len(out) <= max, "{what}: {} > {max}", wire_len(out));
        assert_eq!(serde_json::to_string(out).unwrap().len(), wire_len(out) + 2, "{what}: wire_len is serde_json's escaping");
        serde_json::from_str(out).unwrap_or_else(|e| panic!("{what}: {e}: {}", &out[..out.len().min(400)]))
    }

    /// Fits within `max` in a few seconds at most (a debug build), valid JSON.
    fn fits(v: Value, max: usize, pretty: bool, what: &str) -> Value {
        let t = Instant::now();
        let out = fit_with(v, max, "h", pretty);
        assert!(t.elapsed() < Duration::from_secs(30), "{what}: {:?}", t.elapsed());
        valid(&out, max, what)
    }

    #[test]
    fn a_small_answer_is_as_it_was() {
        let v = json!({"a": [1, 2, 3], "b": "x".repeat(1000)});
        assert_eq!(fit(v.clone(), TEXT_MAX, "h"), serde_json::to_string_pretty(&v).unwrap());
    }

    #[test]
    fn a_huge_answer_stays_valid_json_under_the_cap() {
        let v = huge();
        assert!(serde_json::to_string_pretty(&v).unwrap().len() > 3 * MAX_BYTES);
        for (max, pretty) in [(TEXT_MAX, true), (TEXT_MAX, false), (64 * 1024, true), (8 * 1024, true), (4 * 1024, false)] {
            let out = fit_with(v.clone(), max, hint("task_get"), pretty);
            let back = valid(&out, max, &max.to_string());
            assert_eq!(back["truncated"], true, "{max}");
            assert_eq!(back["truncation"]["limitBytes"], max);
            assert!(back["truncation"]["hint"].as_str().unwrap().contains("server_status"), "{max}");
            // the small fields stay
            assert_eq!((back["id"].as_str(), back["state"].as_str()), (Some("lab"), Some("running")), "{max}");
        }
        let back: Value = serde_json::from_str(&fit(v, TEXT_MAX, "h")).unwrap();
        // the big arrays and strings are shortened, said where, and keep their first items
        let cut = back["truncation"]["cut"].as_array().unwrap();
        let at = |p: &str| cut.iter().find(|c| c["at"] == p).unwrap_or_else(|| panic!("{p}: {cut:?}"));
        assert_eq!(at("/capabilities/capabilities")["items"], 900);
        assert_eq!(at("/log")["bytes"], 24 * 20_000);
        let rows = back["capabilities"]["capabilities"].as_array().unwrap();
        assert!(!rows.is_empty() && rows.len() < 900);
        assert_eq!(rows[0]["name"], "feature.number_0");
        assert!(back["log"].as_str().unwrap().starts_with("line of a very long log\n"));
        // only as much is cut as the cap needs: the answer is most of the cap
        assert!(wire_len(&fit(huge(), TEXT_MAX, "h")) > TEXT_MAX / 2);
        // every place named is still in the answer
        for c in cut {
            assert!(back.pointer(c["at"].as_str().unwrap()).is_some(), "{c}");
        }
    }

    #[test]
    fn arrays_strings_and_scalars_at_the_top_are_wrapped() {
        let arr = Value::Array((0..100_000).map(|i| json!({"i": i})).collect());
        let back = valid(&fit(arr, 4096, "h"), 4096, "array");
        assert_eq!(back["truncated"], true);
        assert!(back["value"].as_array().is_some_and(|a| !a.is_empty() && a[0]["i"] == 0));
        assert_eq!(back["truncation"]["cut"][0]["at"], "/value");
        let s = Value::String("ä".repeat(100_000));
        let back = valid(&fit(s, 4096, "h"), 4096, "string");
        assert!(back["value"].as_str().unwrap().starts_with("ää"));
        // an object of very many small keys keeps some of them
        let many: Map<String, Value> = (0..50_000).map(|i| (format!("k{i}"), Value::from(i))).collect();
        let back = valid(&fit(Value::Object(many), 4096, "h"), 4096, "keys");
        assert_eq!(back["truncation"]["cut"][0]["keys"], 50_000, "{back}");
        assert_eq!(back["truncation"]["cut"][0]["at"], "/", "{back}");
    }

    #[test]
    fn keys_with_slashes_are_escaped_in_pointers() {
        let v = json!({"a/b~c": "z".repeat(10_000)});
        let back = valid(&fit(v, 2048, "h"), 2048, "pointer");
        assert_eq!(back["truncation"]["cut"][0]["at"], "/a~1b~0c");
        assert!(back.pointer("/a~1b~0c").is_some());
    }

    #[test]
    fn pathological_answers_fit_quickly_as_valid_json() {
        // deep nesting with one giant string at the bottom
        let mut deep = json!("d".repeat(1_000_000));
        for i in 0..100 {
            deep = if i % 2 == 0 { json!([deep]) } else { json!({"in": deep}) };
        }
        let back = fits(deep, TEXT_MAX, true, "deep");
        assert!(back["truncation"]["cut"][0]["at"].as_str().unwrap().starts_with("/in/0/in/0/in"), "{}", back["truncation"]);
        // one giant string full of escapes (larger escaped than raw: \" \\ \n \u0001), and multi-byte characters
        let nasty = "\"\\\n\u{1}é😀".repeat(200_000);
        for pretty in [true, false] {
            let back = fits(json!({"s": nasty.clone()}), TEXT_MAX, pretty, "escapes");
            assert!(back["s"].as_str().unwrap().starts_with("\"\\\n\u{1}é😀"));
            fits(Value::String(nasty.clone()), TEXT_MAX, pretty, "escapes at the top");
        }
        // a giant object of many keys with medium strings (each shortened once, then keys dropped), and of small arrays
        let wide: Map<String, Value> = (0..60_000).map(|i| (format!("key-{i}"), Value::String(format!("{i}:{}", "v".repeat(100))))).collect();
        let back = fits(Value::Object(wide), TEXT_MAX, true, "wide strings");
        assert!(back["key-0"].is_string());
        let arrays: Map<String, Value> = (0..60_000).map(|i| (format!("a{i}"), json!([i, i + 1, i + 2, [i], {"x": i}]))).collect();
        fits(Value::Object(arrays), TEXT_MAX, true, "wide arrays");
        // many small arrays in an array, and numbers
        let many: Vec<Value> = (0..200_000).map(|i| json!([i, -i, 0.5])).collect();
        fits(Value::Array(many), TEXT_MAX, true, "many arrays");
        let numbers: Vec<Value> = (0..300_000).map(|i| json!(i as f64 * 1.000_000_1e300)).collect();
        fits(json!({"n": numbers}), TEXT_MAX, false, "numbers");
        // nothing that shortens: one huge key (its pointer too long to name whole), a huge object key at the top
        let back = fits(json!({"k".repeat(300_000): 1}), TEXT_MAX, true, "huge key");
        assert_eq!(back["truncated"], true);
        let back = fits(json!({"k".repeat(300_000): "v".repeat(300_000), "small": 1}), TEXT_MAX, true, "huge key and value");
        assert_eq!(back["truncated"], true);
        // a cap smaller than any note
        let out = fit_with(huge(), 40, "h", false);
        assert!(wire_len(&out) <= 40 && serde_json::from_str::<Value>(&out).is_ok(), "{out}");
    }

    #[test]
    fn the_note_never_pushes_the_answer_over_the_cap() {
        // every cap from just under the whole answer down: the note grows as the cuts do, the answer stays within
        let v = json!({"rows": (0..300).map(|i| json!({"n": i, "t": format!("{i} \"{}\"", "w\\".repeat(30))})).collect::<Vec<_>>(),
                       "text": "line\n".repeat(2000), "k": {"a/b": "q".repeat(5000)}});
        let whole = wire_len(&serde_json::to_string_pretty(&v).unwrap());
        let mut max = whole - 1;
        while max > 300 {
            for pretty in [true, false] {
                let back = valid(&fit_with(v.clone(), max, "h", pretty), max, &format!("{max} {pretty}"));
                let text = if pretty { serde_json::to_string_pretty(&v) } else { serde_json::to_string(&v) }.unwrap();
                assert_eq!(back["truncated"] == true, wire_len(&text) > max, "{max} {pretty}");
            }
            max = max * 9 / 10;
        }
    }

    #[test]
    fn text_budgets() {
        assert_eq!(wire_len("a\"b\\c\nd\u{1}é"), 1 + 2 + 1 + 2 + 1 + 2 + 1 + 6 + 2);
        let s = serde_json::to_string(&json!({"t": "a\"\\\n\u{1}é"})).unwrap();
        assert_eq!(nested_wire_len("a\"\\\n\u{1}é") + wire_len("{\"t\":\"\"}"), wire_len(&s));
        // a start of a text within a budget, at a character
        let t = "éééé\"\"";
        assert_eq!(prefix_within(t, 5), 4);
        assert_eq!(prefix_within(t, 100), t.len());
        // a log's last or first whole lines within a budget
        let log = "one\ntwo \"x\"\nthree\n";
        assert_eq!(lines_within(log, 1000, true), 0..log.len());
        // in the message: a line break 3 bytes, a quote 4
        assert_eq!(&log[lines_within(log, 8, true)], "three\n");
        assert_eq!(&log[lines_within(log, 6, true)], "ree\n", "no whole line fits: cut at a character");
        assert_eq!(&log[lines_within(log, 23, true)], "three\n");
        assert_eq!(&log[lines_within(log, 24, true)], "two \"x\"\nthree\n");
        assert_eq!(&log[lines_within(log, 6, false)], "one\n");
        // one line longer than the budget: cut at a character
        let long = "ééééé";
        assert_eq!(&long[lines_within(long, 5, true)], "éé");
        assert_eq!(&long[lines_within(long, 5, false)], "éé");
        assert_eq!(lines_within(long, 0, true), long.len()..long.len());
    }
}
