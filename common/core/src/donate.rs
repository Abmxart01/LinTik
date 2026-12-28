//! Donation webhooks (Saweria, Trakteer) and session totals for the goal bar and
//! leaderboard. The webhook listener is separate from the overlay server so that a
//! public tunnel to it exposes nothing but the secret webhook path.
use std::collections::{HashMap, VecDeque};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::model::{Event, Snapshot};
use crate::state;

const MAX_BODY: usize = 64 * 1024;

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct DonationConfig {
    /// Saweria stream key and Trakteer channel for the direct alert streams.
    pub saweria: String,
    pub trakteer: String,
    pub enabled: bool,
    pub port: u16,
    /// Part of the webhook path; anyone who knows it can post a donation.
    pub secret: String,
}

impl Default for DonationConfig {
    fn default() -> Self {
        Self { saweria: String::new(), trakteer: String::new(), enabled: false, port: 4748, secret: String::new() }
    }
}

#[derive(Debug, Clone, Default, Serialize)]
pub struct Supporter {
    pub name: String,
    pub rupiah: i64,
    pub coins: i64,
}

/// Totals since OBS started or since the streamer pressed reset.
#[derive(Debug, Default)]
pub struct Session {
    pub rupiah: i64,
    pub coins: i64,
    pub follows: i64,
    supporters: HashMap<String, Supporter>,
    likers: HashMap<String, (String, i64)>,
}

impl Session {
    pub fn record(&mut self, ev: &Event) {
        match ev.kind.as_str() {
            "follow" => self.follows += 1,
            "like" => {
                let key = if ev.handle.is_empty() { &ev.user } else { &ev.handle }.to_lowercase();
                if self.likers.len() >= 5000 && !self.likers.contains_key(&key) {
                    return;
                }
                let liker = self.likers.entry(key).or_default();
                liker.0 = ev.user.clone();
                liker.1 = liker.1.saturating_add((ev.count as i64).max(0));
            }
            "donation" | "gift" => {
                let value = ev.value.max(0);
                let full = self.supporters.len() >= 2000;
                let key = ev.user.to_lowercase();
                if full && !self.supporters.contains_key(&key) {
                    return;
                }
                let s = self.supporters.entry(key).or_default();
                s.name = ev.user.clone();
                if ev.kind == "donation" {
                    s.rupiah = s.rupiah.saturating_add(value);
                    self.rupiah = self.rupiah.saturating_add(value);
                } else {
                    s.coins = s.coins.saturating_add(value);
                    self.coins = self.coins.saturating_add(value);
                }
            }
            _ => {}
        }
    }

    pub fn top_likes(&self) -> Vec<Value> {
        let mut list: Vec<&(String, i64)> = self.likers.values().collect();
        list.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
        list.into_iter().take(20).map(|(name, likes)| json!({ "name": name, "amount": likes })).collect()
    }

    pub fn view(&self) -> Value {
        let top = |key: fn(&Supporter) -> i64| {
            let mut list: Vec<&Supporter> = self.supporters.values().filter(|s| key(s) > 0).collect();
            list.sort_by(|a, b| key(b).cmp(&key(a)).then_with(|| a.name.cmp(&b.name)));
            list.into_iter().take(20).map(|s| json!({ "name": s.name, "amount": key(s) })).collect::<Vec<_>>()
        };
        json!({ "rupiah": self.rupiah, "coins": self.coins, "follows": self.follows,
            "top_rupiah": top(|s| s.rupiah), "top_coins": top(|s| s.coins), "top_likes": self.top_likes() })
    }
}

fn clip(v: &Value, max: usize) -> String {
    v.as_str().unwrap_or("").chars().filter(|c| !c.is_control()).take(max).collect::<String>().trim().to_string()
}

fn number(v: &Value) -> i64 {
    v.as_i64().or_else(|| v.as_f64().map(|f| f as i64)).or_else(|| v.as_str().and_then(|s| s.parse().ok())).unwrap_or(0)
}

