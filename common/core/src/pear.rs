//! Optional song-request target: Pear Desktop (an unofficial YouTube Music app)
//! through its "API Server" plugin. Only loopback is contacted. LinTik never
//! sees the Google sign-in; it sends search and queue commands.
use std::io::{ErrorKind, Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, RecvTimeoutError, Sender};
use std::sync::Mutex;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::{server, state};

pub const PREFIX: &str = "pear:";
const MAX_RESPONSE: usize = 8 * 1024 * 1024;

static WORKER: Mutex<Option<(Sender<&'static str>, JoinHandle<()>)>> = Mutex::new(None);
static STOP: AtomicBool = AtomicBool::new(false);
static NOTICES: Mutex<Vec<String>> = Mutex::new(Vec::new());

fn notify(text: String) {
    server::publish("notice", &json!({ "text": text }));
    let mut n = NOTICES.lock().unwrap_or_else(|e| e.into_inner());
    if n.len() < 50 {
        n.push(text);
    }
}

pub fn take_notices() -> Vec<String> {
    std::mem::take(&mut *NOTICES.lock().unwrap_or_else(|e| e.into_inner()))
}

pub fn start() {
    let mut worker = WORKER.lock().unwrap_or_else(|e| e.into_inner());
    if worker.is_some() {
        return;
    }
    STOP.store(false, Ordering::SeqCst);
    let (tx, rx) = channel::<&'static str>();
    let handle = std::thread::spawn(move || {
        let mut client = Client::default();
        while !STOP.load(Ordering::SeqCst) {
            match rx.recv_timeout(Duration::from_millis(500)) {
                Ok(action) => client.control(action),
                Err(RecvTimeoutError::Timeout) => client.tick(),
                Err(RecvTimeoutError::Disconnected) => break,
            }
        }
    });
    *worker = Some((tx, handle));
}

pub fn stop() {
    STOP.store(true, Ordering::SeqCst);
    let worker = WORKER.lock().unwrap_or_else(|e| e.into_inner()).take();
    if let Some((tx, handle)) = worker {
        drop(tx);
        let _ = handle.join();
    }
}

/// Queues a player action ("toggle-play", "pause" or "next").
pub fn control(action: &str) {
    let action = match action {
        "toggle-play" => "toggle-play",
        "pause" => "pause",
        "next" => "next",
        _ => return,
    };
    if let Some((tx, _)) = WORKER.lock().unwrap_or_else(|e| e.into_inner()).as_ref() {
        let _ = tx.send(action);
    }
}

#[derive(Default)]
pub(crate) struct Client {
    token: String,
    /// Song handed to Pear that has not started yet. The next request waits for
    /// it, so that "play after current" keeps the request order.
    waiting: Option<(String, Instant)>,
    retry_at: Option<Instant>,
    checked_at: Option<Instant>,
    offline: bool,
}

impl Client {
    fn call(&mut self, port: u16, method: &str, path: &str, body: Option<&Value>) -> Result<(u16, Value), String> {
        for attempt in 0..2 {
            if self.token.is_empty() {
                // Pear shows an "Allow" dialog the first time, so wait longer here.
                let (status, v) = http(port, "POST", "/auth/LinTik", "", None, Duration::from_secs(60))?;
                if status != 200 {
                    return Err("Pear Desktop refused access for LinTik".into());
                }
                self.token = v.get("accessToken").and_then(Value::as_str).unwrap_or("").to_string();
            }
            let (status, v) = http(port, method, path, &self.token, body, Duration::from_secs(10))?;
            if (status == 401 || status == 403) && attempt == 0 {
                self.token.clear();
                continue;
            }
            if status >= 300 {
                return Err(format!("Pear Desktop answered HTTP {status}"));
            }
            return Ok((status, v));
        }
        Err("Pear Desktop rejected the access token".into())
    }

    fn failed(&mut self, error: &str) {
        if !self.offline {
            notify(format!("Pear Desktop: {error}. Requests stay in the queue."));
        }
        self.offline = true;
        self.retry_at = Some(Instant::now() + Duration::from_secs(10));
    }

    fn control(&mut self, action: &str) {
        let port = state::lock().settings.music.pear_port;
        if let Err(e) = self.call(port, "POST", &format!("/api/v1/{action}"), None) {
            notify(format!("Pear Desktop: {e}"));
        }
    }

    pub(crate) fn tick(&mut self) {
        if self.retry_at.is_some_and(|t| Instant::now() < t) {
            return;
        }
        let (port, request) = {
            let s = state::lock();
            if s.settings.music.source != "pear" {
                return;
            }
            let next = s.music.queue.iter().find(|r| r.approved && r.track.uri.starts_with(PREFIX));
            (s.settings.music.pear_port, next.map(|r| (r.id, r.user.clone(), r.track.title.clone())))
        };
        let Some((id, user, query)) = request else { return };

        if let Some((video, since)) = self.waiting.clone() {
            if self.checked_at.is_some_and(|t| t.elapsed() < Duration::from_secs(2)) {
                return;
            }
            self.checked_at = Some(Instant::now());
            match self.call(port, "GET", "/api/v1/song", None) {
                Ok((_, song)) => {
                    let started = song.get("videoId").and_then(Value::as_str) == Some(video.as_str());
                    if started || since.elapsed() > Duration::from_secs(900) {
                        self.waiting = None;
                    } else {
                        return;
                    }
                }
                Err(e) => return self.failed(&e),
            }
        }

        let found = match self.call(port, "POST", "/api/v1/search", Some(&json!({ "query": query }))) {
            Ok((_, result)) => first_video(&result),
            Err(e) => return self.failed(&e),
        };
        // The streamer may have removed the request while the search ran.
        if !state::lock().music.queue.iter().any(|r| r.id == id) {
            return;
        }
        let Some((video, title)) = found else {
            self.finish(id, false);
            notify(format!("{user}: \"{query}\" was not found on YouTube Music"));
            return;
        };
        let body = json!({ "videoId": video, "insertPosition": "INSERT_AFTER_CURRENT_VIDEO" });
        if let Err(e) = self.call(port, "POST", "/api/v1/queue", Some(&body)) {
            return self.failed(&e);
        }
        self.offline = false;
        self.retry_at = None;
        self.waiting = Some((video, Instant::now()));
        self.finish(id, true);
        notify(format!("Up next for {user}: {title}"));
    }

    fn finish(&self, id: u64, played: bool) {
        let mut s = state::lock();
        if played {
            s.music.complete(id);
        } else {
            s.music.remove(id);
        }
        s.publish_music();
    }
}

/// First playable result (video id, title) in a YouTube Music search response.
fn first_video(v: &Value) -> Option<(String, String)> {
    let text = |p: &str, v: &Value| v.pointer(p).and_then(Value::as_str).map(String::from);
    if let Some(card) = v.get("musicCardShelfRenderer") {
        if let Some(id) = text("/title/runs/0/navigationEndpoint/watchEndpoint/videoId", card) {
            return Some((id, text("/title/runs/0/text", card).unwrap_or_default()));
        }
    }
    if let Some(item) = v.get("musicResponsiveListItemRenderer") {
        if let Some(id) = text("/playlistItemData/videoId", item) {
            let title = text("/flexColumns/0/musicResponsiveListItemFlexColumnRenderer/text/runs/0/text", item);
            return Some((id, title.unwrap_or_default()));
        }
    }
    match v {
        Value::Array(a) => a.iter().find_map(first_video),
        Value::Object(o) => o.values().find_map(first_video),
        _ => None,
    }
}

fn http(port: u16, method: &str, path: &str, token: &str, body: Option<&Value>, limit: Duration) -> Result<(u16, Value), String> {
    let offline = |_| "not reachable. Start it and enable the API Server plugin".to_string();
    let addr = SocketAddr::from(([127, 0, 0, 1], port));
    let mut stream = TcpStream::connect_timeout(&addr, Duration::from_secs(2)).map_err(offline)?;
    stream.set_read_timeout(Some(Duration::from_millis(250))).map_err(offline)?;
    stream.set_write_timeout(Some(Duration::from_secs(2))).map_err(offline)?;
    let body = body.map(Value::to_string).unwrap_or_default();
    let auth = if token.is_empty() { String::new() } else { format!("Authorization: Bearer {token}\r\n") };
    write!(stream, "{method} {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n{auth}Content-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len()).map_err(offline)?;

    // Short read slices keep OBS shutdown responsive while Pear waits on its dialog.
    let deadline = Instant::now() + limit;
    let mut raw = Vec::new();
    let mut chunk = [0u8; 8192];
    loop {
        if STOP.load(Ordering::SeqCst) || Instant::now() > deadline || raw.len() > MAX_RESPONSE {
            return Err("no answer in time".into());
        }
        match stream.read(&mut chunk) {
            Ok(0) => break,
            Ok(n) => raw.extend_from_slice(&chunk[..n]),
            Err(e) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut | ErrorKind::Interrupted) => {}
            Err(e) => return Err(offline(e)),
        }
        if let Some(done) = parse(&raw, false) {
            return Ok(done);
        }
    }
    parse(&raw, true).ok_or_else(|| "sent an incomplete answer".into())
}

/// Returns the status and JSON body once the response is complete.
fn parse(raw: &[u8], closed: bool) -> Option<(u16, Value)> {
    let split = raw.windows(4).position(|w| w == b"\r\n\r\n")?;
    let head = std::str::from_utf8(&raw[..split]).ok()?.to_ascii_lowercase();
    let status: u16 = head.split_whitespace().nth(1)?.parse().ok()?;
    let mut body = raw[split + 4..].to_vec();
    let header = |name: &str| head.lines().find_map(|l| l.strip_prefix(name)).map(str::trim);
    if header("transfer-encoding:").is_some_and(|v| v.contains("chunked")) {
        body = unchunk(&body)?;
    } else if let Some(len) = header("content-length:").and_then(|v| v.parse::<usize>().ok()) {
        if body.len() < len {
            return None;
        }
        body.truncate(len);
    } else if !closed && status != 204 {
        return None;
    }
    Some((status, serde_json::from_slice(&body).unwrap_or(Value::Null)))
}

fn unchunk(mut data: &[u8]) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    loop {
        let end = data.windows(2).position(|w| w == b"\r\n")?;
        let size = usize::from_str_radix(std::str::from_utf8(&data[..end]).ok()?.split(';').next()?.trim(), 16).ok()?;
        if size == 0 {
            return Some(out);
        }
        let start = end + 2;
        out.extend_from_slice(data.get(start..start.checked_add(size)?)?);
        data = data.get(start + size + 2..)?;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{BufRead, BufReader};
    use std::net::TcpListener;

    #[test]
    fn forwards_approved_requests_in_order() {
        // Stand-in for the API Server: records what it receives.
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let (seen_tx, seen) = channel::<String>();
        std::thread::spawn(move || {
            for stream in listener.incoming() {
                let mut stream = stream.unwrap();
                let mut r = BufReader::new(stream.try_clone().unwrap());
                let (mut first, mut line, mut len) = (String::new(), String::new(), 0);
                r.read_line(&mut first).unwrap();
                while r.read_line(&mut line).unwrap() > 2 {
                    if let Some(v) = line.to_ascii_lowercase().strip_prefix("content-length:") {
                        len = v.trim().parse().unwrap();
                    }
                    line.clear();
                }
                let mut body = vec![0; len];
                r.read_exact(&mut body).unwrap();
                seen_tx.send(format!("{} {}", first.trim(), String::from_utf8_lossy(&body))).unwrap();
                let reply = if first.contains("/auth/") {
                    r#"{"accessToken":"t"}"#
                } else if first.contains("/search") {
                    r#"{"contents":[{"musicResponsiveListItemRenderer":{"playlistItemData":{"videoId":"abc"},"flexColumns":[{"musicResponsiveListItemFlexColumnRenderer":{"text":{"runs":[{"text":"Blue Sky"}]}}}]}}]}"#
                } else {
                    r#"{"videoId":"other"}"#
                };
                let _ = write!(stream, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n{:x}\r\n{reply}\r\n0\r\n\r\n", reply.len());
            }
        });
        {
            let mut s = state::lock();
            s.settings.music.source = "pear".into();
            s.settings.music.pear_port = port;
            s.settings.music.require_approval = false;
            let cfg = s.settings.music.clone();
            s.music.handle_chat(&cfg, "A", "a", "!play blue sky", 100);
            s.music.handle_chat(&cfg, "B", "b", "!play red moon", 100);
            assert!(s.music.advance(&cfg).is_none(), "the local player must not take Pear requests");
        }
        let mut client = Client::default();
        client.tick();
        client.tick(); // second request waits until the first one starts
        let log: Vec<String> = seen.try_iter().collect();
        assert!(log.iter().any(|l| l.starts_with("POST /api/v1/search") && l.contains("blue sky")));
        assert!(log.iter().any(|l| l.starts_with("POST /api/v1/queue") && l.contains("\"abc\"") && l.contains("INSERT_AFTER_CURRENT_VIDEO")));
        assert!(!log.iter().any(|l| l.contains("red moon")));
        assert_eq!(state::lock().music.queue.len(), 1);
        assert!(take_notices().iter().any(|n| n.contains("Blue Sky")));
    }
}
