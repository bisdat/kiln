//! `kiln-launcher --mcp`: the stdio MCP server an MCP client starts (Claude Desktop's config, `claude mcp add`). It is a
//! relay, not a second launcher: it opens no window, takes no data folder lock and writes nothing; each JSON-RPC line on
//! stdin goes to the running launcher's server (`POST /mcp` with the endpoint file's port and token, read again for every
//! message, so a Rotate or a launcher restart needs nothing from the client), and each message of the answer (a JSON body,
//! or an SSE stream's events) goes to stdout as one line. While the launcher is closed or the switch is off, every request
//! gets a JSON-RPC error that says so. stdout is the protocol's; anything else goes to stderr.
//!
//! The token is sent only to the port of a launcher that runs: the file names the process that wrote it, and a file
//! whose launcher has ended (it stays for the next start) is answered as "not running" without a connection; a file that
//! is not the user's alone is never read (mcp/endpoint.rs `read`).

use super::endpoint::{self, Endpoint};
use serde_json::{Value, json};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Duration;

/// The launcher's argument.
pub const ARG: &str = "--mcp";

/// How long one answer may take (a tool's 90 s, a confirm popup's 2 minutes, the transfer).
const READ_TIMEOUT: Duration = Duration::from_secs(300);

pub const NOT_RUNNING: &str = "The Kiln Launcher is not running, or \"Let AI assistants manage Kiln\" is off (Kiln Launcher > Settings > Advanced > AI assistants). Start the launcher and turn it on, then try again.";

/// The bridge of this process: the endpoint file of the data folder this launcher would use (found without opening it:
/// no lock, nothing created), stdin and stdout. The exit code.
pub fn main() -> i32 {
    let file = match kiln_manage::paths::DataEnv::from_process().locate_checked() {
        Ok(l) => endpoint::path(&l.dirs),
        Err(p) => {
            eprintln!("kiln-launcher --mcp: the Kiln data folder cannot be used: {}", p.reason);
            PathBuf::new()
        }
    };
    run(&file, std::io::stdin().lock(), std::io::stdout())
}

/// Relays `input`'s lines through the endpoint in `file` to `output` until `input` ends; then waits for the answers
/// still coming.
pub fn run(file: &Path, input: impl BufRead, output: impl Write + Send + 'static) -> i32 {
    let out: Arc<Mutex<Box<dyn Write + Send>>> = Arc::new(Mutex::new(Box::new(output)));
    let proto: Arc<Mutex<Option<String>>> = Arc::new(Mutex::new(None));
    let mut running: Vec<std::thread::JoinHandle<()>> = Vec::new();
    for line in input.lines() {
        let Ok(line) = line else { break };
        if line.trim().is_empty() {
            continue;
        }
        running.retain(|h| !h.is_finished());
        let (file, out, proto) = (file.to_path_buf(), out.clone(), proto.clone());
        running.push(std::thread::spawn(move || {
            for msg in relay(&file, &line, &proto) {
                let mut o = out.lock().unwrap_or_else(|e| e.into_inner());
                let _ = writeln!(o, "{msg}");
                let _ = o.flush();
            }
        }));
    }
    for h in running {
        let _ = h.join();
    }
    0
}

/// A JSON-RPC error for request `id`.
fn error(id: &Value, code: i64, message: &str) -> String {
    json!({"jsonrpc": "2.0", "id": id, "error": {"code": code, "message": message}}).to_string()
}

/// The lines to write for one message from the client.
pub fn relay(file: &Path, line: &str, proto: &Mutex<Option<String>>) -> Vec<String> {
    let msg: Value = match serde_json::from_str(line) {
        Ok(v) => v,
        Err(e) => return vec![error(&Value::Null, -32700, &format!("Parse error: {e}"))],
    };
    let id = msg.get("id").cloned().filter(|_| msg.get("method").is_some());
    let initialize = msg.get("method").and_then(Value::as_str) == Some("initialize");
    let fail = |text: &str| id.as_ref().map(|id| vec![error(id, -32000, text)]).unwrap_or_default();
    let mut retried = false;
    loop {
        let Some(ep) = endpoint::read(file) else { return fail(NOT_RUNNING) };
        // the token goes only to the launcher that wrote the file, while it runs: the file stays when the launcher quits
        // (the next start takes the same port and token), and whatever listens on that port meanwhile (another user's
        // program on a shared PC) must not get the token from an assistant that starts before the launcher
        if !kiln_manage::proc::alive(ep.pid) {
            return fail(NOT_RUNNING);
        }
        let version = proto.lock().unwrap_or_else(|e| e.into_inner()).clone();
        match post(&ep, line.as_bytes(), version.as_deref()) {
            Ok(Reply::Messages(msgs)) => {
                if initialize && let Some(v) = msgs.iter().find_map(|m| serde_json::from_str::<Value>(m).ok()?.pointer("/result/protocolVersion")?.as_str().map(str::to_string)) {
                    *proto.lock().unwrap_or_else(|e| e.into_inner()) = Some(v);
                }
                return msgs;
            }
            // a token rotated since the file was read: once more with the file as it is now
            Ok(Reply::Status(401, _)) if !retried => retried = true,
            Ok(Reply::Status(401, _)) => return fail("The Kiln Launcher refused the token in its endpoint file. Turn \"Let AI assistants manage Kiln\" off and on again in its Settings."),
            Ok(Reply::Status(status, body)) => return fail(&format!("The Kiln Launcher answered HTTP {status}: {}", body.chars().take(300).collect::<String>())),
            Err(e) if matches!(e.kind(), std::io::ErrorKind::ConnectionRefused | std::io::ErrorKind::ConnectionReset | std::io::ErrorKind::TimedOut) => return fail(NOT_RUNNING),
            Err(e) => return fail(&format!("The Kiln Launcher could not be reached: {e}")),
        }
    }
}

