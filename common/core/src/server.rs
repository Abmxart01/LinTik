//! Loopback-only HTTP server for the OBS Browser Source overlay and its editor.
//! Serves no credentials; writes require the per-install editor token.
use crate::{css, state};
use serde_json::{json, Value};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, AtomicU16, AtomicUsize, Ordering};
use std::sync::mpsc::{sync_channel, RecvTimeoutError, SyncSender};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;
use tungstenite::{handshake::derive_accept_key, protocol::Role, Message, WebSocket};

const MAX_CONNECTIONS: usize = 128;
const MAX_BODY: usize = 2 * 1024 * 1024;
const MAX_IMAGE: usize = 5 * 1024 * 1024;
const CSP: &str = "default-src 'none'; script-src 'self'; style-src 'unsafe-inline' 'self' https:; \
img-src data: https: 'self'; font-src data: https:; connect-src 'self' ws://127.0.0.1:* ws://localhost:*; frame-src 'self'; base-uri 'none'; form-action 'none'";

static PORT: AtomicU16 = AtomicU16::new(0);
static CONNECTIONS: AtomicUsize = AtomicUsize::new(0);
static CLIENTS: Mutex<Vec<SyncSender<Arc<str>>>> = Mutex::new(Vec::new());
static SERVER: Mutex<Option<(Arc<AtomicBool>, JoinHandle<()>)>> = Mutex::new(None);

pub fn port() -> u16 {
    PORT.load(Ordering::SeqCst)
}

/// Never blocks: a client that falls 1024 messages behind is dropped and reconnects.
pub fn publish(event: &str, data: &Value) {
    let msg: Arc<str> = json!({ "event": event, "data": data }).to_string().into();
    CLIENTS.lock().unwrap_or_else(|e| e.into_inner()).retain(|c| c.try_send(msg.clone()).is_ok());
}

/// Binds the preferred port, or one of the nine after it if taken.
pub fn start(preferred: u16) -> Result<u16, String> {
    stop();
    let listener = (0..10u16)
        .filter_map(|i| preferred.checked_add(i))
        .find_map(|p| TcpListener::bind(("127.0.0.1", p)).ok())
        .ok_or_else(|| format!("Cannot listen on 127.0.0.1 ports {preferred}-{}", preferred.saturating_add(9)))?;
    let actual = listener.local_addr().map_err(|e| e.to_string())?.port();
    let stopping = Arc::new(AtomicBool::new(false));
    let flag = stopping.clone();
    let handle = thread::Builder::new()
        .name("lintik-http".into())
        .spawn(move || {
            for stream in listener.incoming() {
                if flag.load(Ordering::SeqCst) {
                    break;
                }
                let Ok(stream) = stream else { continue };
                if CONNECTIONS.fetch_add(1, Ordering::SeqCst) >= MAX_CONNECTIONS {
                    CONNECTIONS.fetch_sub(1, Ordering::SeqCst);
                    continue;
                }
                let flag = flag.clone();
                let spawned = thread::Builder::new().name("lintik-client".into()).spawn(move || {
                    let _ = handle(stream, &flag);
                    CONNECTIONS.fetch_sub(1, Ordering::SeqCst);
                });
                if spawned.is_err() {
                    CONNECTIONS.fetch_sub(1, Ordering::SeqCst);
                }
            }
        })
        .map_err(|e| e.to_string())?;
    PORT.store(actual, Ordering::SeqCst);
    *SERVER.lock().unwrap_or_else(|e| e.into_inner()) = Some((stopping, handle));
    Ok(actual)
}

