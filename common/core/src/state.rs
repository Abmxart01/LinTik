//! Persistent LinTik settings plus runtime state, and the JSON command dispatcher.
use crate::donate::{self, DonationConfig, Session};
use crate::model::{Event, OverlayConfig, Snapshot};
use crate::music::{self, Music, MusicConfig, Track};
use crate::rules::{self, Action, Rule};
use crate::{css, server};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard, OnceLock};
use std::time::{SystemTime, UNIX_EPOCH};

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    pub overlay: OverlayConfig,
    pub music: MusicConfig,
    pub rules: Vec<Rule>,
    pub donation: DonationConfig,
    /// Owned by the UI (private HUD, chat dock). Never served over HTTP.
    pub ui: Value,
    /// Set once the top likes box has been offered, so deleting it sticks.
    pub toplikes_added: bool,
    /// The same, for the running text bar.
    pub ticker_added: bool,
    pub port: u16,
    pub token: String,
}

#[derive(Default)]
pub struct State {
    pub settings: Settings,
    pub path: PathBuf,
    pub music: Music,
    pub rules: rules::Engine,
    pub viewers: i64,
    pub likes: i64,
    pub session: Session,
}

pub fn lock() -> MutexGuard<'static, State> {
    static STATE: OnceLock<Mutex<State>> = OnceLock::new();
    STATE.get_or_init(Default::default).lock().unwrap_or_else(|e| e.into_inner())
}

pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

pub(crate) fn random_token() -> String {
    use rand::Rng;
    let mut r = rand::thread_rng();
    (0..32).map(|_| format!("{:x}", r.gen_range(0..16u8))).collect()
}

/// Atomic write with a `.bak` of the previous good file, for crash recovery.
pub fn save_file(path: &Path, settings: &Settings) -> Result<(), String> {
    use std::io::Write;
    let text = serde_json::to_string_pretty(settings).map_err(|e| e.to_string())?;
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    }
    let tmp = path.with_extension("json.tmp");
    let mut opts = std::fs::OpenOptions::new();
    opts.write(true).create(true).truncate(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        opts.mode(0o600);
    }
    let mut f = opts.open(&tmp).map_err(|e| e.to_string())?;
    f.write_all(text.as_bytes()).and_then(|_| f.sync_all()).map_err(|e| e.to_string())?;
    drop(f);
    if path.exists() {
        let _ = std::fs::copy(path, path.with_extension("json.bak"));
    }
    std::fs::rename(&tmp, path).map_err(|e| e.to_string())
}

pub fn load_file(path: &Path) -> Settings {
    let read = |p: &Path| std::fs::read_to_string(p).ok().and_then(|t| serde_json::from_str::<Settings>(&t).ok())
        .filter(|s| s.overlay.validate().is_ok());
    let mut s = match read(path) {
        Some(s) => s,
        None => {
            if path.exists() {
                let _ = std::fs::copy(path, path.with_extension("json.corrupt"));
            }
            read(&path.with_extension("json.bak")).unwrap_or_default()
        }
    };
    if s.token.len() < 16 {
        s.token = random_token();
    }
    if s.donation.secret.len() < 16 {
        s.donation.secret = random_token();
    }
    if !s.toplikes_added {
        s.overlay.add_top_likes();
        s.toplikes_added = true;
    }
    if !s.ticker_added {
        s.overlay.add_ticker();
        s.ticker_added = true;
    }
    // Without a music folder every request would answer "song not found".
    if s.music.source == "library" && s.music.library_dir.trim().is_empty() {
        s.music.source = "youtube".into();
    }
    if s.port == 0 {
        s.port = 4747;
    }
    s
}

impl State {
    pub fn save(&self) -> Result<(), String> {
        if self.path.as_os_str().is_empty() {
            return Ok(());
        }
        save_file(&self.path, &self.settings)
    }

    pub fn publish_music(&self) {
        server::publish("music", &self.music.public_view());
    }