enum Reply {
    /// The messages of a 2xx answer (none for 202 Accepted).
    Messages(Vec<String>),
    /// Any other status, with its body.
    Status(u16, String),
}

/// One POST to the launcher, over a plain HTTP/1.1 connection to 127.0.0.1 (no proxy, nothing else on the way).
fn post(ep: &Endpoint, body: &[u8], proto: Option<&str>) -> std::io::Result<Reply> {
    let addr = SocketAddr::from(([127, 0, 0, 1], ep.port));
    let mut s = TcpStream::connect_timeout(&addr, Duration::from_secs(3))?;
    s.set_read_timeout(Some(READ_TIMEOUT))?;
    s.set_write_timeout(Some(Duration::from_secs(30)))?;
    let mut head = format!(
        "POST {} HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nAuthorization: Bearer {}\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\nContent-Length: {}\r\nConnection: close\r\n",
        endpoint::PATH, ep.port, ep.token, body.len()
    );
    if let Some(v) = proto {
        head.push_str(&format!("MCP-Protocol-Version: {v}\r\n"));
    }
    head.push_str("\r\n");
    s.write_all(head.as_bytes())?;
    s.write_all(body)?;
    let mut r = BufReader::new(s);
    let mut status_line = String::new();
    r.read_line(&mut status_line)?;
    let status: u16 = status_line.split_whitespace().nth(1).and_then(|c| c.parse().ok())
        .ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidData, "not an HTTP answer"))?;
    let (mut ctype, mut chunked, mut length) = (String::new(), false, None::<u64>);
    loop {
        let mut l = String::new();
        if r.read_line(&mut l)? == 0 {
            break;
        }
        let l = l.trim_end();
        if l.is_empty() {
            break;
        }
        if let Some((k, v)) = l.split_once(':') {
            let v = v.trim();
            match k.trim().to_ascii_lowercase().as_str() {
                "content-type" => ctype = v.to_ascii_lowercase(),
                "transfer-encoding" => chunked = v.to_ascii_lowercase().contains("chunked"),
                "content-length" => length = v.parse().ok(),
                _ => {}
            }
        }
    }
    let body: Box<dyn Read> = if chunked {
        Box::new(Chunked { r, left: 0, done: false })
    } else if let Some(n) = length {
        Box::new(r.take(n))
    } else {
        Box::new(r)
    };
    let mut body = BufReader::new(body);
    if !(200..300).contains(&status) {
        let mut text = String::new();
        let _ = body.take(4096).read_to_string(&mut text);
        return Ok(Reply::Status(status, text));
    }
    if ctype.starts_with("text/event-stream") {
        return Ok(Reply::Messages(sse_messages(&mut body)?));
    }
    let mut text = String::new();
    body.read_to_string(&mut text)?;
    if text.trim().is_empty() {
        return Ok(Reply::Messages(vec![]));
    }
    // one line on stdout whatever the body's formatting
    Ok(Reply::Messages(vec![serde_json::from_str::<Value>(&text).map(|v| v.to_string()).unwrap_or_else(|_| text.replace(['\r', '\n'], " "))]))
}

/// The JSON-RPC messages of an SSE stream: each event's `data:` lines (an event without data, a priming event, has none).
fn sse_messages(r: &mut impl BufRead) -> std::io::Result<Vec<String>> {
    let mut out = Vec::new();
    let mut data = String::new();
    let flush = |data: &mut String, out: &mut Vec<String>| {
        if let Ok(v) = serde_json::from_str::<Value>(data.trim()) {
            out.push(v.to_string());
        }
        data.clear();
    };
    loop {
        let mut l = String::new();
        if r.read_line(&mut l)? == 0 {
            flush(&mut data, &mut out);
            return Ok(out);
        }
        let l = l.trim_end_matches(['\r', '\n']);
        if l.is_empty() {
            flush(&mut data, &mut out);
        } else if let Some(d) = l.strip_prefix("data:") {
            if !data.is_empty() {
                data.push('\n');
            }
            data.push_str(d.strip_prefix(' ').unwrap_or(d));
        }
    }
}

/// A chunked body (`Transfer-Encoding: chunked`) as plain bytes.
struct Chunked<R: BufRead> {
    r: R,
    left: u64,
    done: bool,
}

impl<R: BufRead> Read for Chunked<R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if self.done || buf.is_empty() {
            return Ok(0);
        }
        if self.left == 0 {
            let mut size = String::new();
            if self.r.read_line(&mut size)? == 0 {
                self.done = true;
                return Ok(0);
            }
            let hex = size.trim().split(';').next().unwrap_or("").trim();
            let n = u64::from_str_radix(hex, 16).map_err(|_| std::io::Error::new(std::io::ErrorKind::InvalidData, "bad chunk size"))?;
            if n == 0 {
                self.done = true;
                return Ok(0);
            }
            self.left = n;
        }
        let want = buf.len().min(self.left as usize);
        let got = self.r.read(&mut buf[..want])?;
        if got == 0 {
            self.done = true;
            return Ok(0);
        }
        self.left -= got as u64;
        if self.left == 0 {
            let mut crlf = String::new();
            self.r.read_line(&mut crlf)?;
        }
        Ok(got)
    }
}