/// Turns a provider's webhook body into (transaction id, event). The donor's
/// e-mail address is never read.
pub fn parse(provider: &str, v: &Value) -> Option<(String, Event)> {
    let (id, name, message, amount) = match provider {
        "saweria" => (&v["id"], &v["donator_name"], &v["message"], number(&v["amount_raw"])),
        "trakteer" => {
            let (price, quantity, net) = (number(&v["price"]), number(&v["quantity"]).max(1), number(&v["net_amount"]));
            // `net_amount` above `price` means that `price` is per unit.
            let amount = if net > price { price.saturating_mul(quantity) } else { price };
            (&v["transaction_id"], &v["supporter_name"], &v["supporter_message"], amount)
        }
        _ => return None,
    };
    if !(1..=1_000_000_000_000).contains(&amount) {
        return None;
    }
    let name = clip(name, 60);
    let ev = Event {
        kind: "donation".into(),
        user: if name.is_empty() { "Anonymous".into() } else { name },
        handle: provider.into(),
        text: clip(message, 300),
        count: 1,
        value: amount,
        ..Default::default()
    };
    Some((clip(id, 100), ev))
}

static SEEN: Mutex<VecDeque<String>> = Mutex::new(VecDeque::new());
/// Results waiting for the OBS thread to pick up (HUD, chat dock, automation).
static INBOX: Mutex<Vec<Value>> = Mutex::new(Vec::new());
static SERVER: Mutex<Option<(u16, Arc<AtomicBool>, JoinHandle<()>)>> = Mutex::new(None);

pub fn take_inbox() -> Vec<Value> {
    std::mem::take(&mut *INBOX.lock().unwrap_or_else(|e| e.into_inner()))
}

fn accept(provider: &str, body: &Value) -> bool {
    let Some((id, ev)) = parse(provider, body) else { return false };
    deliver(provider, &id, ev);
    true
}

/// Shows one donation, once: retries and replays with a known id are ignored.
pub(crate) fn deliver(provider: &str, id: &str, ev: Event) {
    if !id.is_empty() {
        let mut seen = SEEN.lock().unwrap_or_else(|e| e.into_inner());
        let key = format!("{provider}:{id}:{}", ev.test);
        if seen.contains(&key) {
            return;
        }
        seen.push_back(key);
        if seen.len() > 500 {
            seen.pop_front();
        }
    }
    let mut out = state::lock().ingest(Snapshot { events: vec![ev.clone()], ..Default::default() }, state::now());
    out["event"] = json!(ev);
    let mut inbox = INBOX.lock().unwrap_or_else(|e| e.into_inner());
    if inbox.len() < 100 {
        inbox.push(out);
    }
}