    pub fn ingest(&mut self, snap: Snapshot, at: u64) -> Value {
        let mut actions: Vec<Action> = Vec::new();
        let mut notices = Vec::new();
        let queue_before = self.music.queue.len();
        for ev in &snap.events {
            server::publish("live", &json!(ev));
            actions.extend(self.rules.on_event(&self.settings.rules, ev, at));
            if !ev.test {
                self.session.record(ev);
            }
            if ev.kind == "chat" {
                if let Some(n) = self.music.handle_chat(&self.settings.music, &ev.user, &ev.handle, &ev.text, at) {
                    server::publish("notice", &json!({ "text": n }));
                    notices.push(n);
                }
            }
        }
        // Test events must not move real counters.
        if !snap.events.iter().any(|e| e.test) {
            if snap.viewer_count != self.viewers || snap.total_likes != self.likes {
                self.viewers = snap.viewer_count;
                self.likes = snap.total_likes;
                server::publish("stats", &json!({ "viewers": self.viewers, "likes": self.likes }));
            }
            actions.extend(self.rules.on_totals(&self.settings.rules, snap.total_likes, snap.viewer_count, at));
        }
        if snap.events.iter().any(|e| !e.test && matches!(e.kind.as_str(), "gift" | "follow" | "donation" | "like")) {
            self.publish_session();
        }
        if queue_before != self.music.queue.len() {
            self.publish_music();
        }
        json!({ "actions": actions, "notices": notices })
    }

    pub fn publish_session(&self) {
        server::publish("session", &self.session.view());
    }

    pub fn reset_session(&mut self) {
        self.rules.reset();
        self.viewers = 0;
        self.likes = 0;
        server::publish("reset", &json!({}));
    }

    pub fn set_overlay(&mut self, value: Value) -> Result<(), String> {
        let cfg: OverlayConfig = serde_json::from_value(value).map_err(|e| format!("Invalid overlay configuration: {e}"))?;
        cfg.validate()?;
        self.settings.overlay = cfg;
        self.save()?;
        server::publish("config", &json!({}));
        Ok(())
    }
}

fn arg_str<'a>(c: &'a Value, k: &str) -> &'a str {
    c.get(k).and_then(Value::as_str).unwrap_or("")
}

fn arg_id(c: &Value) -> u64 {
    c.get("id").and_then(Value::as_u64).unwrap_or(0)
}

