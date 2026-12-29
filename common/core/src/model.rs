use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

/// One TikTok LIVE event, as produced by the engine's chat client.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Event {
    /// chat, gift, follow, share, join, like, system, donation (value in rupiah)
    pub kind: String,
    pub user: String,
    pub handle: String,
    pub text: String,
    pub count: i64,
    pub value: i64,
    pub avatar: String,
    pub test: bool,
}

#[derive(Debug, Clone, Default, Deserialize)]
#[serde(default)]
pub struct Snapshot {
    pub viewer_count: i64,
    pub total_likes: i64,
    pub events: Vec<Event>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct Widget {
    pub id: String,
    #[serde(rename = "type")]
    pub kind: String,
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
    pub z: i32,
    pub visible: bool,
    pub css: String,
    pub settings: BTreeMap<String, serde_json::Value>,
}

impl Default for Widget {
    fn default() -> Self {
        Self { id: String::new(), kind: "chat".into(), x: 0, y: 0, w: 300, h: 100, z: 1, visible: true, css: String::new(), settings: BTreeMap::new() }
    }
}

pub const WIDGET_TYPES: &[&str] = &["chat", "gift", "follow", "likes", "viewers", "player", "queue", "nowplaying", "donation", "goal", "leaderboard", "greeting", "ticker"];

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct Profile {
    pub width: i32,
    pub height: i32,
    /// "default", "minimal", "none", or the name of a saved theme.
    pub theme: String,
    pub global_css: String,
    pub widgets: Vec<Widget>,
}

impl Default for Profile {
    fn default() -> Self {
        let w = |id: &str, x, y, w, h| Widget { id: id.into(), kind: id.into(), x, y, w, h, ..Widget::default() };
        Self {
            width: 1080,
            height: 1920,
            theme: "default".into(),
            global_css: String::new(),
            widgets: vec![
                w("chat", 40, 1100, 620, 600),
                w("gift", 40, 920, 620, 150),
                w("follow", 40, 780, 620, 110),
                w("likes", 40, 40, 260, 80),
                w("viewers", 320, 40, 260, 80),
                w("nowplaying", 40, 1760, 620, 100),
                Widget { visible: false, ..w("queue", 700, 1100, 340, 420) },
                w("player", 700, 1560, 340, 180),
                w("greeting", 40, 340, 620, 120),
                w("donation", 40, 560, 620, 200),
                Widget { visible: false, ..w("goal", 40, 150, 620, 90) },
                Widget { visible: false, ..w("leaderboard", 700, 260, 340, 360) },
            ],
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct OverlayConfig {
    pub active_profile: String,
    pub profiles: BTreeMap<String, Profile>,
    pub themes: BTreeMap<String, String>,
}

impl OverlayConfig {
    /// Puts a running text bar on every layout that has none.
    pub fn add_ticker(&mut self) {
        for profile in self.profiles.values_mut() {
            if profile.widgets.iter().any(|w| w.kind == "ticker" || w.id == "ticker") {
                continue;
            }
            let (w, h) = (profile.width, 70);
            profile.widgets.push(Widget { id: "ticker".into(), kind: "ticker".into(), x: 0, y: 250, w, h, z: 2, ..Widget::default() });
        }
    }

    /// Puts a top likes box on every layout that has none.
    pub fn add_top_likes(&mut self) {
        for profile in self.profiles.values_mut() {
            let shows_likes = |w: &Widget| w.kind == "leaderboard" && w.settings.get("kind").is_some_and(|k| k == "likes");
            if profile.widgets.iter().any(|w| shows_likes(w) || w.id == "toplikes") {
                continue;
            }
            let settings = BTreeMap::from([("kind".to_string(), "likes".into()), ("max_items".to_string(), 3.into())]);
            profile.widgets.push(Widget {
                id: "toplikes".into(),
                kind: "leaderboard".into(),
                x: 700,
                y: 140,
                w: 340,
                h: 220,
                settings,
                ..Widget::default()
            });
        }
    }
}

impl Default for OverlayConfig {
    fn default() -> Self {
        let mut profiles = BTreeMap::new();
        profiles.insert("default".to_string(), Profile::default());
        Self { active_profile: "default".into(), profiles, themes: BTreeMap::new() }
    }
}

impl OverlayConfig {
    /// Rejects configurations that would break rendering or be unbounded.
    pub fn validate(&self) -> Result<(), String> {
        if !self.profiles.contains_key(&self.active_profile) {
            return Err("active_profile does not name an existing profile".into());
        }
        if self.profiles.len() > 50 || self.themes.len() > 100 {
            return Err("Too many profiles or themes".into());
        }
        for (name, p) in &self.profiles {
            if name.is_empty() || name.len() > 64 {
                return Err("Profile names must be 1-64 bytes".into());
            }
            if !(16..=7680).contains(&p.width) || !(16..=7680).contains(&p.height) {
                return Err(format!("Profile {name}: canvas size out of range"));
            }
            let mut ids = std::collections::BTreeSet::new();
            for w in &p.widgets {
                let id_ok = !w.id.is_empty() && w.id.len() <= 64 && w.id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_');
                if !id_ok || !ids.insert(&w.id) {
                    return Err(format!("Profile {name}: invalid or duplicate widget id '{}'", w.id));
                }
                if !WIDGET_TYPES.contains(&w.kind.as_str()) {
                    return Err(format!("Unknown widget type '{}'", w.kind));
                }
                if w.w < 16 || w.h < 16 || w.w > 7680 || w.h > 7680 {
                    return Err(format!("Widget {}: size out of range", w.id));
                }
            }
        }
        Ok(())
    }
}
