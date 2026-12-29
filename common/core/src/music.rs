use serde::{Deserialize, Serialize};
use std::collections::{HashMap, VecDeque};
use std::path::Path;

const AUDIO_EXT: &[&str] = &["mp3", "ogg", "opus", "flac", "wav", "m4a", "aac"];
const HISTORY_MAX: usize = 100;
/// A YouTube request that is still to be looked up, and one that was found.
pub const QUERY: &str = "ytq:";
pub const VIDEO: &str = "yt:";
/// The song another app (Aeri) reports as playing; LinTik does not play it.
pub const MIRROR: &str = "aeri-now:";

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct Track {
    pub title: String,
    /// Local file path or a direct http(s) audio URL added by the streamer.
    pub uri: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Request {
    pub id: u64,
    pub track: Track,
    pub user: String,
    pub handle: String,
    pub approved: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct MusicConfig {
    pub enabled: bool,
    /// "youtube" (played by the LinTik Player page), "aeri" (handed to the
    /// Aeri app) or "library" (local files).
    pub source: String,
    /// Aeri: cut the current song for a request, unless it is itself a request.
    pub interrupt: bool,
    pub request_command: String,
    pub cancel_command: String,
    pub library_dir: String,
    pub require_approval: bool,
    pub cooldown_sec: u64,
    pub per_user_limit: usize,
    pub max_queue: usize,
    pub volume: u32,
    pub monitor: bool,
    pub autoplay_playlist: String,
    pub playlists: std::collections::BTreeMap<String, Vec<Track>>,
    pub blocked_users: Vec<String>,
    /// Placeholders: {user} {title} {reason}
    pub msg_accepted: String,
    pub msg_rejected: String,
}

impl Default for MusicConfig {
    fn default() -> Self {
        Self {
            enabled: true,
            source: "library".into(),
            interrupt: true,
            request_command: "!play".into(),
            cancel_command: "!cancel".into(),
            library_dir: String::new(),
            require_approval: true,
            cooldown_sec: 60,
            per_user_limit: 2,
            max_queue: 20,
            volume: 60,
            monitor: false,
            autoplay_playlist: String::new(),
            playlists: Default::default(),
            blocked_users: Vec::new(),
            msg_accepted: "{user} requested {title}".into(),
            msg_rejected: "{user}: {reason}".into(),
        }
    }
}

#[derive(Debug, Default)]
pub struct Music {
    pub library: Vec<Track>,
    pub queue: Vec<Request>,
    pub now: Option<Request>,
    pub paused: bool,
    /// The streamer pressed Stop: start nothing until Play or Skip.
    pub halted: bool,
    pub history: VecDeque<Request>,
    next_id: u64,
    last_request: HashMap<String, u64>,
    /// Cooldown in force at the last request, for the queue overlay's tag.
    cooldown_sec: u64,
    autoplay_pos: usize,
}

pub fn scan_library(dir: &str) -> Vec<Track> {
    fn walk(dir: &Path, depth: u8, out: &mut Vec<Track>) {
        let Ok(entries) = std::fs::read_dir(dir) else { return };
        for e in entries.flatten() {
            if out.len() >= 5000 { return; }
            let Ok(ft) = e.file_type() else { continue };
            let p = e.path();
            if ft.is_dir() && depth < 4 {
                walk(&p, depth + 1, out);
            } else if ft.is_file() {
                let ext = p.extension().and_then(|x| x.to_str()).unwrap_or("").to_ascii_lowercase();
                if AUDIO_EXT.contains(&ext.as_str()) {
                    let title = p.file_stem().and_then(|x| x.to_str()).unwrap_or("?").to_string();
                    out.push(Track { title, uri: p.to_string_lossy().into_owned() });
                }
            }
        }
    }
    let mut out = Vec::new();
    if !dir.trim().is_empty() {
        walk(Path::new(dir), 0, &mut out);
    }
    out.sort_by(|a, b| a.title.to_lowercase().cmp(&b.title.to_lowercase()));
    out
}

/// Every word of the query must appear in the title; shortest title wins.
pub fn search<'a>(library: &'a [Track], query: &str, limit: usize) -> Vec<&'a Track> {
    let words: Vec<String> = query.to_lowercase().split(|c: char| !c.is_alphanumeric()).filter(|w| !w.is_empty()).map(String::from).collect();
    if words.is_empty() {
        return Vec::new();
    }
    let mut hits: Vec<&Track> = library.iter().filter(|t| {
        let title = t.title.to_lowercase();
        words.iter().all(|w| title.contains(w.as_str()))
    }).collect();
    hits.sort_by_key(|t| t.title.chars().count());
    hits.truncate(limit);
    hits
}

