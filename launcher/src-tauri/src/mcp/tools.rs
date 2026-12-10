//! The tool registry and the one way a tool runs ([`call`]): the data folder's gate (as for the Tauri command the tool
//! wraps), the confirm rules for destructive tools (`confirm: true` from the agent AND the player's Yes in the launcher),
//! a time limit, the redaction of every answer, a size cap, and launcher.log for every state-changing call. Each tool
//! calls the same function its Tauri command calls (mcp/read.rs; the change tools come with M2).

use super::host::Host;
use kiln_manage::{Error, ErrorCode};
use serde_json::{Value, json};
use std::future::Future;
use std::pin::Pin;
use std::sync::Arc;
use std::time::Duration;

/// What a tool does to the player's things.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    /// Reads only (MCP annotations: readOnlyHint).
    Read,
    /// Changes something the player can undo or redo (logged).
    Change,
    /// Removes or overwrites (destructiveHint): needs `confirm: true` and the player's Yes in the launcher (logged).
    Destructive,
}

/// What every tool gets.
pub struct Ctx {
    pub host: Arc<dyn Host>,
}

pub type Answer = Pin<Box<dyn Future<Output = Result<Value, Error>> + Send>>;
pub type Run = fn(Arc<Ctx>, Value) -> Answer;
/// A destructive tool's question for the player, from its arguments: (title, details). Err: the arguments name nothing
/// it could act on (the tool's own error).
pub type Question = fn(&Value) -> Result<(String, Vec<String>), Error>;

pub struct ToolDef {
    pub name: &'static str,
    pub title: &'static str,
    pub description: &'static str,
    /// The arguments' JSON schema (an object).
    pub schema: Value,
    pub kind: Kind,
    /// It talks to the internet (updates_check).
    pub open_world: bool,
    /// The Tauri command whose gate it passes (crate::folder::Folder::command_refusal).
    pub gate: &'static str,
    pub run: Run,
    /// Destructive tools: what the confirm popup says.
    pub question: Option<Question>,
}

/// Every tool the server lists.
pub fn all() -> Vec<ToolDef> {
    super::read::tools()
}

/// How long a tool may take (a long job returns a task id at once: `task_get`).
pub const TIME_LIMIT: Duration = Duration::from_secs(90);
/// The most text one answer carries.
pub const MAX_TEXT: usize = 200 * 1024;

/// The schema helpers the tool lists use.
pub fn obj(props: Value, required: &[&str]) -> Value {
    json!({"type": "object", "properties": props, "required": required, "additionalProperties": false})
}
pub fn st(desc: &str) -> Value {
    json!({"type": "string", "description": desc, "maxLength": 512})
}
pub fn int(desc: &str, min: u64, max: u64) -> Value {
    json!({"type": "integer", "description": desc, "minimum": min, "maximum": max})
}
pub fn boolean(desc: &str) -> Value {
    json!({"type": "boolean", "description": desc})
}
pub fn en(desc: &str, values: &[&str]) -> Value {
    json!({"type": "string", "description": desc, "enum": values})
}
/// `confirm`, which every destructive tool takes.
pub fn confirm_prop() -> Value {
    boolean("Must be true: you confirm the player asked for this. The launcher then asks the player too.")
}

/// Runs tool `name`: (text, is_error). None: there is no such tool.
pub async fn call(ctx: Arc<Ctx>, defs: &[ToolDef], name: &str, args: Value) -> Option<(String, bool)> {
    let def = defs.iter().find(|t| t.name == name)?;
    let args = if args.is_null() { json!({}) } else { args };
    let out = run_checked(ctx, def, args.clone()).await;
    if def.kind != Kind::Read {
        let outcome = match &out {
            Ok(_) => "done".to_string(),
            Err(e) => format!("refused or failed: [{}] {}", e.code.as_str(), e.message),
        };
        super::audit::change(def.name, &args, &outcome);
    }
    let r = super::redact::redactor();
    Some(match out {
        Ok(v) => (cap(serde_json::to_string_pretty(&super::redact::value(v, &r)).unwrap_or_default()), false),
        Err(e) => {
            let mut t = format!("[{}] {}", e.code.as_str(), super::redact::text(&e.message, &r));
            if let Some(d) = e.detail {
                t.push('\n');
                t.push_str(&super::redact::value(d, &r).to_string());
            }
            (cap(t), true)
        }
    })
}

