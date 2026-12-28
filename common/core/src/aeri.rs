//! Song requests through Aeri (https://aerimusic.app, unofficial YouTube Music
//! client) using its local remote-control WebSocket. Aeri has no search command,
//! so songs are looked up first, without an API key.
use std::collections::VecDeque;
use std::io::ErrorKind;
use std::net::{SocketAddr, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, RecvTimeoutError, Sender};
use std::sync::Mutex;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tungstenite::{Message, WebSocket};

use crate::{server, state};

pub const PREFIX: &str = "aeri:";
pub const PORT: u16 = 26540;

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
        let mut player = Player::new(PORT, youtube_search);
        while !STOP.load(Ordering::SeqCst) {
            match rx.recv_timeout(Duration::from_millis(100)) {
                Ok(action) => player.control(action),
                Err(RecvTimeoutError::Timeout) => player.tick(),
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

/// Queues a player action: "toggle", "next" or "pause".
pub fn control(action: &str) {
    let action = match action {
        "toggle" => "toggle",
        "next" => "next",
        "pause" => "pause",
        _ => return,
    };
    if let Some((tx, _)) = WORKER.lock().unwrap_or_else(|e| e.into_inner()).as_ref() {
        let _ = tx.send(action);
    }
}

type Search = fn(&str) -> Result<Option<(String, String)>, String>;

/// YouTube Music's "Songs" filter, as sent by its own web page.
const SONGS_ONLY: &str = "EgWKAQIIAWoMEA4QChADEAQQCRAF";

/// First song for a query: (video id, title). Uses the search endpoint of the
/// YouTube Music web page, which needs no API key or sign-in. It is not a
/// public API, so YouTube can change it without notice.
fn youtube_search(query: &str) -> Result<Option<(String, String)>, String> {
    let client = reqwest::blocking::Client::builder()
        .timeout(Duration::from_secs(8))
        .build()
        .map_err(|_| "cannot start the search client".to_string())?;
    let ask = |songs_only: bool| -> Result<Option<(String, String)>, String> {
        let mut body = json!({ "context": { "client": { "clientName": "WEB_REMIX", "clientVersion": "1.20261201.01.00", "hl": "id" } }, "query": query });
        if songs_only {
            body["params"] = json!(SONGS_ONLY);
        }
        let response = client
            .post("https://music.youtube.com/youtubei/v1/search?prettyPrint=false")
            .header("Origin", "https://music.youtube.com")
            .json(&body)
            .send()
            .map_err(|_| "song search failed (no connection)".to_string())?;
        let status = response.status().as_u16();
        if status != 200 {
            return Err(format!("song search failed (HTTP {status})"));
        }
        let v: Value = response.json().map_err(|_| "YouTube Music sent an unreadable answer".to_string())?;
        Ok(first_video(&v))
    };
    match ask(true)? {
        Some(found) => Ok(Some(found)),
        None => ask(false),
    }
}

/// First playable result (video id, title) in a YouTube Music search answer.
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

/// A request that was sent to Aeri and has not started playing yet.
struct Pending {
    video: String,
    since: Instant,
    /// Skip the current song as soon as Aeri lists this one as next.
    skip: bool,
}

struct Player {
    port: u16,
    search: Search,
    socket: Option<WebSocket<TcpStream>>,
    snapshot: Value,
    pending: Option<Pending>,
    /// Video ids of requests, so that one viewer's song never cuts another's.
    requested: VecDeque<String>,
    retry_at: Option<Instant>,
    offline: bool,
}

impl Player {
    fn new(port: u16, search: Search) -> Self {
        Player { port, search, socket: None, snapshot: Value::Null, pending: None, requested: VecDeque::new(), retry_at: None, offline: false }
    }

    fn connect(&mut self) -> Result<(), String> {
        if self.socket.is_some() {
            return Ok(());
        }
        let fail = || "not reachable. Open Aeri and turn on its remote control".to_string();
        let addr = SocketAddr::from(([127, 0, 0, 1], self.port));
        let stream = TcpStream::connect_timeout(&addr, Duration::from_secs(1)).map_err(|_| fail())?;
        stream.set_read_timeout(Some(Duration::from_secs(3))).map_err(|_| fail())?;
        stream.set_write_timeout(Some(Duration::from_secs(2))).map_err(|_| fail())?;
        let (socket, _) = tungstenite::client(format!("ws://127.0.0.1:{}", self.port), stream).map_err(|_| fail())?;
        socket.get_ref().set_read_timeout(Some(Duration::from_millis(20))).map_err(|_| fail())?;
        self.socket = Some(socket);
        self.snapshot = Value::Null;
        Ok(())
    }

    fn read(&mut self) -> Result<(), String> {
        let Some(socket) = self.socket.as_mut() else { return Ok(()) };
        for _ in 0..32 {
            match socket.read() {
                Ok(Message::Text(text)) => self.snapshot = serde_json::from_str(&text).unwrap_or(Value::Null),
                Ok(Message::Close(_)) => return Err("closed the connection".into()),
                Ok(_) => {}
                Err(tungstenite::Error::Io(e)) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => break,
                Err(_) => return Err("connection lost".into()),
            }
        }
        Ok(())
    }

    fn send(&mut self, command: Value) -> Result<(), String> {
        let socket = self.socket.as_mut().ok_or("not connected")?;
        socket.send(Message::Text(command.to_string())).map_err(|_| "connection lost".to_string())
    }

    fn failed(&mut self, error: &str) {
        self.socket = None;
        if !self.offline {
            notify(format!("Aeri: {error}. Requests stay in the queue."));
        }
        self.offline = true;
        self.retry_at = Some(Instant::now() + Duration::from_secs(5));
    }

    fn control(&mut self, action: &str) {
        let result = self.connect().and_then(|_| self.read()).and_then(|_| match action {
            "pause" if self.snapshot["playing"] != true => Ok(()),
            "next" => self.send(json!({ "cmd": "next" })),
            _ => self.send(json!({ "cmd": "toggle" })),
        });
        if let Err(e) = result {
            notify(format!("Aeri: {e}"));
        }
    }

    fn tick(&mut self) {
        if self.retry_at.is_some_and(|t| Instant::now() < t) {
            return;
        }
        let (enabled, interrupt, next) = {
            let s = state::lock();
            let m = &s.settings.music;
            let next = s.music.queue.iter().find(|r| r.approved && r.track.uri.starts_with(PREFIX));
            (m.source == "aeri", m.interrupt, next.map(|r| (r.id, r.user.clone(), r.track.title.clone())))
        };
        if !enabled {
            self.socket = None;
            self.pending = None;
            return;
        }
        if next.is_none() && self.pending.is_none() && self.socket.is_none() {
            return;
        }
        if let Err(e) = self.connect().and_then(|_| self.read()) {
            return self.failed(&e);
        }
        self.offline = false;
        self.retry_at = None;
        if self.snapshot.is_null() {
            return;
        }
        let current = self.snapshot["id"].as_str().map(str::to_string);

        if let Some(p) = &self.pending {
            if current.as_deref() == Some(p.video.as_str()) {
                self.pending = None;
            } else {
                let listed = self.snapshot.pointer("/up_next/0/id").and_then(Value::as_str) == Some(p.video.as_str());
                if p.skip && listed {
                    if let Err(e) = self.send(json!({ "cmd": "next" })) {
                        return self.failed(&e);
                    }
                    if let Some(p) = &mut self.pending {
                        p.skip = false;
                    }
                } else if p.since.elapsed() > Duration::from_secs(if p.skip { 15 } else { 900 }) {
                    self.pending = None;
                }
                return;
            }
        }

        let Some((id, user, query)) = next else { return };
        let found = match (self.search)(&query) {
            Ok(found) => found,
            Err(e) => {
                notify(format!("Music: {e}"));
                self.retry_at = Some(Instant::now() + Duration::from_secs(30));
                return;
            }
        };
        // The streamer may have removed the request while the search ran.
        if !state::lock().music.queue.iter().any(|r| r.id == id) {
            return;
        }
        let Some((video, title)) = found else {
            finish(id, false);
            notify(format!("{user}: \"{query}\" was not found on YouTube"));
            return;
        };
        let requested_is_playing = current.as_ref().is_some_and(|c| self.requested.contains(c)) && self.snapshot["playing"] == true;
        if let Err(e) = self.send(json!({ "cmd": "enqueue", "value": video, "next": true })) {
            return self.failed(&e);
        }
        finish(id, true);
        if current.as_deref() != Some(video.as_str()) {
            self.pending = Some(Pending { video: video.clone(), since: Instant::now(), skip: interrupt && !requested_is_playing });
        }
        self.requested.push_back(video);
        if self.requested.len() > 100 {
            self.requested.pop_front();
        }
        notify(format!("Up next for {user}: {title}"));
    }
}

fn finish(id: u64, played: bool) {
    let mut s = state::lock();
    if played {
        s.music.complete(id);
    } else {
        s.music.remove(id);
    }
    s.publish_music();
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    #[test]
    fn interrupts_normal_songs_but_not_another_request() {
        // Stand-in for Aeri: applies enqueue/next to a tiny queue.
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let (seen_tx, seen) = channel::<String>();
        std::thread::spawn(move || {
            let mut ws = tungstenite::accept(listener.accept().unwrap().0).unwrap();
            let (mut id, mut next) = ("radio".to_string(), String::new());
            let snapshot = |id: &str, next: &str| Message::Text(json!({ "id": id, "playing": true, "up_next": [{ "id": next }] }).to_string());
            let _ = ws.send(snapshot(&id, &next));
            while let Ok(Message::Text(t)) = ws.read() {
                let v: Value = serde_json::from_str(&t).unwrap();
                seen_tx.send(t.clone()).unwrap();
                match v["cmd"].as_str() {
                    Some("enqueue") => next = v["value"].as_str().unwrap().to_string(),
                    Some("next") => id = std::mem::take(&mut next),
                    _ => {}
                }
                let _ = ws.send(snapshot(&id, &next));
            }
        });
        {
            let mut s = state::lock();
            s.settings.music.source = "aeri".into();
            s.settings.music.require_approval = false;
            let cfg = s.settings.music.clone();
            s.music.handle_chat(&cfg, "A", "aa", "!play blue sky", 100);
            s.music.handle_chat(&cfg, "B", "bb", "!play red moon", 100);
            assert!(s.music.advance(&cfg).is_none(), "the local player must not take Aeri requests");
        }
        let mut player = Player::new(port, |q| Ok(Some((q.replace(' ', "-"), q.to_string()))));
        for _ in 0..40 {
            player.tick();
            std::thread::sleep(Duration::from_millis(30));
        }
        let log: Vec<String> = seen.try_iter().map(|t| serde_json::from_str::<Value>(&t).unwrap()).map(|v| format!("{} {}", v["cmd"].as_str().unwrap(), v["value"].as_str().unwrap_or(""))).collect();
        // First request cuts the radio song; the second is queued behind it without a skip.
        assert_eq!(log, ["enqueue blue-sky", "next ", "enqueue red-moon"]);
        assert!(state::lock().music.queue.is_empty());
        assert!(take_notices().iter().any(|n| n.contains("red moon")));
    }

    #[test]
    fn reads_the_search_answer() {
        let v = json!({ "contents": [{ "musicShelfRenderer": { "contents": [{ "musicResponsiveListItemRenderer": {
            "playlistItemData": { "videoId": "abc" },
            "flexColumns": [{ "musicResponsiveListItemFlexColumnRenderer": { "text": { "runs": [{ "text": "Lagu" }] } } }] } }] } }] });
        assert_eq!(first_video(&v), Some(("abc".into(), "Lagu".into())));
        assert_eq!(first_video(&json!({ "contents": [] })), None);
    }
}
