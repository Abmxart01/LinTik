use crate::ingest_api::{pooled_http_client, sanitize_response_excerpt, CLIENT_USER_AGENT};
use base64::engine::general_purpose::URL_SAFE_NO_PAD;
use base64::Engine;
use rand::RngCore;
use reqwest::header::{ACCEPT, ACCEPT_LANGUAGE, USER_AGENT};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::{Duration, Instant};
use thiserror::Error;
use url::Url;

const OAUTH_EXCHANGE_ENDPOINT: &str = "https://streamlabs.com/api/v5/slobs/auth/data";

static AUTH_ABORT_FLAG: AtomicBool = AtomicBool::new(false);
static AUTH_ACTIVE_FLAG: AtomicBool = AtomicBool::new(false);
static AUTH_GENERATION: AtomicU64 = AtomicU64::new(0);

#[derive(Debug, Error)]
pub enum AuthFailure {
    #[error("Could not start local login listener: {0}")]
    Listener(String),
    #[error("Could not open system browser: {0}")]
    BrowserLaunch(String),
    #[error("Browser sign-in timed out before completing")]
    TimedOut,
    #[error("Browser sign-in was cancelled")]
    Cancelled,
    #[error("Sign-in did not return an authorization code")]
    Rejected,
    #[error("Network error during sign-in: {0}")]
    Transport(#[from] reqwest::Error),
    #[error("Sign-in verification failed: {0}")]
    Exchange(String),
}

pub fn cancel_browser_auth() {
    AUTH_ABORT_FLAG.store(true, Ordering::SeqCst);
}

pub fn is_browser_auth_active() -> bool {
    AUTH_ACTIVE_FLAG.load(Ordering::SeqCst)
}

/// Generates an RFC 7636 PKCE verifier (64 random bytes encoded base64url = 86 chars).
pub fn create_pkce_pair() -> (String, String) {
    let mut raw = [0u8; 64];
    rand::thread_rng().fill_bytes(&mut raw);
    let verifier = URL_SAFE_NO_PAD.encode(raw);
    let digest = Sha256::digest(verifier.as_bytes());
    let challenge = URL_SAFE_NO_PAD.encode(digest);
    (verifier, challenge)
}

pub fn build_authorize_url(callback_port: u16, challenge: &str) -> String {
    format!(
        "https://streamlabs.com/slobs/login?skip_splash=true&external=electron&tiktok&force_verify&origin=slobs&port={callback_port}&code_challenge={challenge}&code_flow=true"
    )
}

/// Runs a cancellable PKCE browser sign-in flow using an ephemeral localhost loopback server.
pub fn run_browser_auth(timeout_secs: u64) -> Result<String, AuthFailure> {
    struct ActiveReset;
    impl Drop for ActiveReset {
        fn drop(&mut self) {
            AUTH_ACTIVE_FLAG.store(false, Ordering::SeqCst);
        }
    }

    let gen = AUTH_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
    AUTH_ABORT_FLAG.store(false, Ordering::SeqCst);
    AUTH_ACTIVE_FLAG.store(true, Ordering::SeqCst);
    let _reset = ActiveReset;

    let (verifier, challenge) = create_pkce_pair();
    let listener =
        TcpListener::bind(("127.0.0.1", 0)).map_err(|e| AuthFailure::Listener(e.to_string()))?;
    let port = listener
        .local_addr()
        .map_err(|e| AuthFailure::Listener(e.to_string()))?
        .port();
    listener
        .set_nonblocking(true)
        .map_err(|e| AuthFailure::Listener(e.to_string()))?;

    let target_url = build_authorize_url(port, &challenge);
    open::that(&target_url).map_err(|e| AuthFailure::BrowserLaunch(e.to_string()))?;

    let code = await_loopback_code(&listener, Duration::from_secs(timeout_secs.max(10)), gen)?;
    if is_aborted(gen) {
        return Err(AuthFailure::Cancelled);
    }

    let token = redeem_auth_code(OAUTH_EXCHANGE_ENDPOINT, &verifier, &code)?;
    if is_aborted(gen) {
        return Err(AuthFailure::Cancelled);
    }
    Ok(token)
}

fn is_aborted(gen: u64) -> bool {
    AUTH_ABORT_FLAG.load(Ordering::SeqCst) || AUTH_GENERATION.load(Ordering::SeqCst) != gen
}

fn read_request_head(stream: &mut TcpStream) -> Vec<u8> {
    // Winsock accepted sockets inherit non-blocking mode from the listener.
    let _ = stream.set_nonblocking(false);
    let _ = stream.set_read_timeout(Some(Duration::from_secs(3)));
    let deadline = Instant::now() + Duration::from_secs(3);
    let mut buffer = Vec::with_capacity(1024);
    let mut scratch = [0u8; 2048];

    while buffer.len() < 8192 && Instant::now() < deadline {
        match stream.read(&mut scratch) {
            Ok(0) => break,
            Ok(n) => {
                buffer.extend_from_slice(&scratch[..n]);
                if buffer.windows(4).any(|w| w == b"\r\n\r\n") {
                    break;
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                std::thread::sleep(Duration::from_millis(10));
                continue;
            }
            Err(_) => break,
        }
    }
    buffer
}

fn send_http(stream: &mut TcpStream, status: &str, content_type: Option<&str>, body: &str) {
    let response = match content_type {
        Some(ct) => format!(
            "HTTP/1.1 {status}\r\nContent-Type: {ct}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
            body.len()
        ),
        None => format!(
            "HTTP/1.1 {status}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
        ),
    };
    let _ = stream.write_all(response.as_bytes());
    let _ = stream.flush();
}

fn await_loopback_code(
    listener: &TcpListener,
    timeout: Duration,
    gen: u64,
) -> Result<String, AuthFailure> {
    let deadline = Instant::now() + timeout;

    while Instant::now() < deadline {
        if is_aborted(gen) {
            return Err(AuthFailure::Cancelled);
        }

        match listener.accept() {
            Ok((mut conn, _)) => {
                let raw = read_request_head(&mut conn);
                if raw.is_empty() {
                    continue;
                }
                let text = String::from_utf8_lossy(&raw);
                let request_line = text.lines().next().unwrap_or_default();
                let mut tokens = request_line.split_whitespace();
                let verb = tokens.next().unwrap_or_default();
                let target = tokens.next().unwrap_or("/");

                if !verb.eq_ignore_ascii_case("GET") {
                    send_http(&mut conn, "405 Method Not Allowed", None, "");
                    continue;
                }

                let full_uri = if target.starts_with("http://") || target.starts_with("https://") {
                    target.to_string()
                } else if target.starts_with('/') {
                    format!("http://127.0.0.1{target}")
                } else {
                    format!("http://127.0.0.1/{target}")
                };

                let parsed = Url::parse(&full_uri).ok();
                let route = parsed.as_ref().map(|u| u.path()).unwrap_or("/");
                if route != "/" && !target.contains("code=") && !target.contains("success=") {
                    send_http(&mut conn, "404 Not Found", None, "");
                    continue;
                }

                let mut seen_oauth_key = false;
                let mut ok_flag = false;
                let mut auth_code: Option<String> = None;

                if let Some(url) = parsed {
                    for (k, v) in url.query_pairs() {
                        match k.as_ref() {
                            "success" => {
                                seen_oauth_key = true;
                                ok_flag = v == "true";
                            }
                            "code" => {
                                seen_oauth_key = true;
                                if !v.is_empty() {
                                    auth_code = Some(v.into_owned());
                                }
                            }
                            "error" => {
                                seen_oauth_key = true;
                            }
                            _ => {}
                        }
                    }
                }

                if !seen_oauth_key {
                    send_http(&mut conn, "204 No Content", None, "");
                    continue;
                }

                if ok_flag {
                    if let Some(code) = auth_code {
                        let html = "<!doctype html><html><body style=\"font-family:system-ui,sans-serif;background:#18191c;color:#f2f3f5;display:flex;align-items:center;justify-content:center;height:100vh;margin:0\"><div style=\"text-align:center\"><h2>TikLite Connected</h2><p>You can close this browser tab and return to OBS Studio.</p></div></body></html>";
                        send_http(&mut conn, "200 OK", Some("text/html; charset=utf-8"), html);
                        return Ok(code);
                    }
                }

                let fail_html = "<!doctype html><html><body style=\"font-family:system-ui,sans-serif;background:#18191c;color:#f2f3f5;display:flex;align-items:center;justify-content:center;height:100vh;margin:0\"><div style=\"text-align:center\"><h2>Sign-In Failed</h2><p>Please return to OBS Studio and try connecting again.</p></div></body></html>";
                send_http(
                    &mut conn,
                    "400 Bad Request",
                    Some("text/html; charset=utf-8"),
                    fail_html,
                );
                return Err(AuthFailure::Rejected);
            }
            Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                std::thread::sleep(Duration::from_millis(40));
            }
            Err(e) => return Err(AuthFailure::Listener(e.to_string())),
        }
    }

    Err(AuthFailure::TimedOut)
}

pub fn redeem_auth_code(
    endpoint: &str,
    verifier: &str,
    code: &str,
) -> Result<String, AuthFailure> {
    let resp = pooled_http_client()
        .get(endpoint)
        .timeout(Duration::from_secs(12))
        .header(USER_AGENT, CLIENT_USER_AGENT)
        .header(ACCEPT, "*/*")
        .header(ACCEPT_LANGUAGE, "en-US")
        .header("Sec-Fetch-Site", "cross-site")
        .header("Sec-Fetch-Mode", "cors")
        .header("Sec-Fetch-Dest", "empty")
        .query(&[("code_verifier", verifier), ("code", code)])
        .send()?;

    let status = resp.status();
    let body = resp.text()?;
    if !status.is_success() {
        return Err(AuthFailure::Exchange(format!(
            "HTTP {status}: {}",
            sanitize_response_excerpt(&body)
        )));
    }

    let json: Value = serde_json::from_str(&body)
        .map_err(|_| AuthFailure::Exchange("Non-JSON response during sign-in.".into()))?;

    if !json.get("success").and_then(Value::as_bool).unwrap_or(false) {
        return Err(AuthFailure::Exchange(sanitize_response_excerpt(&body)));
    }

    json.get("data")
        .and_then(|d| d.get("oauth_token"))
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .map(|s| s.to_string())
        .ok_or_else(|| AuthFailure::Exchange("Missing access token in sign-in response.".into()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Mutex;

    static LOOPBACK_TEST_MUTEX: Mutex<()> = Mutex::new(());

    #[test]
    fn pkce_pair_is_valid_url_safe_base64() {
        let (verifier, challenge) = create_pkce_pair();
        assert!(verifier.len() >= 80);
        assert!(!verifier.contains('='));
        assert!(!challenge.contains('='));
        assert!(!challenge.contains('+'));
        assert!(!challenge.contains('/'));
    }

    #[test]
    fn loopback_ignores_probes_and_handles_fragmented_requests() {
        let _lock = LOOPBACK_TEST_MUTEX.lock().unwrap_or_else(|e| e.into_inner());
        let gen = AUTH_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        AUTH_ABORT_FLAG.store(false, Ordering::SeqCst);

        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        listener.set_nonblocking(true).unwrap();

        let client_thread = std::thread::spawn(move || {
            // Probe 1: /favicon.ico must not abort login
            {
                let mut s = TcpStream::connect(addr).unwrap();
                s.write_all(b"GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                    .unwrap();
                let mut buf = [0u8; 128];
                let _ = s.read(&mut buf);
            }
            // Probe 2: bare / preconnect
            {
                let mut s = TcpStream::connect(addr).unwrap();
                s.write_all(b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                    .unwrap();
                let mut buf = [0u8; 128];
                let _ = s.read(&mut buf);
            }
            // Real fragmented callback with absolute URI
            {
                let mut s = TcpStream::connect(addr).unwrap();
                std::thread::sleep(Duration::from_millis(50));
                let head = format!("GET http://127.0.0.1:{}/?success=true&code=", addr.port());
                s.write_all(head.as_bytes()).unwrap();
                std::thread::sleep(Duration::from_millis(30));
                s.write_all(b"tiklite_code_777 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                    .unwrap();
                let mut buf = [0u8; 512];
                let n = s.read(&mut buf).unwrap();
                let reply = String::from_utf8_lossy(&buf[..n]);
                assert!(reply.contains("200 OK"));
                assert!(reply.contains("TikLite Connected"));
            }
        });

        let code = await_loopback_code(&listener, Duration::from_secs(5), gen).unwrap();
        assert_eq!(code, "tiklite_code_777");
        client_thread.join().unwrap();
    }
}