async fn run_checked(ctx: Arc<Ctx>, def: &ToolDef, args: Value) -> Result<Value, Error> {
    if !args.is_object() {
        return Err(Error::invalid("The arguments must be an object."));
    }
    if let Some(e) = crate::folder::current().command_refusal(def.gate) {
        return Err(e);
    }
    if def.kind == Kind::Destructive {
        if args.get("confirm").and_then(Value::as_bool) != Some(true) {
            return Err(Error::new(ErrorCode::ConsentRequired,
                format!("{} removes or overwrites something: call it again with \"confirm\": true once the player asked for it; the launcher then asks the player too.", def.name)));
        }
        let (title, details) = match def.question {
            Some(q) => q(&args)?,
            None => (format!("Let the AI assistant run {}", def.name), vec![]),
        };
        match super::confirm::ask(ctx.host.as_ref(), def.name, &title, details, super::confirm::TIMEOUT).await {
            super::confirm::Answer::Yes => {}
            super::confirm::Answer::No => return Err(Error::new(ErrorCode::Refused, "The player said no in the launcher.")),
            super::confirm::Answer::TimedOut => {
                return Err(Error::new(ErrorCode::Refused, "The player did not answer the launcher's question in time: nothing was done."));
            }
        }
    }
    match tokio::time::timeout(TIME_LIMIT, (def.run)(ctx, args)).await {
        Ok(r) => r,
        Err(_) => Err(Error::new(ErrorCode::Timeout, format!("{} took longer than {} s.", def.name, TIME_LIMIT.as_secs()))),
    }
}

fn cap(mut s: String) -> String {
    if s.len() > MAX_TEXT {
        let mut at = MAX_TEXT;
        while !s.is_char_boundary(at) {
            at -= 1;
        }
        s.truncate(at);
        s.push_str("\n... (cut at 200 KiB: ask for less, e.g. fewer log bytes)");
    }
    s
}

// ---------------------------------------------------------------- argument helpers

pub fn str_arg(args: &Value, name: &str) -> Result<String, Error> {
    opt_str(args, name)?.ok_or_else(|| Error::invalid(format!("\"{name}\" is needed.")))
}

pub fn opt_str(args: &Value, name: &str) -> Result<Option<String>, Error> {
    match args.get(name) {
        None | Some(Value::Null) => Ok(None),
        Some(Value::String(s)) if !s.trim().is_empty() => Ok(Some(s.trim().to_string())),
        Some(_) => Err(Error::invalid(format!("\"{name}\" must be a non-empty string."))),
    }
}

pub fn opt_u64(args: &Value, name: &str, max: u64) -> Result<Option<u64>, Error> {
    match args.get(name) {
        None | Some(Value::Null) => Ok(None),
        Some(v) => v.as_u64().filter(|n| *n <= max).map(Some).ok_or_else(|| Error::invalid(format!("\"{name}\" must be a whole number from 0 to {max}."))),
    }
}

pub fn opt_bool(args: &Value, name: &str) -> Result<Option<bool>, Error> {
    match args.get(name) {
        None | Some(Value::Null) => Ok(None),
        Some(Value::Bool(b)) => Ok(Some(*b)),
        Some(_) => Err(Error::invalid(format!("\"{name}\" must be true or false."))),
    }
}

/// A serializable answer as a value.
pub fn to_value<T: serde::Serialize>(v: T) -> Result<Value, Error> {
    serde_json::to_value(v).map_err(|e| Error::new(ErrorCode::Internal, e.to_string()))
}
