use crate::model::Event;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;

pub const TRIGGERS: &[&str] = &["chat", "gift", "donation", "follow", "share", "like_milestone", "viewers_reach",
    "stream_started", "stream_stopped", "record_started", "record_stopped"];
pub const ACTIONS: &[&str] = &["switch_scene", "show_source", "hide_source", "toggle_source",
    "set_volume", "mute", "unmute", "restart_media", "play_sound"];

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Rule {
    pub name: String,
    pub enabled: bool,
    pub trigger: String,
    /// chat: text contains; gift: gift name contains. Empty matches all.
    #[serde(rename = "match")]
    pub matches: String,
    /// gift: minimum coins; like_milestone: every N likes; viewers_reach: N.
    pub threshold: i64,
    pub cooldown_sec: u64,
    pub action: String,
    /// Scene name, source name or sound file path.
    pub target: String,
    /// set_volume: percent.
    pub value: i64,
    /// Undo show/hide/scene/mute after this many seconds; 0 keeps it.
    pub revert_sec: u64,
}

#[derive(Debug, Clone, Serialize, PartialEq, Eq)]
pub struct Action {
    pub rule: String,
    pub action: String,
    pub target: String,
    pub value: i64,
    pub revert_sec: u64,
}

#[derive(Debug, Default)]
pub struct Engine {
    last_fired: HashMap<usize, u64>,
    likes: i64,
    viewers: i64,
}

impl Engine {
    pub fn reset(&mut self) {
        *self = Engine::default();
    }

    fn fire(&mut self, i: usize, r: &Rule, now: u64, out: &mut Vec<Action>) {
        if r.cooldown_sec > 0 && self.last_fired.get(&i).is_some_and(|t| now < t + r.cooldown_sec) {
            return;
        }
        self.last_fired.insert(i, now);
        out.push(Action { rule: r.name.clone(), action: r.action.clone(), target: r.target.clone(), value: r.value, revert_sec: r.revert_sec });
    }

    fn active<'a>(rules: &'a [Rule], trigger: &'a str) -> impl Iterator<Item = (usize, &'a Rule)> {
        rules.iter().enumerate().filter(move |(_, r)| r.enabled && r.trigger == trigger)
    }

    pub fn on_event(&mut self, rules: &[Rule], ev: &Event, now: u64) -> Vec<Action> {
        let mut out = Vec::new();
        for (i, r) in Self::active(rules, &ev.kind) {
            let text_ok = r.matches.is_empty() || ev.text.to_lowercase().contains(&r.matches.to_lowercase());
            let ok = match ev.kind.as_str() {
                "chat" => text_ok,
                "gift" | "donation" => text_ok && ev.value >= r.threshold,
                "follow" | "share" => true,
                _ => false,
            };
            if ok {
                self.fire(i, r, now, &mut out);
            }
        }
        out
    }

    pub fn on_totals(&mut self, rules: &[Rule], likes: i64, viewers: i64, now: u64) -> Vec<Action> {
        let mut out = Vec::new();
        let (old_likes, old_viewers) = (self.likes, self.viewers);
        self.likes = self.likes.max(likes);
        self.viewers = viewers;
        // The first reading is the room's existing total, not a milestone reached now.
        if old_likes > 0 {
            for (i, r) in Self::active(rules, "like_milestone") {
                if r.threshold > 0 && self.likes / r.threshold > old_likes / r.threshold {
                    self.fire(i, r, now, &mut out);
                }
            }
        }
        for (i, r) in Self::active(rules, "viewers_reach") {
            if r.threshold > 0 && old_viewers < r.threshold && viewers >= r.threshold {
                self.fire(i, r, now, &mut out);
            }
        }
        out
    }

    pub fn on_output(&mut self, rules: &[Rule], trigger: &str, now: u64) -> Vec<Action> {
        let mut out = Vec::new();
        for (i, r) in Self::active(rules, trigger) {
            self.fire(i, r, now, &mut out);
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn matches_threshold_cooldown_and_milestones() {
        let rule = |trigger: &str, threshold| Rule { enabled: true, trigger: trigger.into(), threshold, action: "mute".into(), cooldown_sec: 10, ..Default::default() };
        let rules = vec![rule("gift", 100), rule("like_milestone", 1000), rule("viewers_reach", 50)];
        let mut e = Engine::default();
        let gift = |v| Event { kind: "gift".into(), value: v, ..Default::default() };
        assert!(e.on_event(&rules, &gift(99), 100).is_empty());
        assert_eq!(e.on_event(&rules, &gift(100), 100).len(), 1);
        assert!(e.on_event(&rules, &gift(500), 105).is_empty(), "cooldown");
        assert_eq!(e.on_event(&rules, &gift(500), 110).len(), 1);
        assert!(e.on_totals(&rules, 5500, 10, 200).is_empty(), "first reading");
        assert_eq!(e.on_totals(&rules, 6000, 50, 201).len(), 2);
        assert!(e.on_totals(&rules, 6100, 60, 300).is_empty());
    }
}
