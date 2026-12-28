//! Song requests from YouTube. A request is looked up here (no API key, no
//! download) and played by the LinTik Player page, a Browser Source that shows
//! YouTube's own embedded player. This module owns the order of the queue.
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::music::{QUERY, VIDEO};
use crate::{server, state};

static WORKER: Mutex<Option<JoinHandle<()>>> = Mutex::new(None);
static STOP: AtomicBool = AtomicBool::new(false);
static NOTICES: Mutex<Vec<String>> = Mutex::new(Vec::new());
/// When the player page last asked what to play.
static SEEN: Mutex<Option<Instant>> = Mutex::new(None);

pub(crate) fn notify(text: String) {
    server::publish("notice", &json!({ "text": text }));
    let mut n = NOTICES.lock().unwrap_or_else(|e| e.into_inner());
    if n.len() < 50 {
        n.push(text);
    }
}

pub fn take_notices() -> Vec<String> {
    std::mem::take(&mut *NOTICES.lock().unwrap_or_else(|e| e.into_inner()))
}

fn player_open() -> bool {
    SEEN.lock().unwrap_or_else(|e| e.into_inner()).is_some_and(|t| t.elapsed() < Duration::from_secs(5))
}

pub fn start() {
    let mut worker = WORKER.lock().unwrap_or_else(|e| e.into_inner());
    if worker.is_some() {
        return;
    }
    STOP.store(false, Ordering::SeqCst);
    *worker = Some(thread::spawn(|| {
        let mut queue = Queue::default();
        while !STOP.load(Ordering::SeqCst) {
            queue.step(youtube_search, player_open());
            thread::sleep(Duration::from_millis(200));
        }
    }));
}

pub fn stop() {
    STOP.store(true, Ordering::SeqCst);
    if let Some(handle) = WORKER.lock().unwrap_or_else(|e| e.into_inner()).take() {
        let _ = handle.join();
    }
}

type Search = fn(&str) -> Result<Option<(String, String)>, String>;

#[derive(Default)]
struct Queue {
    retry_at: Option<Instant>,
    waiting_since: Option<Instant>,
    warned: bool,
}

impl Queue {
    /// Looks up one new request, then starts the next song if nothing plays.
    fn step(&mut self, search: Search, open: bool) {
        self.resolve(search);
        let mut s = state::lock();
        if s.settings.music.source != "youtube" {
            return;
        }
        if open {
            self.waiting_since = None;
            self.warned = false;
            if s.music.now.is_none() && !s.music.halted {
                let cfg = s.settings.music.clone();
                if s.music.has_next(&cfg) {
                    s.music.advance(&cfg);
                    s.publish_music();
                }
            }
            return;
        }
        let wanted = s.music.now.is_some() || s.music.has_next(&s.settings.music);
        drop(s);
        if !wanted {
            self.waiting_since = None;
        } else if self.waiting_since.get_or_insert_with(Instant::now).elapsed() > Duration::from_secs(8) && !self.warned {
            self.warned = true;
            notify("Music: no player open. On the Music Request page press \"Add player to this scene\".".into());
        }
    }

    fn resolve(&mut self, search: Search) {
        if self.retry_at.is_some_and(|t| Instant::now() < t) {
            return;
        }
        // The lock is not held during the search: chat must keep flowing.
        let next = state::lock().music.queue.iter().find_map(|r| {
            r.track.uri.strip_prefix(QUERY).map(|q| (r.id, r.user.clone(), q.to_string()))
        });
        let Some((id, user, query)) = next else { return };
        let found = search(&query);
        let mut s = state::lock();
        // The request may have been removed or cancelled during the search.
        if !s.music.queue.iter().any(|r| r.id == id) {
            return;
        }
        let problem = match found {
            Err(e) => {
                drop(s);
                notify(format!("Music: {e}"));
                self.retry_at = Some(Instant::now() + Duration::from_secs(30));
                return;
            }
            Ok(Some((video, title))) if valid_video(&video) => {
                (!s.music.resolve(id, &video, &title)).then(|| format!("{user}: {title} is already queued"))
            }
            Ok(_) => {
                s.music.remove(id);
                Some(format!("{user}: \"{query}\" was not found on YouTube"))
            }
        };
        s.publish_music();
        drop(s);
        self.retry_at = None;
        if let Some(text) = problem {
            notify(text);
        }
    }
}

fn valid_video(id: &str) -> bool {
    (6..=20).contains(&id.len()) && id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_')
}

/// What the player page should be doing right now.
pub fn now_playing() -> Value {
    *SEEN.lock().unwrap_or_else(|e| e.into_inner()) = Some(Instant::now());
    let s = state::lock();
    let now = s.music.now.as_ref().filter(|_| s.settings.music.source == "youtube");
    match now.and_then(|r| r.track.uri.strip_prefix(VIDEO).map(|v| (r.id, v))) {
        Some((id, video)) => json!({ "id": id, "video": video, "paused": s.music.paused }),
        None => json!({ "id": null }),
    }
}