impl Music {
    fn make(&mut self, track: Track, user: &str, handle: &str, approved: bool) -> Request {
        self.next_id += 1;
        Request { id: self.next_id, track, user: user.into(), handle: handle.into(), approved }
    }

    fn notice(template: &str, user: &str, title: &str, reason: &str) -> String {
        template.replace("{user}", user).replace("{title}", title).replace("{reason}", reason)
    }

    /// Handles one chat line. Returns a notification when the line was a command.
    pub fn handle_chat(&mut self, cfg: &MusicConfig, user: &str, handle: &str, text: &str, now: u64) -> Option<String> {
        if !cfg.enabled {
            return None;
        }
        let text = text.trim();
        let (cmd, rest) = text.split_once(char::is_whitespace).unwrap_or((text, ""));
        let key = if handle.is_empty() { user } else { handle }.to_lowercase();

        if !cfg.cancel_command.is_empty() && cmd.eq_ignore_ascii_case(&cfg.cancel_command) {
            let pos = self.queue.iter().rposition(|r| r.handle.to_lowercase() == key)?;
            let r = self.queue.remove(pos);
            return Some(format!("{user} cancelled {}", r.track.title));
        }
        if cfg.request_command.is_empty() || !cmd.eq_ignore_ascii_case(&cfg.request_command) {
            return None;
        }
        match self.request(cfg, user, &key, rest.trim(), now) {
            Ok(title) => Some(Self::notice(&cfg.msg_accepted, user, &title, "")),
            Err(reason) => Some(Self::notice(&cfg.msg_rejected, user, "", &reason)),
        }
    }

    fn request(&mut self, cfg: &MusicConfig, user: &str, key: &str, query: &str, now: u64) -> Result<String, String> {
        if cfg.blocked_users.iter().any(|b| b.trim_start_matches('@').eq_ignore_ascii_case(key)) {
            return Err("requests are disabled for this account".into());
        }
        if query.is_empty() || query.chars().count() > 100 {
            return Err("write a song name after the command".into());
        }
        if let Some(last) = self.last_request.get(key) {
            let wait = (last + cfg.cooldown_sec).saturating_sub(now);
            if wait > 0 {
                return Err(format!("wait {wait}s before requesting again"));
            }
        }
        // Failed searches also start the cooldown, so spam cannot hammer the library.
        if self.last_request.len() > 5000 {
            let keep = cfg.cooldown_sec;
            self.last_request.retain(|_, t| *t + keep > now);
        }
        self.last_request.insert(key.to_string(), now);
        self.cooldown_sec = cfg.cooldown_sec;
        if self.queue.len() >= cfg.max_queue {
            return Err("the queue is full".into());
        }
        if self.queue.iter().filter(|r| r.handle == key).count() >= cfg.per_user_limit {
            return Err("you reached your request limit".into());
        }
        // YouTube requests are looked up later, off the chat thread.
        let track = if cfg.source == "youtube" {
            Track { title: query.to_string(), uri: format!("{QUERY}{}", query.to_lowercase()) }
        } else if cfg.source == "aeri" {
            Track { title: query.to_string(), uri: format!("{}{}", crate::aeri::PREFIX, query.to_lowercase()) }
        } else {
            search(&self.library, query, 1).first().map(|t| (*t).clone()).ok_or("song not found in the local folder")?
        };
        if self.queue.iter().any(|r| r.track.uri == track.uri) || self.now.as_ref().is_some_and(|r| r.track.uri == track.uri) {
            return Err("that song is already queued".into());
        }
        let title = track.title.clone();
        let req = self.make(track, user, key, !cfg.require_approval);
        self.queue.push(req);
        Ok(title)
    }

    /// Streamer-added track: already approved, not subject to viewer limits.
    pub fn add(&mut self, track: Track) {
        let req = self.make(track, "Streamer", "", true);
        self.queue.push(req);
    }

    pub fn approve(&mut self, id: u64) {
        if let Some(r) = self.queue.iter_mut().find(|r| r.id == id) {
            r.approved = true;
        }
    }

    pub fn remove(&mut self, id: u64) {
        self.queue.retain(|r| r.id != id);
    }