fn handle(mut stream: TcpStream, secret: &str) -> std::io::Result<()> {
    stream.set_read_timeout(Some(Duration::from_secs(3)))?;
    stream.set_write_timeout(Some(Duration::from_secs(3)))?;
    let mut reader = BufReader::new(stream.try_clone()?).take(8 * 1024);
    let mut line = String::new();
    reader.read_line(&mut line)?;
    let mut parts = line.split_whitespace();
    let (method, path) = (parts.next().unwrap_or(""), parts.next().unwrap_or("").to_string());
    let mut length = 0usize;
    loop {
        let mut h = String::new();
        if reader.read_line(&mut h)? == 0 || h.trim().is_empty() {
            break;
        }
        if let Some(v) = h.to_ascii_lowercase().strip_prefix("content-length:") {
            length = v.trim().parse().unwrap_or(usize::MAX);
        }
    }
    let provider = path.strip_prefix("/hook/").and_then(|p| p.strip_prefix(secret)).and_then(|p| p.strip_prefix('/'));
    let status = match provider {
        Some(p @ ("saweria" | "trakteer")) if method == "POST" && !secret.is_empty() && length <= MAX_BODY => {
            reader.set_limit(length as u64);
            let mut body = Vec::with_capacity(length);
            reader.read_to_end(&mut body)?;
            match serde_json::from_slice::<Value>(&body) {
                Ok(v) if accept(p, &v) => "200 OK",
                _ => "400 Bad Request",
            }
        }
        _ => "404 Not Found",
    };
    write!(stream, "HTTP/1.1 {status}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
}

/// Starts, restarts or stops the listener to match the settings.
pub fn apply(cfg: &DonationConfig) -> Result<(), String> {
    stop();
    if !cfg.enabled {
        return Ok(());
    }
    let listener = TcpListener::bind(("127.0.0.1", cfg.port))
        .map_err(|_| format!("Port {} is in use; choose another donation port", cfg.port))?;
    let port = listener.local_addr().map_err(|e| e.to_string())?.port();
    let flag = Arc::new(AtomicBool::new(false));
    let (stopping, secret) = (flag.clone(), cfg.secret.clone());
    // One connection at a time: webhooks are rare and each read is time limited.
    let handle_thread = thread::spawn(move || {
        for stream in listener.incoming() {
            if stopping.load(Ordering::SeqCst) {
                break;
            }
            if let Ok(s) = stream {
                let _ = handle(s, &secret);
            }
        }
    });
    *SERVER.lock().unwrap_or_else(|e| e.into_inner()) = Some((port, flag, handle_thread));
    Ok(())
}

pub fn stop() {
    let server = SERVER.lock().unwrap_or_else(|e| e.into_inner()).take();
    if let Some((port, flag, handle)) = server {
        flag.store(true, Ordering::SeqCst);
        let _ = TcpStream::connect(("127.0.0.1", port));
        let _ = handle.join();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counts_likes_per_viewer() {
        let mut s = Session::default();
        for (user, handle, count) in [("Ani", "ani", 5), ("Budi", "budi", 8), ("Ani", "ani", 6)] {
            s.record(&Event { kind: "like".into(), user: user.into(), handle: handle.into(), count, ..Default::default() });
        }
        let top = s.view()["top_likes"].clone();
        assert_eq!((top[0]["name"].as_str(), top[0]["amount"].as_i64()), (Some("Ani"), Some(11)));
        assert_eq!(top[1]["amount"], 8);
    }

    #[test]
    fn parses_providers_without_the_email() {
        let (id, ev) = parse("saweria", &json!({ "id": "a", "donator_name": "Budi", "donator_email": "x@y.z", "message": "halo", "amount_raw": 10000 })).unwrap();
        assert_eq!((id.as_str(), ev.user.as_str(), ev.value), ("a", "Budi", 10000));
        assert!(!serde_json::to_string(&ev).unwrap().contains("x@y.z"));
        let total = |v| parse("trakteer", &v).unwrap().1.value;
        assert_eq!(total(json!({ "price": 5000, "quantity": 3, "net_amount": 14250 })), 15000);
        assert_eq!(total(json!({ "price": 15000, "quantity": 3, "net_amount": 14250 })), 15000);
        assert!(parse("saweria", &json!({ "amount_raw": -5 })).is_none());
    }

    #[test]
    fn leaderboard_keeps_rupiah_and_coins_apart() {
        let mut s = Session::default();
        for (kind, user, value) in [("donation", "A", 5000), ("donation", "B", 9000), ("donation", "a", 6000), ("gift", "C", 30), ("follow", "D", 0)] {
            s.record(&Event { kind: kind.into(), user: user.into(), value, ..Default::default() });
        }
        let v = s.view();
        assert_eq!((v["rupiah"].as_i64(), v["coins"].as_i64(), v["follows"].as_i64()), (Some(20000), Some(30), Some(1)));
        assert_eq!(v["top_rupiah"][0]["amount"], 11000);
        assert_eq!(v["top_coins"].as_array().unwrap().len(), 1);
    }

    #[test]
    fn webhook_needs_the_secret_and_ignores_retries() {
        let free = TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
        apply(&DonationConfig { enabled: true, port: free, secret: "s3cret".into(), ..Default::default() }).unwrap();
        let post = |path: &str| {
            let body = r#"{"id":"t1","donator_name":"Hook","amount_raw":7000}"#;
            let mut s = TcpStream::connect(("127.0.0.1", free)).unwrap();
            write!(s, "POST {path} HTTP/1.1\r\nHost: x.trycloudflare.com\r\nContent-Length: {}\r\n\r\n{body}", body.len()).unwrap();
            let mut out = String::new();
            let _ = s.read_to_string(&mut out);
            out
        };
        assert!(post("/hook/wrong/saweria").starts_with("HTTP/1.1 404"));
        assert!(post("/api/state").starts_with("HTTP/1.1 404"));
        assert!(post("/hook/s3cret/saweria").starts_with("HTTP/1.1 200"));
        assert!(post("/hook/s3cret/saweria").starts_with("HTTP/1.1 200"));
        stop();
        assert_eq!(take_inbox().iter().filter(|v| v["event"]["user"] == "Hook").count(), 1);
    }
}
