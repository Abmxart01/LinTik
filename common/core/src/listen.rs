//! Donation alerts straight from the streamer's own Saweria and Trakteer alert
//! streams, the same ones their web overlays use. No tunnel, webhook or login.
//! Neither service documents these streams, so they can change without notice.
//! The stream key and channel id are secrets: they are never logged or served.
use std::collections::BTreeMap;
use std::io::ErrorKind;
use std::net::{TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use base64::Engine;
use serde_json::{json, Value};
use tungstenite::{Message, WebSocket};

use crate::donate::{self, DonationConfig};
use crate::model::Event;

const SAWERIA_URL: &str = "wss://events.saweria.co/stream?streamKey=";
/// Public application key from Trakteer's own overlay scripts; not a user secret.
const TRAKTEER_URL: &str = "wss://socket.trakteer.id/app/2ae25d102cc6cd41100a?protocol=7&client=js&version=5.1.1&flash=false";
const NOTIFICATION: &str = "Illuminate\\Notifications\\Events\\BroadcastNotificationCreated";

fn valid(s: &str) -> bool {
    !s.is_empty() && s.len() <= 128 && s.chars().all(|c| c.is_ascii_alphanumeric() || "-_.".contains(c))
}

/// Accepts the Saweria overlay URL (with `streamKey=`) or the bare stream key.
pub fn saweria_key(input: &str) -> Result<String, String> {
    let input = input.trim();
    if input.is_empty() {
        return Ok(String::new());
    }
    let key = match input.split_once("streamKey=") {
        Some((_, rest)) => rest.split(['&', '#']).next().unwrap_or(""),
        None => input,
    };
    if valid(key) {
        Ok(key.to_string())
    } else {
        Err("Saweria: paste the overlay URL that contains streamKey=, or the stream key".into())
    }
}

/// Accepts the Channel ID shown by Trakteer (base64) or its decoded form.
pub fn trakteer_channel(input: &str) -> Result<String, String> {
    let input = input.trim();
    if input.is_empty() {
        return Ok(String::new());
    }
    if input.contains(".trstream-") && valid(input) {
        return Ok(input.to_string());
    }
    let unpadded = input.trim_end_matches('=');
    base64::engine::general_purpose::STANDARD_NO_PAD
        .decode(unpadded)
        .ok()
        .and_then(|b| String::from_utf8(b).ok())
        .map(|s| s.trim().to_string())
        .filter(|s| valid(s))
        .ok_or_else(|| "Trakteer: paste the Channel ID from trakteer.id/manage/webhook/websocket".into())
}

fn text(v: &Value, max: usize) -> String {
    v.as_str().unwrap_or("").chars().filter(|c| !c.is_control()).take(max).collect::<String>().trim().to_string()
}

/// Reads 5000, "5000" or "Rp 5.000".
fn rupiah(v: &Value) -> i64 {
    match v {
        Value::String(s) => s.split(',').next().unwrap_or("").chars().filter(char::is_ascii_digit).take(13).collect::<String>().parse().unwrap_or(0),
        _ => v.as_f64().map_or(0, |f| f as i64),
    }
}

fn donation(provider: &str, id: &Value, name: &Value, message: &Value, amount: i64, test: bool) -> Option<(String, Event)> {
    if !(1..=1_000_000_000_000).contains(&amount) {
        return None;
    }
    let name = text(name, 60);
    let ev = Event {
        kind: "donation".into(),
        user: if name.is_empty() { "Anonymous".into() } else { name },
        handle: provider.into(),
        text: text(message, 300),
        count: 1,
        value: amount,
        test,
        ..Default::default()
    };
    Some((text(id, 100), ev))
}

pub fn parse_saweria(frame: &Value) -> Vec<(String, Event)> {
    if frame["type"] != "donation" {
        return Vec::new();
    }
    let list = frame["data"].as_array().cloned().unwrap_or_default();
    list.iter().take(20).filter_map(|d| donation("saweria", &d["id"], &d["donator"], &d["message"], rupiah(&d["amount"]), false)).collect()
}

/// Pusher wraps payloads as JSON inside a string.
fn unwrap(v: &Value) -> Value {
    match v {
        Value::String(s) => serde_json::from_str(s).unwrap_or(Value::Null),
        other => other.clone(),
    }
}

pub fn parse_trakteer(frame: &Value) -> Option<(String, Event)> {
    if frame["event"] != NOTIFICATION {
        return None;
    }
    let notification = unwrap(&frame["data"]);
    let mut tip = notification.clone();
    for _ in 0..2 {
        let inner = unwrap(&tip["data"]);
        if inner.is_object() {
            tip = inner;
        }
    }
    let test = notification["type"] == "new-tip-simulation"
        || frame["channel"].as_str().is_some_and(|c| c.starts_with("creator-stream-test."));
    donation("trakteer", &tip["tip_id"], &tip["supporter_name"], &tip["supporter_message"], rupiah(&tip["price"]), test)
}

#[derive(Clone)]
enum Provider {
    Saweria,
    Trakteer(String),
}

impl Provider {
    fn name(&self) -> &'static str {
        match self {
            Provider::Saweria => "saweria",
            Provider::Trakteer(_) => "trakteer",
        }
    }
}