/// Stops and joins every server thread: the plugin library must not be unloaded under them.
pub fn stop() {
    let server = SERVER.lock().unwrap_or_else(|e| e.into_inner()).take();
    if let Some((flag, handle)) = server {
        flag.store(true, Ordering::SeqCst);
        let _ = TcpStream::connect(("127.0.0.1", port()));
        let _ = handle.join();
        CLIENTS.lock().unwrap_or_else(|e| e.into_inner()).clear();
        for _ in 0..400 {
            if CONNECTIONS.load(Ordering::SeqCst) == 0 {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        PORT.store(0, Ordering::SeqCst);
    }
}

/// The player page frames YouTube, which also refuses to play without a referrer.
const PLAYER_CSP: &str = "default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; connect-src 'self'; \
frame-src https://www.youtube.com; base-uri 'none'; form-action 'none'";

fn respond(s: &mut TcpStream, status: &str, ctype: &str, body: &[u8]) -> std::io::Result<()> {
    respond_as(s, status, ctype, body, "no-referrer", CSP)
}

fn respond_as(s: &mut TcpStream, status: &str, ctype: &str, body: &[u8], referrer: &str, csp: &str) -> std::io::Result<()> {
    write!(s, "HTTP/1.1 {status}\r\nContent-Type: {ctype}\r\nContent-Length: {}\r\nCache-Control: no-store\r\n\
X-Content-Type-Options: nosniff\r\nReferrer-Policy: {referrer}\r\nContent-Security-Policy: {csp}\r\nConnection: close\r\n\r\n", body.len())?;
    s.write_all(body)
}

fn reply_json(s: &mut TcpStream, status: &str, v: Value) -> std::io::Result<()> {
    respond(s, status, "application/json", v.to_string().as_bytes())
}

fn overlay_state() -> Value {
    let s = state::lock();
    json!({ "overlay": s.settings.overlay, "music": s.music.public_view(), "lyric": crate::lyrics::line(),
        "stats": { "viewers": s.viewers, "likes": s.likes }, "session": s.session.view() })
}

fn handle(mut stream: TcpStream, stopping: &AtomicBool) -> std::io::Result<()> {
    stream.set_read_timeout(Some(Duration::from_secs(3)))?;
    stream.set_write_timeout(Some(Duration::from_secs(3)))?;
    let mut reader = BufReader::new(stream.try_clone()?).take(64 * 1024);
    let mut line = String::new();
    reader.read_line(&mut line)?;
    let mut parts = line.split_whitespace();
    let method = parts.next().unwrap_or("").to_string();
    let target = parts.next().unwrap_or("").to_string();
    let path = target.split(['?', '#']).next().unwrap_or("").to_string();
    let (mut host, mut token, mut length) = (String::new(), String::new(), 0usize);
    let mut from_player = false;
    let (mut origin, mut ws_key) = (String::new(), String::new());
    loop {
        let mut h = String::new();
        if reader.read_line(&mut h)? == 0 || h.trim().is_empty() {
            break;
        }
        if let Some((k, v)) = h.split_once(':') {
            match k.to_ascii_lowercase().as_str() {
                "host" => host = v.trim().to_string(),
                "x-lintik-token" => token = v.trim().to_string(),
                "x-lintik-player" => from_player = true,
                "origin" => origin = v.trim().to_string(),
                "sec-websocket-key" => ws_key = v.trim().to_string(),
                "content-length" => length = v.trim().parse().unwrap_or(usize::MAX),
                _ => {}
            }
        }
    }
    // Rejects DNS-rebinding pages that point their own name at 127.0.0.1.
    let p = port();
    if host != format!("127.0.0.1:{p}") && host != format!("localhost:{p}") {
        return respond(&mut stream, "403 Forbidden", "text/plain", b"forbidden host");
    }

    const HTML: &str = "text/html; charset=utf-8";
    const JS: &str = "text/javascript; charset=utf-8";
    match (method.as_str(), path.as_str()) {
        ("GET", "/overlay") => respond(&mut stream, "200 OK", HTML, include_bytes!("../../web/overlay.html")),
        ("GET", "/overlay.js") => respond(&mut stream, "200 OK", JS, include_bytes!("../../web/overlay.js")),
        ("GET", "/editor") => respond(&mut stream, "200 OK", HTML, include_bytes!("../../web/editor.html")),
        ("GET", "/editor.js") => respond(&mut stream, "200 OK", JS, include_bytes!("../../web/editor.js")),
        ("GET", "/player") => respond_as(&mut stream, "200 OK", HTML, include_bytes!("../../web/player.html"),
            "strict-origin-when-cross-origin", PLAYER_CSP),
        ("GET", "/player.js") => respond(&mut stream, "200 OK", JS, include_bytes!("../../web/player.js")),
        ("GET", "/api/player") => reply_json(&mut stream, "200 OK", crate::player::now_playing()),
        // Another website cannot send this header without a preflight, which fails here.
        ("POST", "/api/player/done") if from_player && length <= 256 => {
            reader.set_limit(length as u64);
            let mut body = Vec::with_capacity(length);
            reader.read_to_end(&mut body)?;
            let v: Value = serde_json::from_slice(&body).unwrap_or(Value::Null);
            if let Some(id) = v["id"].as_u64() {
                crate::player::done(id, v["ok"] == true);
            }
            reply_json(&mut stream, "200 OK", json!({}))
        }
        ("POST", "/api/player/position") if from_player && length <= 256 => {
            reader.set_limit(length as u64);
            let mut body = Vec::with_capacity(length);
            reader.read_to_end(&mut body)?;
            let v: Value = serde_json::from_slice(&body).unwrap_or(Value::Null);
            if let (Some(video), Some(at), Some(total)) = (v["video"].as_str(), v["time"].as_f64(), v["duration"].as_f64()) {
                crate::lyrics::position(video, at, total);
            }
            reply_json(&mut stream, "200 OK", json!({}))
        }
        ("GET", p) if p.starts_with("/media/") => match read_image(&p["/media/".len()..]) {
            Some((ctype, data)) => respond(&mut stream, "200 OK", ctype, &data),
            None => respond(&mut stream, "404 Not Found", "text/plain", b"not found"),
        },
        ("POST", "/api/media") => {
            let expected = state::lock().settings.token.clone();
            if expected.is_empty() || token != expected {
                return reply_json(&mut stream, "401 Unauthorized", json!({ "error": "Open the editor from LinTik to get write access." }));
            }
            if length > MAX_IMAGE {
                return reply_json(&mut stream, "413 Payload Too Large", json!({ "error": "Image is larger than 5 MB" }));
            }
            reader.set_limit(length as u64);
            let mut body = Vec::with_capacity(length);
            reader.read_to_end(&mut body)?;
            match save_image(&body) {
                Ok(url) => reply_json(&mut stream, "200 OK", json!({ "url": url })),
                Err(e) => reply_json(&mut stream, "400 Bad Request", json!({ "error": e })),
            }
        }
        ("GET", "/api/state") => reply_json(&mut stream, "200 OK", overlay_state()),
        // WebSockets are not covered by CORS: only our own pages may listen.
        ("GET", "/events") if !ws_key.is_empty() && origin == format!("http://{host}") => events(stream, &ws_key, stopping),
        ("POST", "/api/overlay" | "/api/validate" | "/api/test") => {
            let expected = state::lock().settings.token.clone();
            if expected.is_empty() || token != expected {
                return reply_json(&mut stream, "401 Unauthorized", json!({ "error": "Open the editor from LinTik to get write access." }));
            }
            if length > MAX_BODY {
                return reply_json(&mut stream, "413 Payload Too Large", json!({ "error": "Body too large" }));
            }
            reader.set_limit(length as u64);
            let mut body = Vec::with_capacity(length);
            reader.read_to_end(&mut body)?;
            let Ok(v) = serde_json::from_slice::<Value>(&body) else {
                return reply_json(&mut stream, "400 Bad Request", json!({ "error": "Invalid JSON" }));
            };
            match path.as_str() {
                "/api/validate" => {
                    let errors = css::validate(v.get("css").and_then(Value::as_str).unwrap_or(""));
                    reply_json(&mut stream, "200 OK", json!({ "errors": errors }))
                }
                "/api/test" => {
                    // Preview only: reaches overlays, never automation or the music queue.
                    let mut ev = v;
                    ev["test"] = json!(true);
                    publish("live", &ev);
                    reply_json(&mut stream, "200 OK", json!({}))
                }
                _ => {
                    let result = state::lock().set_overlay(v);
                    match result {
                        Ok(()) => reply_json(&mut stream, "200 OK", json!({})),
                        Err(e) => reply_json(&mut stream, "400 Bad Request", json!({ "error": e })),
                    }
                }
            }
        }
        _ => respond(&mut stream, "404 Not Found", "text/plain", b"not found"),
    }
}

/// Uploaded alert images live next to the settings file.
fn media_dir() -> Option<std::path::PathBuf> {
    state::lock().path.parent().filter(|d| !d.as_os_str().is_empty()).map(|d| d.join("media"))
}

const IMAGE_TYPES: [(&str, &str); 4] = [("png", "image/png"), ("jpg", "image/jpeg"), ("gif", "image/gif"), ("webp", "image/webp")];

/// The type comes from the file's first bytes, never from its name.
fn save_image(data: &[u8]) -> Result<String, String> {
    let ext = match data {
        [0x89, b'P', b'N', b'G', ..] => "png",
        [0xff, 0xd8, 0xff, ..] => "jpg",
        [b'G', b'I', b'F', b'8', ..] => "gif",
        [b'R', b'I', b'F', b'F', _, _, _, _, b'W', b'E', b'B', b'P', ..] => "webp",
        _ => return Err("Only PNG, JPG, GIF or WEBP images".into()),
    };
    let dir = media_dir().ok_or("No settings folder to store the image in")?;
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let name = format!("{}.{ext}", state::random_token());
    std::fs::write(dir.join(&name), data).map_err(|e| e.to_string())?;
    Ok(format!("/media/{name}"))
}

/// Serves only the names `save_image` makes, so no path can leave the folder.
fn read_image(name: &str) -> Option<(&'static str, Vec<u8>)> {
    let (stem, ext) = name.split_once('.')?;
    if stem.is_empty() || !stem.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    let (_, ctype) = IMAGE_TYPES.iter().find(|(e, _)| *e == ext)?;
    std::fs::read(media_dir()?.join(name)).ok().map(|d| (*ctype, d))
}

/// A WebSocket, not server-sent events: the browser in OBS allows only six HTTP
/// connections to one server across all its sources, so a seventh overlay stayed blank.
fn events(mut stream: TcpStream, key: &str, stopping: &AtomicBool) -> std::io::Result<()> {
    let (tx, rx) = sync_channel::<Arc<str>>(1024);
    CLIENTS.lock().unwrap_or_else(|e| e.into_inner()).push(tx);
    stream.set_nodelay(true)?;
    write!(stream, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\n\r\n",
        derive_accept_key(key.as_bytes()))?;
    let mut socket = WebSocket::from_raw_socket(stream, Role::Server, None);
    let mut idle = 0u32;
    while !stopping.load(Ordering::SeqCst) {
        let msg = match rx.recv_timeout(Duration::from_millis(250)) {
            Ok(msg) => Message::Text(msg.to_string()),
            Err(RecvTimeoutError::Timeout) => {
                idle += 1;
                if idle < 40 {
                    continue;
                }
                idle = 0;
                Message::Ping(Vec::new())
            }
            Err(RecvTimeoutError::Disconnected) => break,
        };
        if socket.send(msg).is_err() {
            break;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn request(port: u16, raw: &str) -> String {
        let mut s = TcpStream::connect(("127.0.0.1", port)).unwrap();
        s.write_all(raw.replace("{p}", &port.to_string()).as_bytes()).unwrap();
        let mut out = String::new();
        let _ = s.read_to_string(&mut out);
        out
    }

    #[test]
    fn enforces_host_and_token_and_shuts_down() {
        let _guard = state::TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        state::lock().settings.token = "secret-token-000000".into();
        let p = start(47890).unwrap();
        assert!(request(p, "GET /overlay HTTP/1.1\r\nHost: 127.0.0.1:{p}\r\n\r\n").starts_with("HTTP/1.1 200"));
        assert!(request(p, "GET /api/state HTTP/1.1\r\nHost: evil.example:{p}\r\n\r\n").starts_with("HTTP/1.1 403"));
        let st = request(p, "GET /api/state HTTP/1.1\r\nHost: localhost:{p}\r\n\r\n");
        assert!(!st.contains("secret-token") && !st.contains("credential"));
        assert!(request(p, "POST /api/overlay HTTP/1.1\r\nHost: localhost:{p}\r\nContent-Length: 2\r\n\r\n{}").starts_with("HTTP/1.1 401"));
        let body = "{\"css\":\"a{\"}";
        let ok = request(p, &format!("POST /api/validate HTTP/1.1\r\nHost: localhost:{{p}}\r\nX-LinTik-Token: secret-token-000000\r\nContent-Length: {}\r\n\r\n{body}", body.len()));
        assert!(ok.contains("never closed"), "{ok}");
        let url = format!("ws://127.0.0.1:{p}/events");
        let connect = |origin: String| {
            use tungstenite::client::IntoClientRequest;
            let mut req = url.as_str().into_client_request().unwrap();
            req.headers_mut().insert("Origin", origin.parse().unwrap());
            let tcp = TcpStream::connect(("127.0.0.1", p)).unwrap();
            tungstenite::client(req, tcp).map(|(ws, _)| ws)
        };
        assert!(connect("http://evil.example".into()).is_err());
        // More listeners than a browser's six-per-server HTTP limit.
        let mut sockets: Vec<_> = (0..12).map(|_| connect(format!("http://127.0.0.1:{p}")).unwrap()).collect();
        thread::sleep(Duration::from_millis(100));
        publish("live", &json!({ "kind": "follow" }));
        for ws in &mut sockets {
            assert!(ws.read().unwrap().to_text().unwrap().contains("follow"));
        }
        let dir = std::env::temp_dir().join(format!("lintik-media-{}", std::process::id()));
        state::lock().path = dir.join("lintik.json");
        let upload = |body: &str| request(p, &format!("POST /api/media HTTP/1.1\r\nHost: localhost:{{p}}\r\nX-LinTik-Token: secret-token-000000\r\nContent-Length: {}\r\n\r\n{body}", body.len()));
        assert!(upload("<svg/>").starts_with("HTTP/1.1 400"));
        let saved = upload("GIF89a-test");
        let url = &saved[saved.find("/media/").unwrap()..saved.find(".gif").unwrap() + 4];
        assert!(request(p, &format!("GET {url} HTTP/1.1\r\nHost: localhost:{{p}}\r\n\r\n")).ends_with("GIF89a-test"));
        assert!(request(p, "GET /media/../lintik.json HTTP/1.1\r\nHost: localhost:{p}\r\n\r\n").starts_with("HTTP/1.1 404"));
        state::lock().path = Default::default();
        std::fs::remove_dir_all(dir).ok();
        stop();
        assert_eq!(port(), 0);
        assert!(TcpStream::connect(("127.0.0.1", p)).is_err());
    }
}