/// Every host/UI operation goes through here as `{"cmd": "...", ...}`.
pub fn dispatch(c: Value) -> Result<Value, String> {
    let cmd = arg_str(&c, "cmd").to_string();
    // Slow work (disk scan, server start/stop) runs without holding the state lock.
    match cmd.as_str() {
        "init" => {
            let path = PathBuf::from(arg_str(&c, "path"));
            let settings = load_file(&path);
            let library = music::scan_library(&settings.music.library_dir);
            let mut s = lock();
            *s = State { settings, path, ..Default::default() };
            s.music.library = library;
            s.save()?;
            return Ok(Value::Null);
        }
        "server_start" => {
            crate::player::start();
            crate::lyrics::start();
            crate::aeri::start();
            let donation = lock().settings.donation.clone();
            // A busy webhook port must not stop the overlay server.
            let _ = donate::apply(&donation);
            crate::listen::apply(&donation);
            let port = lock().settings.port;
            let actual = server::start(port)?;
            return Ok(json!({ "port": actual }));
        }
        "server_stop" => {
            crate::player::stop();
            crate::lyrics::stop();
            crate::aeri::stop();
            crate::listen::stop();
            donate::stop();
            server::stop();
            return Ok(Value::Null);
        }
        "rescan" => {
            let dir = lock().settings.music.library_dir.clone();
            let lib = music::scan_library(&dir);
            let n = lib.len();
            lock().music.library = lib;
            return Ok(json!({ "count": n }));
        }
        _ => {}
    }
    let mut s = lock();
    let at = now();
    let out = match cmd.as_str() {
        "ingest" => {
            let snap: Snapshot = serde_json::from_value(c.get("snapshot").cloned().unwrap_or_default()).map_err(|e| e.to_string())?;
            s.ingest(snap, at)
        }
        "test_event" => {
            let mut ev: Event = serde_json::from_value(c.get("event").cloned().unwrap_or_default()).map_err(|e| e.to_string())?;
            ev.test = true;
            let mut out = s.ingest(Snapshot { events: vec![ev.clone()], ..Default::default() }, at);
            out["event"] = json!(ev);
            out
        }
        "output" => {
            let rules = s.settings.rules.clone();
            json!({ "actions": s.rules.on_output(&rules, arg_str(&c, "trigger"), at) })
        }
        "reset_session" => {
            s.reset_session();
            Value::Null
        }
        "get_settings" => {
            let mut v = json!(s.settings);
            if let Some(o) = v.as_object_mut() {
                o.remove("token");
            }
            v
        }
        "set_music" => {
            let cfg: MusicConfig = serde_json::from_value(c.get("value").cloned().unwrap_or_default()).map_err(|e| e.to_string())?;
            s.settings.music = cfg;
            s.save()?;
            Value::Null
        }
        "set_rules" => {
            let list: Vec<Rule> = serde_json::from_value(c.get("value").cloned().unwrap_or_default()).map_err(|e| e.to_string())?;
            for r in &list {
                if !rules::TRIGGERS.contains(&r.trigger.as_str()) || !rules::ACTIONS.contains(&r.action.as_str()) {
                    return Err(format!("Rule '{}' has an unknown trigger or action", r.name));
                }
            }
            s.settings.rules = list;
            s.rules.reset();
            s.save()?;
            Value::Null
        }
        "set_ui" => {
            s.settings.ui = c.get("value").cloned().unwrap_or_default();
            s.save()?;
            Value::Null
        }
        "set_port" => {
            let p = c.get("port").and_then(Value::as_u64).unwrap_or(0);
            if !(1024..=65535).contains(&p) {
                return Err("Port must be between 1024 and 65535".into());
            }
            s.settings.port = p as u16;
            s.save()?;
            Value::Null
        }
        "set_overlay" => {
            s.set_overlay(c.get("value").cloned().unwrap_or_default())?;
            Value::Null
        }
        "urls" => {
            let base = format!("http://127.0.0.1:{}", server::port());
            json!({ "player": format!("{base}/player"), "overlay": format!("{base}/overlay"), "editor": format!("{base}/editor#{}", s.settings.token), "running": server::port() != 0 })
        }
        "validate_css" => json!(css::validate(arg_str(&c, "css"))),
        "music_view" => s.music.view(),
        "poll" => json!({ "music_state": s.music.view_key(), "notices": crate::player::take_notices(), "inbox": donate::take_inbox(), "donation_status": crate::listen::status() }),
        "player_control" => {
            let action = arg_str(&c, "action");
            let handled = match s.settings.music.source.as_str() {
                "youtube" => {
                    crate::player::control(&mut s, action);
                    true
                }
                "aeri" => {
                    crate::aeri::control(action);
                    true
                }
                _ => false,
            };
            json!({ "handled": handled })
        }
        "connect_donations" => {
            // Both inputs are checked before either is saved.
            let saweria = crate::listen::saweria_key(arg_str(&c, "saweria"))?;
            let trakteer = crate::listen::trakteer_channel(arg_str(&c, "trakteer"))?;
            s.settings.donation.saweria = saweria;
            s.settings.donation.trakteer = trakteer;
            s.save()?;
            let cfg = s.settings.donation.clone();
            // The listener threads take the state lock, so release it before joining.
            drop(s);
            crate::listen::apply(&cfg);
            return Ok(Value::Null);
        }
        "set_donation" => {
            let port = c.get("port").and_then(Value::as_u64).unwrap_or(0);
            if !(1024..=65535).contains(&port) || port as u16 == s.settings.port {
                return Err("Donation port must be 1024-65535 and differ from the overlay port".into());
            }
            s.settings.donation.enabled = c.get("enabled").and_then(Value::as_bool).unwrap_or(false);
            s.settings.donation.port = port as u16;
            if c.get("new_secret").and_then(Value::as_bool).unwrap_or(false) {
                s.settings.donation.secret = random_token();
            }
            s.save()?;
            let cfg = s.settings.donation.clone();
            // The listener thread takes the state lock, so release it before joining.
            drop(s);
            donate::apply(&cfg)?;
            return Ok(Value::Null);
        }
        "reset_totals" => {
            s.session = Session::default();
            s.publish_session();
            Value::Null
        }
        "music_search" => json!(music::search(&s.music.library, arg_str(&c, "query"), 30)),
        "music_add" => {
            let track: Track = serde_json::from_value(c.get("track").cloned().unwrap_or_default()).map_err(|e| e.to_string())?;
            s.music.add(track);
            s.publish_music();
            Value::Null
        }
        "music_approve" => { s.music.approve(arg_id(&c)); s.publish_music(); Value::Null }
        "music_remove" => { s.music.remove(arg_id(&c)); s.publish_music(); Value::Null }
        "music_move" => {
            let d = c.get("delta").and_then(Value::as_i64).unwrap_or(0) as i32;
            s.music.move_by(arg_id(&c), d);
            s.publish_music();
            Value::Null
        }
        // With YouTube or Aeri the engine itself decides what starts next.
        "music_advance" if s.settings.music.source != "library" => Value::Null,
        "music_advance" => {
            let cfg = s.settings.music.clone();
            let next = s.music.advance(&cfg);
            s.publish_music();
            json!(next)
        }
        "music_paused" => {
            s.music.paused = c.get("paused").and_then(Value::as_bool).unwrap_or(false);
            s.publish_music();
            Value::Null
        }
        "music_stop" => {
            if s.settings.music.source == "aeri" {
                crate::aeri::control("pause");
            }
            s.music.stop();
            s.publish_music();
            Value::Null
        }
        _ => return Err(format!("Unknown command '{cmd}'")),
    };
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn settings_persist_and_recover_from_corruption() {
        let dir = std::env::temp_dir().join(format!("lintik_state_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join("lintik.json");
        let mut s = load_file(&path);
        s.overlay.profiles.get_mut("default").unwrap().global_css = ".a{color:red}".into();
        save_file(&path, &s).unwrap();
        save_file(&path, &s).unwrap();
        assert_eq!(load_file(&path).overlay.profiles["default"].global_css, ".a{color:red}");
        assert_eq!(load_file(&path).token, s.token);
        std::fs::write(&path, "{broken").unwrap();
        assert_eq!(load_file(&path).token, s.token, "restored from .bak");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn ingest_drives_music_and_rules_and_rejects_bad_overlay() {
        let mut s = State::default();
        s.settings.music.require_approval = false;
        s.music.library = vec![Track { title: "Song".into(), uri: "/x.mp3".into() }];
        s.settings.rules = vec![Rule { enabled: true, trigger: "follow".into(), action: "mute".into(), target: "Mic".into(), ..Default::default() }];
        let ev = |kind: &str, text: &str| Event { kind: kind.into(), text: text.into(), user: "u".into(), ..Default::default() };
        let out = s.ingest(Snapshot { events: vec![ev("chat", "!play song"), ev("follow", "")], ..Default::default() }, 1000);
        assert_eq!(out["actions"].as_array().unwrap().len(), 1);
        assert_eq!(s.music.queue.len(), 1);
        assert!(s.set_overlay(json!({ "active_profile": "nope", "profiles": {} })).is_err());
    }
}

/// Tests that use the global state take this so they do not disturb each other.
#[cfg(test)]
pub static TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

#[cfg(test)]
mod load_tests {
    #[test]
    fn top_likes_box_is_added_once() {
        let dir = std::env::temp_dir().join(format!("lintik-likes-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("lintik.json");
        let boxes = |s: &super::Settings| s.overlay.profiles["default"].widgets.iter().filter(|w| w.id == "toplikes").count();
        let mut first = super::load_file(&path);
        assert_eq!(boxes(&first), 1);
        assert_eq!(first.overlay.profiles["default"].widgets.iter().filter(|w| w.kind == "ticker" && w.visible).count(), 1);
        assert!(first.overlay.validate().is_ok());
        // Removed by the streamer: it must stay removed.
        first.overlay.profiles.get_mut("default").unwrap().widgets.retain(|w| w.id != "toplikes");
        std::fs::write(&path, serde_json::to_string(&first).unwrap()).unwrap();
        assert_eq!(boxes(&super::load_file(&path)), 0);
        std::fs::remove_dir_all(dir).ok();
    }

    use super::*;

    #[test]
    fn requests_go_to_youtube_unless_a_music_folder_is_set() {
        let dir = std::env::temp_dir().join(format!("lintik-load-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("lintik.json");
        assert_eq!(load_file(&path).music.source, "youtube");
        std::fs::write(&path, r#"{"music":{"library_dir":"/music"}}"#).unwrap();
        assert_eq!(load_file(&path).music.source, "library");
        std::fs::remove_dir_all(dir).unwrap();
    }
}
