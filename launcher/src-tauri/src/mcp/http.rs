//! The HTTP side: rmcp's Streamable HTTP service (stateless, JSON answers, an SSE stream only when a tool sends
//! notifications) behind a small front, on 127.0.0.1 only. Before anything reaches MCP, in this order:
//! - the peer must be loopback (the socket is bound to 127.0.0.1 anyway);
//! - `Host` must be `127.0.0.1:<port>` or `localhost:<port>` (a web page that rebinds its name to 127.0.0.1 is refused:
//!   DNS rebinding), else 403;
//! - any `Origin` header is refused (a browser page; MCP clients send none), and so is a CORS preflight: no CORS header
//!   is ever sent, else 403;
//! - `Authorization: Bearer <token>` must carry the endpoint file's token (compared in constant time), else 401;
//! - only `/mcp`, else 404; at most 16 requests at once, else 503; bodies up to 1 MiB (rmcp), else 413.
//!
//! As `kiln mcp --http` (crates/kiln-cli/src/mcp/http.rs), whose Host check rmcp also does, without its CORS: that server
//! is public and read-only, this one is the player's own launcher.

use super::server::LauncherMcp;
use bytes::Bytes;
use http_body_util::{BodyExt, Full, combinators::BoxBody};
use hyper::body::{Body, Frame, Incoming, SizeHint};
use hyper::{Method, Request, Response, StatusCode, header};
use hyper_util::rt::{TokioIo, TokioTimer};
use rmcp::transport::streamable_http_server::{StreamableHttpServerConfig, StreamableHttpService, session::local::LocalSessionManager};
use std::convert::Infallible;
use std::net::SocketAddr;
use std::pin::Pin;
use std::sync::{Arc, RwLock};
use std::task::{Context as TaskContext, Poll};
use std::time::Duration;
use tokio::sync::{OwnedSemaphorePermit, Semaphore};
use tokio_util::sync::CancellationToken;

pub type RespBody = BoxBody<Bytes, Infallible>;

/// Requests at once.
pub const CONCURRENT: usize = 16;
/// The largest request body.
pub const MAX_BODY: usize = 1024 * 1024;

/// The token every request must carry; Rotate replaces it while the server runs.
pub type Token = Arc<RwLock<String>>;

pub struct Front {
    pub port: u16,
    pub token: Token,
    busy: Arc<Semaphore>,
    mcp: StreamableHttpService<LauncherMcp, LocalSessionManager>,
}

/// A response body that holds a concurrency permit until it is done.
struct Guarded {
    inner: RespBody,
    _permit: OwnedSemaphorePermit,
}

impl Body for Guarded {
    type Data = Bytes;
    type Error = Infallible;
    fn poll_frame(mut self: Pin<&mut Self>, cx: &mut TaskContext<'_>) -> Poll<Option<Result<Frame<Bytes>, Infallible>>> {
        Pin::new(&mut self.inner).poll_frame(cx)
    }
    fn is_end_stream(&self) -> bool {
        self.inner.is_end_stream()
    }
    fn size_hint(&self) -> SizeHint {
        self.inner.size_hint()
    }
}

fn plain(status: StatusCode, body: &'static str) -> Response<RespBody> {
    Response::builder().status(status).header(header::CONTENT_TYPE, "text/plain; charset=utf-8").body(Full::new(Bytes::from_static(body.as_bytes())).boxed()).expect("response")
}

/// The Host values this server answers to.
pub fn allowed_hosts(port: u16) -> Vec<String> {
    vec![format!("127.0.0.1:{port}"), format!("localhost:{port}")]
}