static STATUS: Mutex<BTreeMap<&'static str, &'static str>> = Mutex::new(BTreeMap::new());
static RUNNING: Mutex<Vec<(Arc<AtomicBool>, JoinHandle<()>)>> = Mutex::new(Vec::new());

fn set_status(name: &'static str, state: &'static str) {
    STATUS.lock().unwrap_or_else(|e| e.into_inner()).insert(name, state);
}

pub fn status() -> Value {
    json!(*STATUS.lock().unwrap_or_else(|e| e.into_inner()))
}

type Socket = WebSocket<tungstenite::stream::MaybeTlsStream<TcpStream>>;

fn connect(url: &str) -> Option<Socket> {
    let secure = url.starts_with("wss://");
    let host = url.split("://").nth(1)?.split(['/', '?']).next()?;
    let address = if host.contains(':') { host.to_string() } else { format!("{host}:{}", if secure { 443 } else { 80 }) };
    let stream = address.to_socket_addrs().ok()?.take(3).find_map(|a| TcpStream::connect_timeout(&a, Duration::from_secs(4)).ok())?;
    stream.set_read_timeout(Some(Duration::from_secs(5))).ok()?;
    stream.set_write_timeout(Some(Duration::from_secs(5))).ok()?;
    // The clone shares the socket, so timeouts can change after the handshake.
    let control = stream.try_clone().ok()?;
    let (socket, _) = tungstenite::client_tls(url, stream).ok()?;
    control.set_read_timeout(Some(Duration::from_millis(500))).ok()?;
    Some(socket)
}

/// Runs one connection until it fails or `stop` is set.
fn session(provider: &Provider, socket: &mut Socket, stop: &AtomicBool) -> Option<()> {
    let mut last_heard = Instant::now();
    let mut last_ping = Instant::now();
    while !stop.load(Ordering::SeqCst) {
        if last_ping.elapsed() > Duration::from_secs(15) {
            let ping = match provider {
                Provider::Saweria => Message::Ping(Vec::new()),
                Provider::Trakteer(_) => Message::Text(json!({ "event": "pusher:ping", "data": {} }).to_string()),
            };
            socket.send(ping).ok()?;
            last_ping = Instant::now();
        }
        let message = match socket.read() {
            Ok(m) => m,
            Err(tungstenite::Error::Io(e)) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut | ErrorKind::Interrupted) => {
                if last_heard.elapsed() > Duration::from_secs(90) {
                    return None;
                }
                continue;
            }
            Err(_) => return None,
        };
        last_heard = Instant::now();
        let Message::Text(raw) = message else { continue };
        let Ok(frame) = serde_json::from_str::<Value>(&raw) else { continue };
        match provider {
            Provider::Saweria => {
                for (id, ev) in parse_saweria(&frame) {
                    donate::deliver("saweria", &id, ev);
                }
            }
            Provider::Trakteer(channel) => {
                if frame["event"] == "pusher:ping" {
                    socket.send(Message::Text(json!({ "event": "pusher:pong", "data": {} }).to_string())).ok()?;
                } else if frame["event"] == "pusher:connection_established" {
                    for prefix in ["creator-stream.", "creator-stream-test."] {
                        let subscribe = json!({ "event": "pusher:subscribe", "data": { "auth": "", "channel": format!("{prefix}{channel}") } });
                        socket.send(Message::Text(subscribe.to_string())).ok()?;
                    }
                } else if frame["event"] == "pusher_internal:subscription_succeeded" {
                    set_status("trakteer", "connected");
                } else if let Some((id, ev)) = parse_trakteer(&frame) {
                    donate::deliver("trakteer", &id, ev);
                }
            }
        }
    }
    Some(())
}

