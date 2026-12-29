//! Lyrics for the song that is playing, shown one line at a time on the
//! overlay. Time-stamped lyrics come from LRCLIB (lrclib.net), a free community
//! database, so not every song has them.
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::music::{MIRROR, VIDEO};
use crate::{server, state};

static WORKER: Mutex<Option<JoinHandle<()>>> = Mutex::new(None);
static STOP: AtomicBool = AtomicBool::new(false);
/// Where the player last said it was.
static POSITION: Mutex<Option<Position>> = Mutex::new(None);
static LINE: Mutex<String> = Mutex::new(String::new());

#[derive(Clone)]
struct Position {
    video: String,
    at: f64,
    length: f64,
    seen: Instant,
}

/// Called by whatever plays the song: seconds played and total seconds.
pub fn position(video: &str, at: f64, length: f64) {
    let mut p = POSITION.lock().unwrap_or_else(|e| e.into_inner());
    // A repeated value is the same report, so the clock keeps running from it.
    if p.as_ref().is_some_and(|p| p.video == video && p.at == at && p.length == length) {
        return;
    }
    *p = Some(Position { video: video.into(), at, length, seen: Instant::now() });
}

/// The line on screen, for an overlay that has just connected.
pub fn line() -> String {
    LINE.lock().unwrap_or_else(|e| e.into_inner()).clone()
}

fn show(text: &str) {
    let mut line = LINE.lock().unwrap_or_else(|e| e.into_inner());
    if *line != text {
        *line = text.to_string();
        server::publish("lyric", &json!({ "text": text }));
    }
}

pub fn start() {
    let mut worker = WORKER.lock().unwrap_or_else(|e| e.into_inner());
    if worker.is_some() {
        return;
    }
    STOP.store(false, Ordering::SeqCst);
    *worker = Some(thread::spawn(|| {
        let mut song = String::new();
        let mut lines: Option<Vec<(f64, String)>> = None;
        while !STOP.load(Ordering::SeqCst) {
            thread::sleep(Duration::from_millis(200));
            let now = {
                let s = state::lock();
                s.music.now.as_ref().and_then(|r| {
                    let uri = &r.track.uri;
                    let video = uri.strip_prefix(VIDEO).or_else(|| uri.strip_prefix(MIRROR))?;
                    Some((video.to_string(), r.track.title.clone(), s.music.paused))
                })
            };
            let Some((video, title, paused)) = now else {
                song.clear();
                lines = None;
                show("");
                continue;
            };
            if video != song {
                song = video.clone();
                lines = None;
                show("");
            }
            let position = POSITION.lock().unwrap_or_else(|e| e.into_inner()).clone();
            let Some(p) = position.filter(|p| p.video == video && p.length > 0.0) else { continue };
            // Looked up once per song, when its length is known to match against.
            if lines.is_none() {
                lines = Some(fetch(&title, p.length).unwrap_or_default());
            }
            // Players report about once a second; never run far ahead of them.
            let ahead = if paused { 0.0 } else { p.seen.elapsed().as_secs_f64().min(1.5) };
            show(line_at(lines.as_deref().unwrap_or_default(), p.at + ahead));
        }
    }));
}

pub fn stop() {
    STOP.store(true, Ordering::SeqCst);
    if let Some(handle) = WORKER.lock().unwrap_or_else(|e| e.into_inner()).take() {
        let _ = handle.join();
    }
}

fn fetch(title: &str, length: f64) -> Option<Vec<(f64, String)>> {
    let client = reqwest::blocking::Client::builder()
        .timeout(Duration::from_secs(8))
        .user_agent("LinTik (https://github.com/Abmxart01/LinTik)")
        .build()
        .ok()?;
    let response = client.get("https://lrclib.net/api/search").query(&[("q", plain(title))]).send().ok()?;
    let found: Value = response.json().ok()?;
    pick(&found, title, length)
}

/// The title without bracketed additions such as "(Official Video)".
fn plain(title: &str) -> String {
    let mut depth = 0u32;
    let kept: String = title
        .chars()
        .filter(|&c| match c {
            '(' | '[' | '（' | '《' => {
                depth += 1;
                false
            }
            ')' | ']' | '）' | '》' => {
                depth = depth.saturating_sub(1);
                false
            }
            _ => depth == 0,
        })
        .collect();
    let kept = kept.trim();
    if kept.is_empty() { title.to_string() } else { kept.to_string() }
}

/// Only a result with the same name and length is used: lyrics of another
/// song are worse than none.
fn pick(found: &Value, title: &str, length: f64) -> Option<Vec<(f64, String)>> {
    let simple = |s: &str| s.chars().filter(|c| c.is_alphanumeric()).flat_map(char::to_lowercase).collect::<String>();
    let wanted = simple(title);
    found.as_array()?.iter().find_map(|r| {
        let name = simple(&plain(r["trackName"].as_str()?));
        let close = (r["duration"].as_f64()? - length).abs() <= 4.0;
        if name.is_empty() || !close || !wanted.contains(&name) {
            return None;
        }
        let lines = parse(r["syncedLyrics"].as_str()?);
        (!lines.is_empty()).then_some(lines)
    })
}

/// Reads "[mm:ss.xx] words" lines.
fn parse(text: &str) -> Vec<(f64, String)> {
    let mut lines: Vec<(f64, String)> = text
        .lines()
        .filter_map(|l| {
            let (stamp, words) = l.strip_prefix('[')?.split_once(']')?;
            let (minutes, seconds) = stamp.split_once(':')?;
            let at = minutes.parse::<f64>().ok()? * 60.0 + seconds.parse::<f64>().ok()?;
            Some((at, words.trim().chars().take(160).collect()))
        })
        .collect();
    lines.sort_by(|a, b| a.0.total_cmp(&b.0));
    lines
}

fn line_at(lines: &[(f64, String)], at: f64) -> &str {
    lines.iter().take_while(|l| l.0 <= at).last().map_or("", |l| &l.1)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn takes_only_the_matching_song_and_follows_its_time() {
        let found = json!([
            { "trackName": "Other Song", "duration": 100.0, "syncedLyrics": "[00:01.00] no" },
            { "trackName": "Blue Sky", "duration": 300.0, "syncedLyrics": "[00:01.00] wrong length" },
            { "trackName": "Blue Sky", "duration": 101.0, "syncedLyrics": "[00:05.00] second\n[00:01.50] first" },
        ]);
        let lines = pick(&found, "Blue Sky (Official Video) - Band", 100.0).unwrap();
        assert_eq!(line_at(&lines, 0.5), "");
        assert_eq!(line_at(&lines, 2.0), "first");
        assert_eq!(line_at(&lines, 9.0), "second");
        assert_eq!(pick(&found, "Red Moon", 100.0), None);
    }
}