/// Constant-time comparison (a timing difference never tells how much of a guess was right).
fn same(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len() && a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

/// Why `req` is refused before MCP sees it (None: it may go on).
pub fn refusal(headers: &hyper::HeaderMap, method: &Method, path: &str, port: u16, token: &str) -> Option<(StatusCode, &'static str)> {
    let host = headers.get(header::HOST).and_then(|h| h.to_str().ok()).map(|h| h.trim().to_ascii_lowercase());
    if !host.is_some_and(|h| allowed_hosts(port).contains(&h)) {
        return Some((StatusCode::FORBIDDEN, "forbidden: this server answers only to 127.0.0.1 and localhost on its own port"));
    }
    if headers.contains_key(header::ORIGIN) || method == Method::OPTIONS {
        return Some((StatusCode::FORBIDDEN, "forbidden: browser pages cannot use the Kiln Launcher's MCP server"));
    }
    let given = headers.get(header::AUTHORIZATION).and_then(|h| h.to_str().ok()).and_then(|h| {
        let (scheme, rest) = h.trim().split_once(' ')?;
        scheme.eq_ignore_ascii_case("bearer").then(|| rest.trim())
    });
    if !given.is_some_and(|g| !token.is_empty() && same(g.as_bytes(), token.as_bytes())) {
        return Some((StatusCode::UNAUTHORIZED, "unauthorized: send Authorization: Bearer <token> (Kiln Launcher > Settings > AI assistants)"));
    }
    if path.trim_end_matches('/') != super::endpoint::PATH {
        return Some((StatusCode::NOT_FOUND, "not found: the MCP endpoint is /mcp"));
    }
    None
}

impl Front {
    pub fn new(mcp: LauncherMcp, port: u16, token: Token, ct: CancellationToken) -> Arc<Front> {
        let config = StreamableHttpServerConfig::default()
            .with_legacy_session_mode(false)
            .with_json_response(true)
            .with_sse_keep_alive(Some(Duration::from_secs(15)))
            .with_allowed_hosts(allowed_hosts(port))
            .enforce_origin_validation()
            .with_max_request_body_bytes(MAX_BODY)
            .with_cancellation_token(ct);
        let svc = StreamableHttpService::new(move || Ok(mcp.clone()), Arc::new(LocalSessionManager::default()), config);
        Arc::new(Front { port, token, busy: Arc::new(Semaphore::new(CONCURRENT)), mcp: svc })
    }

    pub async fn handle(self: Arc<Self>, req: Request<Incoming>) -> Response<RespBody> {
        let token = self.token.read().unwrap_or_else(|e| e.into_inner()).clone();
        if let Some((status, why)) = refusal(req.headers(), req.method(), req.uri().path(), self.port, &token) {
            super::audit::refused(why);
            let mut r = plain(status, why);
            if status == StatusCode::UNAUTHORIZED {
                r.headers_mut().insert(header::WWW_AUTHENTICATE, header::HeaderValue::from_static("Bearer realm=\"kiln-launcher\""));
            }
            return r;
        }
        let Ok(permit) = self.busy.clone().try_acquire_owned() else {
            let mut r = plain(StatusCode::SERVICE_UNAVAILABLE, "busy: try again in a moment");
            r.headers_mut().insert(header::RETRY_AFTER, header::HeaderValue::from_static("2"));
            return r;
        };
        let resp = self.mcp.handle(req).await;
        let (parts, body) = resp.into_parts();
        Response::from_parts(parts, Guarded { inner: body, _permit: permit }.boxed())
    }
}

/// Serves on `listener` until `ct` is cancelled; then the socket closes (nothing listens on the port any more).
pub async fn serve(listener: std::net::TcpListener, front: Arc<Front>, ct: CancellationToken) {
    let listener = match tokio::net::TcpListener::from_std(listener) {
        Ok(l) => l,
        Err(e) => {
            super::audit::event(&format!("the server could not use its socket: {e}"));
            return;
        }
    };
    let conns = Arc::new(Semaphore::new(64));
    loop {
        let (stream, peer): (tokio::net::TcpStream, SocketAddr) = tokio::select! {
            _ = ct.cancelled() => break,
            r = listener.accept() => match r {
                Ok(x) => x,
                Err(_) => {
                    tokio::time::sleep(Duration::from_millis(100)).await;
                    continue;
                }
            },
        };
        if !peer.ip().is_loopback() {
            drop(stream);
            continue;
        }
        let Ok(permit) = conns.clone().try_acquire_owned() else {
            drop(stream);
            continue;
        };
        let front = front.clone();
        let ct = ct.clone();
        tokio::spawn(async move {
            let _permit = permit;
            let svc = hyper::service::service_fn(move |req| {
                let front = front.clone();
                async move { Ok::<_, Infallible>(front.handle(req).await) }
            });
            let conn = hyper::server::conn::http1::Builder::new()
                .timer(TokioTimer::new())
                .header_read_timeout(Duration::from_secs(15))
                .keep_alive(true)
                .serve_connection(TokioIo::new(stream), svc);
            tokio::pin!(conn);
            tokio::select! {
                _ = conn.as_mut() => {}
                _ = ct.cancelled() => conn.as_mut().graceful_shutdown(),
            }
        });
    }
    drop(listener);
}