fn run(provider: Provider, url: String, stop: Arc<AtomicBool>) {
    let mut wait = 2;
    while !stop.load(Ordering::SeqCst) {
        set_status(provider.name(), "connecting");
        if let Some(mut socket) = connect(&url) {
            // Trakteer counts as connected once its channel subscription is confirmed.
            if let Provider::Saweria = provider {
                set_status("saweria", "connected");
            }
            let started = Instant::now();
            let _ = session(&provider, &mut socket, &stop);
            let _ = socket.close(None);
            if started.elapsed() > Duration::from_secs(60) {
                wait = 2;
            }
        }
        if stop.load(Ordering::SeqCst) {
            break;
        }
        set_status(provider.name(), "offline, retrying");
        let until = Instant::now() + Duration::from_secs(wait);
        while Instant::now() < until && !stop.load(Ordering::SeqCst) {
            thread::sleep(Duration::from_millis(100));
        }
        wait = (wait * 2).min(30);
    }
}

fn start(provider: Provider, url: String) {
    let stop = Arc::new(AtomicBool::new(false));
    let flag = stop.clone();
    let handle = thread::spawn(move || run(provider, url, flag));
    RUNNING.lock().unwrap_or_else(|e| e.into_inner()).push((stop, handle));
}

/// Restarts the listeners to match the settings.
pub fn apply(cfg: &DonationConfig) {
    stop();
    if !cfg.saweria.is_empty() {
        start(Provider::Saweria, format!("{SAWERIA_URL}{}", cfg.saweria));
    }
    if !cfg.trakteer.is_empty() {
        start(Provider::Trakteer(cfg.trakteer.clone()), TRAKTEER_URL.into());
    }
}

pub fn stop() {
    let running = std::mem::take(&mut *RUNNING.lock().unwrap_or_else(|e| e.into_inner()));
    for (flag, _) in &running {
        flag.store(true, Ordering::SeqCst);
    }
    for (_, handle) in running {
        let _ = handle.join();
    }
    STATUS.lock().unwrap_or_else(|e| e.into_inner()).clear();
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    #[test]
    fn reads_pasted_settings() {
        assert_eq!(saweria_key(" https://saweria.co/widgets/alert?streamKey=abc123&x=1 ").unwrap(), "abc123");
        assert_eq!(saweria_key("abc123").unwrap(), "abc123");
        assert!(saweria_key("https://saweria.co/someone").is_err());
        let id = base64::engine::general_purpose::STANDARD.encode("h4sh.trstream-Key");
        assert_eq!(trakteer_channel(&id).unwrap(), "h4sh.trstream-Key");
        assert_eq!(trakteer_channel("h4sh.trstream-Key").unwrap(), "h4sh.trstream-Key");
        assert!(trakteer_channel("https://trakteer.id/x").is_err());
    }

    #[test]
    fn reads_both_alert_streams() {
        let got = parse_saweria(&json!({ "type": "donation", "data": [{ "id": "1", "donator": "Budi", "amount": "10000", "message": "halo" }] }));
        assert_eq!((got[0].1.user.as_str(), got[0].1.value), ("Budi", 10000));
        let tip = json!({ "type": "new-tip-success", "data": { "tip_id": "t", "supporter_name": "Sari", "price": "Rp 30.000", "quantity": "3" } });
        let mut frame = json!({ "event": NOTIFICATION, "channel": "creator-stream.x", "data": tip.to_string() });
        let (id, ev) = parse_trakteer(&frame).unwrap();
        assert_eq!((id.as_str(), ev.value, ev.test), ("t", 30000, false));
        frame["channel"] = json!("creator-stream-test.x");
        assert!(parse_trakteer(&frame).unwrap().1.test);
    }

    #[test]
    fn subscribes_like_the_trakteer_overlay_and_stops() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let (tx, rx) = std::sync::mpsc::channel();
        thread::spawn(move || {
            let mut ws = tungstenite::accept(listener.accept().unwrap().0).unwrap();
            ws.send(Message::Text(r#"{"event":"pusher:connection_established","data":"{}"}"#.into())).unwrap();
            for _ in 0..2 {
                tx.send(ws.read().unwrap().into_text().unwrap()).unwrap();
            }
            while ws.read().is_ok() {}
        });
        start(Provider::Trakteer("chan".into()), format!("ws://127.0.0.1:{port}/app"));
        let wait = Duration::from_secs(5);
        assert!(rx.recv_timeout(wait).unwrap().contains("creator-stream.chan"));
        assert!(rx.recv_timeout(wait).unwrap().contains("creator-stream-test.chan"));
        stop();
    }

    #[test]
    fn secure_addresses_do_not_panic() {
        // Fails in the handshake; this checks that a TLS provider is built in.
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        thread::spawn(move || drop(listener.accept()));
        assert!(connect(&format!("wss://127.0.0.1:{port}/")).is_none());
    }
}