/// The player finished song `id`, or could not play it. Late or repeated
/// reports name an older id and change nothing.
pub fn done(id: u64, ok: bool) {
    let mut s = state::lock();
    let Some(current) = s.music.now.as_ref().filter(|r| r.id == id) else { return };
    let title = current.track.title.clone();
    let cfg = s.settings.music.clone();
    s.music.advance(&cfg);
    s.publish_music();
    drop(s);
    if !ok {
        notify(format!("Music: {title} cannot be played here (the owner blocks embedding, or it is unavailable)"));
    }
}

/// Hotkeys and buttons: "toggle", "next" or "pause".
pub fn control(s: &mut state::State, action: &str) {
    let cfg = s.settings.music.clone();
    match action {
        "next" => {
            s.music.advance(&cfg);
        }
        "toggle" if s.music.now.is_none() => {
            s.music.advance(&cfg);
        }
        "toggle" => s.music.paused = !s.music.paused,
        "pause" if s.music.now.is_some() => s.music.paused = true,
        _ => return,
    }
    s.publish_music();
}

/// YouTube Music's "Songs" filter, as sent by its own web page.
const SONGS_ONLY: &str = "EgWKAQIIAWoMEA4QChADEAQQCRAF";

/// First song for a query: (video id, title). Uses the search endpoint of the
/// YouTube Music web page, which needs no API key or sign-in. It is not a
/// public API, so YouTube can change it without notice.
pub(crate) fn youtube_search(query: &str) -> Result<Option<(String, String)>, String> {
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_the_search_answer() {
        let v = json!({ "contents": [{ "musicShelfRenderer": { "contents": [{ "musicResponsiveListItemRenderer": {
            "playlistItemData": { "videoId": "abc" },
            "flexColumns": [{ "musicResponsiveListItemFlexColumnRenderer": { "text": { "runs": [{ "text": "Lagu" }] } } }] } }] } }] });
        assert_eq!(first_video(&v), Some(("abc".into(), "Lagu".into())));
        assert_eq!(first_video(&json!({ "contents": [] })), None);
    }

    fn fake(q: &str) -> Result<Option<(String, String)>, String> {
        Ok(match q {
            "missing" => None,
            "same" | "satu" => Some(("video-00001".into(), "Satu".into())),
            _ => Some((format!("video-{q:0>5}"), q.to_uppercase())),
        })
    }

    #[test]
    fn queue_runs_in_order_without_skipping_or_repeating() {
        let _guard = state::TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let ask = |user: &str, text: &str, at| {
            let mut s = state::lock();
            let cfg = s.settings.music.clone();
            s.music.handle_chat(&cfg, user, user, text, at)
        };
        let playing = || now_playing()["video"].as_str().map(str::to_string);
        {
            let mut s = state::lock();
            *s = Default::default();
            s.settings.music.source = "youtube".into();
            s.settings.music.require_approval = false;
        }
        let mut q = Queue::default();
        for (user, text) in [("a", "!play satu"), ("b", "!play missing"), ("c", "!play same"), ("d", "!play dua"), ("e", "!play tiga")] {
            assert!(ask(user, text, 100).unwrap().contains("requested"), "{text}");
        }
        for _ in 0..6 {
            q.step(fake, false);
        }
        // Not found and duplicate are gone; nothing starts without a player.
        let titles: Vec<String> = state::lock().music.queue.iter().map(|r| r.track.title.clone()).collect();
        assert_eq!(titles, ["Satu", "DUA", "TIGA"]);
        assert!(playing().is_none());

        q.step(fake, true);
        assert_eq!(playing().as_deref(), Some("video-00001"));
        let first = now_playing()["id"].as_u64().unwrap();
        q.step(fake, true);
        assert_eq!(playing().as_deref(), Some("video-00001"), "a second step must not skip");

        done(first, true);
        done(first, true);
        assert_eq!(playing().as_deref(), Some("video-00dua"), "a repeated report must not skip");

        control(&mut state::lock(), "toggle");
        assert_eq!(now_playing()["paused"], true);
        control(&mut state::lock(), "next");
        assert_eq!(playing().as_deref(), Some("video-0tiga"));
        assert_eq!(now_playing()["paused"], false);

        state::lock().music.stop();
        ask("f", "!play empat", 200);
        q.step(fake, true);
        q.step(fake, true);
        assert!(playing().is_none(), "Stop holds until Play");
        control(&mut state::lock(), "toggle");
        assert_eq!(playing().as_deref(), Some("video-empat"));
        done(now_playing()["id"].as_u64().unwrap(), false);
        assert!(playing().is_none());
        assert!(state::lock().music.queue.is_empty());
        take_notices();
    }
}