    /// Gives a looked-up request its video. A song that is already waiting or
    /// playing is dropped instead, and `false` returned.
    pub fn resolve(&mut self, id: u64, video: &str, title: &str) -> bool {
        let uri = format!("{VIDEO}{video}");
        let duplicate = self.queue.iter().any(|r| r.id != id && r.track.uri == uri)
            || self.now.as_ref().is_some_and(|r| r.track.uri == uri);
        if duplicate {
            self.remove(id);
        } else if let Some(r) = self.queue.iter_mut().find(|r| r.id == id) {
            r.track = Track { title: title.into(), uri };
        }
        !duplicate
    }

    pub fn move_by(&mut self, id: u64, delta: i32) {
        if let Some(i) = self.queue.iter().position(|r| r.id == id) {
            let j = (i as i64 + delta as i64).clamp(0, self.queue.len() as i64 - 1) as usize;
            let r = self.queue.remove(i);
            self.queue.insert(j, r);
        }
    }

    /// Moves a request that another player took over into the history.
    pub fn complete(&mut self, id: u64) {
        if let Some(i) = self.queue.iter().position(|r| r.id == id) {
            let done = self.queue.remove(i);
            self.history.push_front(done);
            self.history.truncate(HISTORY_MAX);
        }
    }

    /// Shows what another app is playing as "now playing", or clears it with
    /// `None`. Returns whether the view changed.
    pub fn mirror(&mut self, song: Option<(&str, &str, &str)>, paused: bool) -> bool {
        let shown = self.now.as_ref().and_then(|r| r.track.uri.strip_prefix(MIRROR));
        let Some((video, title, user)) = song else {
            if shown.is_none() {
                return false;
            }
            self.now = None;
            self.paused = false;
            return true;
        };
        let same = shown == Some(video) && self.now.as_ref().is_some_and(|r| r.track.title == title && r.user == user);
        if same && self.paused == paused {
            return false;
        }
        if !same {
            let track = Track { title: title.into(), uri: format!("{MIRROR}{video}") };
            self.now = Some(self.make(track, user, "", true));
        }
        self.paused = paused;
        true
    }

    /// Whether LinTik itself can play this entry now.
    fn playable(cfg: &MusicConfig, uri: &str) -> bool {
        match cfg.source.as_str() {
            "youtube" => uri.starts_with(VIDEO),
            "aeri" => false,
            _ => ![VIDEO, QUERY, crate::aeri::PREFIX].iter().any(|p| uri.starts_with(p)),
        }
    }

    pub fn has_next(&self, cfg: &MusicConfig) -> bool {
        self.queue.iter().any(|r| r.approved && Self::playable(cfg, &r.track.uri))
    }

    /// Ends the current track (finished or skipped) and starts the next approved one.
    pub fn advance(&mut self, cfg: &MusicConfig) -> Option<Request> {
        if let Some(done) = self.now.take() {
            self.history.push_front(done);
            self.history.truncate(HISTORY_MAX);
        }
        self.paused = false;
        self.halted = false;
        if let Some(i) = self.queue.iter().position(|r| r.approved && Self::playable(cfg, &r.track.uri)) {
            self.now = Some(self.queue.remove(i));
        } else if let Some(list) = cfg.playlists.get(&cfg.autoplay_playlist).filter(|l| l.iter().any(|t| Self::playable(cfg, &t.uri))) {
            let mut track = list[self.autoplay_pos % list.len()].clone();
            self.autoplay_pos = self.autoplay_pos.wrapping_add(1);
            while !Self::playable(cfg, &track.uri) {
                track = list[self.autoplay_pos % list.len()].clone();
                self.autoplay_pos = self.autoplay_pos.wrapping_add(1);
            }
            self.now = Some(self.make(track, "Playlist", "", true));
        }
        self.now.clone()
    }

    pub fn stop(&mut self) {
        if let Some(done) = self.now.take() {
            self.history.push_front(done);
            self.history.truncate(HISTORY_MAX);
        }
        self.paused = false;
        self.halted = true;
    }

    /// Changes whenever the queue or the current song does.
    pub fn view_key(&self) -> String {
        let queue: Vec<_> = self.queue.iter().map(|r| (r.id, &r.track.title, r.approved)).collect();
        serde_json::json!([self.now.as_ref().map(|r| r.id), self.paused, queue]).to_string()
    }

    /// Full view for the streamer UI (includes file paths).
    pub fn view(&self) -> serde_json::Value {
        serde_json::json!({ "now": self.now, "queue": self.queue, "paused": self.paused,
            "history": self.history, "library_size": self.library.len() })
    }

    /// Viewer-safe view: titles and names only, never file paths or unapproved requests.
    pub fn public_view(&self) -> serde_json::Value {
        // `cooldown_until` (epoch seconds) says when this viewer may request again.
        let item = |r: &Request| serde_json::json!({ "title": r.track.title, "user": r.user,
            "cooldown_until": self.last_request.get(&r.handle).map_or(0, |t| t + self.cooldown_sec) });
        // The video id lets the overlay show the song's cover.
        let now = self.now.as_ref().map(|r| {
            let mut now = item(r);
            if let Some(video) = r.track.uri.strip_prefix(VIDEO).or_else(|| r.track.uri.strip_prefix(MIRROR)) {
                now["video"] = video.into();
            }
            now
        });
        serde_json::json!({ "now": now, "paused": self.paused,
            "queue": self.queue.iter().filter(|r| r.approved).map(item).collect::<Vec<_>>(),
            "done": self.history.iter().take(10).map(item).collect::<Vec<_>>() })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn music() -> Music {
        let t = |n: &str| Track { title: n.into(), uri: format!("/m/{n}.mp3") };
        Music { library: vec![t("Blue Sky"), t("Blue Sky Remix"), t("Red Moon")], ..Default::default() }
    }

    #[test]
    fn request_approval_playback_and_history() {
        let mut m = music();
        let cfg = MusicConfig::default();
        assert!(m.handle_chat(&cfg, "A", "a", "hello", 0).is_none());
        assert_eq!(m.handle_chat(&cfg, "A", "a", "!PLAY blue sky", 100).unwrap(), "A requested Blue Sky");
        assert!(m.advance(&cfg).is_none(), "unapproved must not play");
        assert!(m.public_view()["queue"].as_array().unwrap().is_empty());
        let id = m.queue[0].id;
        m.approve(id);
        assert_eq!(m.advance(&cfg).unwrap().track.title, "Blue Sky");
        assert!(!m.public_view().to_string().contains("/m/"));
        assert!(m.advance(&cfg).is_none());
        assert_eq!(m.history.len(), 1);
        let done = &m.public_view()["done"][0];
        assert_eq!((done["title"].as_str(), done["cooldown_until"].as_u64()), (Some("Blue Sky"), Some(100 + cfg.cooldown_sec)));
    }

    #[test]
    fn limits_cooldown_capacity_duplicates_and_blocks() {
        let mut m = music();
        let mut cfg = MusicConfig { max_queue: 2, per_user_limit: 1, cooldown_sec: 30, ..Default::default() };
        m.handle_chat(&cfg, "A", "a", "!play red", 100);
        assert!(m.handle_chat(&cfg, "A", "a", "!play blue", 110).unwrap().contains("wait 20s"));
        assert!(m.handle_chat(&cfg, "A", "a", "!play blue", 200).unwrap().contains("limit"));
        assert!(m.handle_chat(&cfg, "B", "b", "!play red", 200).unwrap().contains("already"));
        assert!(m.handle_chat(&cfg, "C", "c", "!play nothing", 200).unwrap().contains("not found"));
        m.handle_chat(&cfg, "D", "d", "!play blue", 200);
        assert!(m.handle_chat(&cfg, "E", "e", "!play remix", 200).unwrap().contains("full"));
        cfg.blocked_users = vec!["@F".into()];
        assert!(m.handle_chat(&cfg, "F", "f", "!play blue", 200).unwrap().contains("disabled"));
        assert!(m.handle_chat(&cfg, "D", "d", "!cancel", 201).unwrap().contains("cancelled"));
        assert_eq!(m.queue.len(), 1);
    }

    #[test]
    fn autoplay_playlist_and_scan() {
        let mut m = Music::default();
        let mut cfg = MusicConfig { autoplay_playlist: "x".into(), ..Default::default() };
        cfg.playlists.insert("x".into(), vec![Track { title: "one".into(), uri: "u1".into() }]);
        assert_eq!(m.advance(&cfg).unwrap().track.title, "one");
        let dir = std::env::temp_dir().join(format!("lintik_scan_{}", std::process::id()));
        std::fs::create_dir_all(dir.join("sub")).unwrap();
        std::fs::write(dir.join("sub/Song.MP3"), b"x").unwrap();
        std::fs::write(dir.join("note.txt"), b"x").unwrap();
        let lib = scan_library(dir.to_str().unwrap());
        assert_eq!(lib.len(), 1);
        let _ = std::fs::remove_dir_all(dir);
    }
}
