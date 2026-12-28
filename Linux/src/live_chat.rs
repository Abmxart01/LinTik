use crate::proto_wire::{bytes_to_string, ProtoReader, ProtoWriter, WireField};
use flate2::read::GzDecoder;
use rand::Rng;
use reqwest::blocking::Client;
use reqwest::header::{COOKIE, REFERER, USER_AGENT};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::VecDeque;
use std::io::{ErrorKind, Read};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use tungstenite::handshake::client::generate_key;
use tungstenite::http::Request;
use tungstenite::stream::MaybeTlsStream;
use tungstenite::{connect, Message};
use url::Url;

const MAX_BUFFERED_EVENTS: usize = 300;
const HEARTBEAT_INTERVAL: Duration = Duration::from_secs(10);
const STALE_TIMEOUT: Duration = Duration::from_secs(65);
const READ_POLL_TIMEOUT: Duration = Duration::from_millis(350);
const MAX_RECONNECTS: u32 = 4;

const WS_HOSTS: &[&str] = &[
    "webcast-ws.tiktok.com",
    "webcast-ws.us.tiktok.com",
    "webcast-ws.eu.tiktok.com",
];

const WEB_UA: &str = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct ChatEvent {
    /// One of: "chat", "gift", "follow", "share", "join", "like", "system"
    pub kind: String,
    pub user: String,
    pub handle: String,
    pub text: String,
    pub count: i64,
    pub value: i64,
    /// Profile picture URL when TikTok includes one; may be empty.
    pub avatar: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ChatPollSnapshot {
    pub status: String,
    pub username: String,
    pub room_id: String,
    pub viewer_count: i64,
    pub total_likes: i64,
    pub last_error: String,
    pub active: bool,
    pub events: Vec<ChatEvent>,
}

struct ChatSharedState {
    status: String,
    username: String,
    room_id: String,
    viewer_count: i64,
    total_likes: i64,
    last_error: String,
    events: VecDeque<ChatEvent>,
}

impl Default for ChatSharedState {
    fn default() -> Self {
        Self {
            status: "offline".to_string(),
            username: String::new(),
            room_id: String::new(),
            viewer_count: 0,
            total_likes: 0,
            last_error: String::new(),
            events: VecDeque::with_capacity(64),
        }
    }
}

struct ChatManager {
    shared: Arc<Mutex<ChatSharedState>>,
    stop_flag: Arc<AtomicBool>,
    worker: Option<JoinHandle<()>>,
}

impl Default for ChatManager {
    fn default() -> Self {
        Self {
            shared: Arc::new(Mutex::new(ChatSharedState::default())),
            stop_flag: Arc::new(AtomicBool::new(true)),
            worker: None,
        }
    }
}

static CHAT_MANAGER: OnceLock<Mutex<ChatManager>> = OnceLock::new();
static SESSION_GEN: AtomicU64 = AtomicU64::new(0);

fn manager() -> &'static Mutex<ChatManager> {
    CHAT_MANAGER.get_or_init(|| Mutex::new(ChatManager::default()))
}

pub fn is_chat_active() -> bool {
    let guard = manager().lock().unwrap_or_else(|e| e.into_inner());
    !guard.stop_flag.load(Ordering::SeqCst) && guard.worker.is_some()
}

pub fn connect_chat(username: &str) -> Result<(), String> {
    let clean_user = username.trim().trim_start_matches('@').to_string();
    if clean_user.is_empty() {
        return Err("No TikTok account handle available.".to_string());
    }

    disconnect_chat();

    let gen = SESSION_GEN.fetch_add(1, Ordering::SeqCst) + 1;
    let stop = Arc::new(AtomicBool::new(false));
    let shared = {
        let mut guard = manager().lock().unwrap_or_else(|e| e.into_inner());
        guard.stop_flag = Arc::clone(&stop);
        {
            let mut st = guard.shared.lock().unwrap_or_else(|e| e.into_inner());
            st.status = "connecting".to_string();
            st.username = clean_user.clone();
            st.room_id.clear();
            st.viewer_count = 0;
            st.total_likes = 0;
            st.last_error.clear();
            st.events.clear();
        }
        Arc::clone(&guard.shared)
    };

    let worker_shared = Arc::clone(&shared);
    let worker_stop = Arc::clone(&stop);
    let handle = thread::Builder::new()
        .name("tiklite-chat".to_string())
        .spawn(move || {
            run_chat_worker(clean_user, gen, worker_stop, worker_shared);
        })
        .map_err(|e| format!("Failed to start chat worker: {e}"))?;

    let mut guard = manager().lock().unwrap_or_else(|e| e.into_inner());
    if SESSION_GEN.load(Ordering::SeqCst) == gen {
        guard.worker = Some(handle);
    } else {
        stop.store(true, Ordering::SeqCst);
        let _ = handle.join();
    }
    Ok(())
}

pub fn disconnect_chat() {
    SESSION_GEN.fetch_add(1, Ordering::SeqCst);
    let old_worker = {
        let mut guard = manager().lock().unwrap_or_else(|e| e.into_inner());
        guard.stop_flag.store(true, Ordering::SeqCst);
        {
            let mut st = guard.shared.lock().unwrap_or_else(|e| e.into_inner());
            st.status = "offline".to_string();
            st.last_error.clear();
        }
        guard.worker.take()
    };

    if let Some(handle) = old_worker {
        let _ = handle.join();
    }
}

pub fn poll_chat() -> ChatPollSnapshot {
    let guard = manager().lock().unwrap_or_else(|e| e.into_inner());
    let active = !guard.stop_flag.load(Ordering::SeqCst) && guard.worker.is_some();
    let mut st = guard.shared.lock().unwrap_or_else(|e| e.into_inner());
    let events: Vec<ChatEvent> = st.events.drain(..).collect();
    ChatPollSnapshot {
        status: st.status.clone(),
        username: st.username.clone(),
        room_id: st.room_id.clone(),
        viewer_count: st.viewer_count,
        total_likes: st.total_likes,
        last_error: st.last_error.clone(),
        active,
        events,
    }
}

fn push_event(shared: &Arc<Mutex<ChatSharedState>>, ev: ChatEvent) {
    let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
    // Likes arrive in floods; merge them so they cannot push comments out.
    if ev.kind == "like" {
        if let Some(seen) = st.events.iter_mut().find(|e| e.kind == "like" && e.handle == ev.handle && e.user == ev.user) {
            seen.count = seen.count.saturating_add(ev.count);
            return;
        }
    }
    if st.events.len() >= MAX_BUFFERED_EVENTS {
        st.events.pop_front();
    }
    st.events.push_back(ev);
}

fn set_status(shared: &Arc<Mutex<ChatSharedState>>, status: &str, err: Option<String>) {
    let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
    st.status = status.to_string();
    if let Some(e) = err {
        st.last_error = e;
    } else if status == "connected" || status == "connecting" {
        st.last_error.clear();
    }
}

fn should_stop(stop: &AtomicBool, gen: u64) -> bool {
    stop.load(Ordering::SeqCst) || SESSION_GEN.load(Ordering::SeqCst) != gen
}

fn sleep_interruptible(dur: Duration, stop: &AtomicBool, gen: u64) -> bool {
    let start = Instant::now();
    while start.elapsed() < dur {
        if should_stop(stop, gen) {
            return true;
        }
        thread::sleep(Duration::from_millis(100));
    }
    should_stop(stop, gen)
}

/// Installs the process-level rustls ring CryptoProvider so tungstenite's
/// `rustls::ClientConfig::builder()` never panics when opening wss:// on Linux.
pub fn ensure_tls_provider() {
    let _ = rustls::crypto::ring::default_provider().install_default();
}

fn run_chat_worker(
    username: String,
    gen: u64,
    stop: Arc<AtomicBool>,
    shared: Arc<Mutex<ChatSharedState>>,
) {
    struct WorkerStopGuard {
        stop: Arc<AtomicBool>,
    }
    impl Drop for WorkerStopGuard {
        fn drop(&mut self) {
            self.stop.store(true, Ordering::SeqCst);
        }
    }

    let _guard = WorkerStopGuard {
        stop: Arc::clone(&stop),
    };
    ensure_tls_provider();

    let res = catch_unwind(AssertUnwindSafe(|| {
        run_chat_worker_inner(username, gen, &stop, &shared);
    }));

    if let Err(payload) = res {
        if !should_stop(&stop, gen) {
            let detail = if let Some(s) = payload.downcast_ref::<&str>() {
                (*s).to_string()
            } else if let Some(s) = payload.downcast_ref::<String>() {
                s.clone()
            } else {
                "Unexpected internal chat worker error.".to_string()
            };
            set_status(&shared, "error", Some(format!("Chat error: {detail}")));
        }
    }
}

fn run_chat_worker_inner(
    username: String,
    gen: u64,
    stop: &Arc<AtomicBool>,
    shared: &Arc<Mutex<ChatSharedState>>,
) {
    let ttwid = match fetch_ttwid(stop, gen) {
        Ok(t) => t,
        Err(e) => {
            if !should_stop(stop, gen) {
                set_status(shared, "error", Some(e));
            }
            return;
        }
    };

    if should_stop(stop, gen) {
        return;
    }

    // Always resolve the real TikTok room_id via TikTok's public web + webcast APIs.
    // Wait briefly when our own stream just started so RTMP ingest flips the room live
    // before the first api-live/user/room query (avoiding TikTok's 60s server-side cache).
    let active_stream_id = crate::engine::live_session().map(|s| s.session_id);
    if active_stream_id.is_some() && sleep_interruptible(Duration::from_secs(3), stop, gen) {
        return;
    }

    let room_id = match resolve_room_id_with_retry(
        &username,
        &ttwid,
        active_stream_id.as_deref(),
        stop,
        gen,
        shared,
    ) {
        Ok(id) => id,
        Err(e) => {
            if !should_stop(stop, gen) {
                set_status(shared, "error", Some(e));
            }
            return;
        }
    };

    {
        let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
        st.room_id = room_id.clone();
    }

    let mut current_ttwid = ttwid;
    let mut attempt: u32 = 0;

    while !should_stop(stop, gen) {
        let host = WS_HOSTS[(attempt as usize) % WS_HOSTS.len()];
        let started = Instant::now();
        match run_ws_session(host, &room_id, &current_ttwid, stop, gen, shared) {
            Ok(WsOutcome::Stopped) => break,
            Ok(WsOutcome::StreamEnded) => {
                push_event(
                    shared,
                    ChatEvent {
                        kind: "system".to_string(),
                        user: String::new(),
                        handle: String::new(),
                        avatar: String::new(),
                        text: "Live stream ended.".to_string(),
                        count: 0,
                        value: 0,
                    },
                );
                set_status(shared, "ended", None);
                break;
            }
            Err(err) => {
                if should_stop(stop, gen) {
                    break;
                }
                if started.elapsed() >= Duration::from_secs(30) {
                    attempt = 0;
                }
                attempt += 1;
                if attempt > MAX_RECONNECTS {
                    set_status(shared, "error", Some(err));
                    break;
                }
                set_status(
                    shared,
                    "reconnecting",
                    Some(format!("Reconnecting ({attempt}/{MAX_RECONNECTS})...")),
                );
                let backoff = Duration::from_secs((1u64 << attempt.min(3)).min(10));
                if sleep_interruptible(backoff, stop, gen) {
                    break;
                }
                if let Ok(fresh) = fetch_ttwid(stop, gen) {
                    current_ttwid = fresh;
                }
            }
        }
    }
}

fn resolve_room_id_with_retry(
    username: &str,
    ttwid: &str,
    active_stream_id: Option<&str>,
    stop: &AtomicBool,
    gen: u64,
    shared: &Arc<Mutex<ChatSharedState>>,
) -> Result<String, String> {
    let mut last_err = format!("@{username} is currently offline.");
    // TikTok's serverless.live.api can cache stale status=4 for up to ~60s after a previous stream,
    // so retry cleanly for up to ~120s (40 x 3s) while the user's broadcast is still running.
    const MAX_ATTEMPTS: u32 = 40;
    for attempt in 1..=MAX_ATTEMPTS {
        if should_stop(stop, gen) {
            return Err("Cancelled".to_string());
        }
        match resolve_room_id(username, ttwid, active_stream_id, attempt) {
            Ok(id) => return Ok(id),
            Err(err) => {
                if err.contains("was not found") {
                    return Err(err);
                }
                last_err = err;
                if attempt == 4 {
                    push_event(
                        shared,
                        ChatEvent {
                            kind: "system".to_string(),
                            user: String::new(),
                            handle: String::new(),
                            avatar: String::new(),
                            text: "Waiting for TikTok live room to come online...".to_string(),
                            count: 0,
                            value: 0,
                        },
                    );
                }
                if attempt < MAX_ATTEMPTS
                    && sleep_interruptible(Duration::from_millis(3000), stop, gen)
                {
                    return Err("Cancelled".to_string());
                }
            }
        }
    }
    Err(last_err)
}

enum WsOutcome {
    Stopped,
    StreamEnded,
}

fn fetch_ttwid(stop: &AtomicBool, gen: u64) -> Result<String, String> {
    let client = Client::builder()
        .timeout(Duration::from_secs(8))
        .redirect(reqwest::redirect::Policy::none())
        .build()
        .map_err(|e| format!("HTTP client error: {e}"))?;

    for attempt in 1..=6 {
        if should_stop(stop, gen) {
            return Err("Cancelled".to_string());
        }
        // /live reliably issues Set-Cookie: ttwid on the first request; keep / as fallback.
        let target = if attempt % 2 == 1 {
            "https://www.tiktok.com/live"
        } else {
            "https://www.tiktok.com/"
        };
        if let Ok(resp) = client.get(target).header(USER_AGENT, WEB_UA).send() {
            for val in resp.headers().get_all("set-cookie") {
                if let Ok(s) = val.to_str() {
                    let trimmed = s.trim();
                    if trimmed.len() > 6 && trimmed[..6].eq_ignore_ascii_case("ttwid=") {
                        if let Some(tok) = trimmed[6..].split(';').next() {
                            if !tok.is_empty() {
                                return Ok(tok.to_string());
                            }
                        }
                    }
                }
            }
        }
        if attempt < 6 && sleep_interruptible(Duration::from_millis(500), stop, gen) {
            return Err("Cancelled".to_string());
        }
    }
    Err("Could not initialize TikTok session cookie (ttwid).".to_string())
}

fn resolve_room_id(
    username: &str,
    ttwid: &str,
    active_stream_id: Option<&str>,
    attempt: u32,
) -> Result<String, String> {
    if username.len() >= 15 && username.chars().all(|c| c.is_ascii_digit()) {
        return Ok(username.to_string());
    }

    let client = Client::builder()
        .timeout(Duration::from_secs(10))
        .build()
        .map_err(|e| format!("HTTP client error: {e}"))?;

    let source_types = ["54", "49", "1"];
    let source_type = source_types[((attempt.saturating_sub(1)) as usize) % source_types.len()];
    let ts_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis())
        .unwrap_or(0)
        .to_string();

    let mut api_url = Url::parse("https://www.tiktok.com/api-live/user/room")
        .map_err(|e| format!("URL error: {e}"))?;
    api_url
        .query_pairs_mut()
        .append_pair("aid", "1988")
        .append_pair("app_name", "tiktok_web")
        .append_pair("device_platform", "web_pc")
        .append_pair("app_language", "en")
        .append_pair("browser_language", "en-US")
        .append_pair("user_is_login", "false")
        .append_pair("uniqueId", username)
        .append_pair("sourceType", source_type)
        .append_pair("_t", &ts_ms);

    let cookie_val = format!("ttwid={ttwid}");
    if let Ok(resp) = client
        .get(api_url)
        .header(USER_AGENT, WEB_UA)
        .header(REFERER, "https://www.tiktok.com/")
        .header("Cache-Control", "no-cache")
        .header("Pragma", "no-cache")
        .header(COOKIE, &cookie_val)
        .send()
    {
        let status = resp.status().as_u16();
        if let Ok(body) = resp.text() {
            match parse_room_id_json(username, status, &body, active_stream_id) {
                Ok(room_id) => return Ok(room_id),
                Err(RoomLookupError::CheckAlive(candidate_room_id)) => {
                    if check_room_alive(&client, &cookie_val, &candidate_room_id) {
                        return Ok(candidate_room_id);
                    }
                    return Err(format!("@{username} is currently offline."));
                }
                Err(RoomLookupError::Definitive(msg)) => return Err(msg),
                Err(RoomLookupError::RetryHtml) => {}
            }
        }
    }

    // Fallback: inspect public live page HTML for roomId
    let page_url = format!("https://www.tiktok.com/@{username}/live");
    let resp = client
        .get(&page_url)
        .header(USER_AGENT, WEB_UA)
        .header(REFERER, "https://www.tiktok.com/")
        .header(COOKIE, &cookie_val)
        .send()
        .map_err(|e| format!("Failed to reach TikTok: {e}"))?;
    let body = resp
        .text()
        .map_err(|e| format!("Failed to read TikTok page: {e}"))?;

    if let Some(id) = extract_room_id_from_html(&body) {
        return Ok(id);
    }

    Err(format!("@{username} does not appear to be live right now."))
}

fn check_room_alive(client: &Client, cookie_val: &str, room_id: &str) -> bool {
    let url = format!(
        "https://webcast.tiktok.com/webcast/room/check_alive/?aid=1988&room_ids={room_id}"
    );
    let Ok(resp) = client
        .get(&url)
        .header(USER_AGENT, WEB_UA)
        .header(REFERER, "https://www.tiktok.com/")
        .header("Cache-Control", "no-cache")
        .header(COOKIE, cookie_val)
        .send()
    else {
        return false;
    };
    if !resp.status().is_success() {
        return false;
    }
    let Ok(body) = resp.text() else {
        return false;
    };
    parse_check_alive_json(&body, room_id)
}

fn parse_check_alive_json(body: &str, room_id: &str) -> bool {
    let Ok(val) = serde_json::from_str::<Value>(body) else {
        return false;
    };
    let Some(items) = val.get("data").and_then(Value::as_array) else {
        return false;
    };
    for item in items {
        let alive = item.get("alive").and_then(Value::as_bool).unwrap_or(false);
        if !alive {
            continue;
        }
        let id_str = item
            .get("room_id_str")
            .and_then(Value::as_str)
            .unwrap_or_default();
        let id_num = item
            .get("room_id")
            .and_then(Value::as_i64)
            .map(|n| n.to_string())
            .unwrap_or_default();
        if id_str == room_id || id_num == room_id {
            return true;
        }
    }
    false
}

enum RoomLookupError {
    CheckAlive(String),
    Definitive(String),
    RetryHtml,
}

fn parse_room_id_json(
    username: &str,
    http_status: u16,
    body: &str,
    active_stream_id: Option<&str>,
) -> Result<String, RoomLookupError> {
    if http_status == 403 || http_status == 429 || body.trim().is_empty() {
        return Err(RoomLookupError::RetryHtml);
    }
    let val: Value = serde_json::from_str(body).map_err(|_| RoomLookupError::RetryHtml)?;
    let Some(code) = val.get("statusCode").and_then(Value::as_i64) else {
        return Err(RoomLookupError::RetryHtml);
    };
    match code {
        0 => {}
        19881007 => {
            return Err(RoomLookupError::Definitive(format!(
                "TikTok user @{username} was not found."
            )))
        }
        _ => return Err(RoomLookupError::RetryHtml),
    }

    let room_id = val
        .pointer("/data/user/roomId")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .trim();
    if room_id.is_empty() || room_id == "0" {
        return Err(RoomLookupError::Definitive(format!(
            "@{username} is currently offline."
        )));
    }

    let live_room_status = val
        .pointer("/data/liveRoom/status")
        .and_then(Value::as_i64)
        .unwrap_or(0);
    let user_status = val
        .pointer("/data/user/status")
        .and_then(Value::as_i64)
        .unwrap_or(0);
    let stream_id = val
        .pointer("/data/liveRoom/streamId")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .trim();

    let stream_matches = active_stream_id
        .map(|s| !s.is_empty() && s == stream_id)
        .unwrap_or(false);

    if live_room_status == 2 || user_status == 2 || stream_matches {
        return Ok(room_id.to_string());
    }

    // Status appears stale/offline in api-live/user/room; verify directly against webcast check_alive.
    Err(RoomLookupError::CheckAlive(room_id.to_string()))
}

fn extract_room_id_from_html(html: &str) -> Option<String> {
    let needle = "\"roomId\":\"";
    let start = html.find(needle)? + needle.len();
    let rest = &html[start..];
    let end = rest.find('"')?;
    let cand = &rest[..end];
    if cand.len() >= 15 && cand.chars().all(|c| c.is_ascii_digit()) {
        if html.contains("\"status\":4") && !html.contains("\"status\":2") {
            return None;
        }
        Some(cand.to_string())
    } else {
        None
    }
}

fn build_ws_url(host: &str, room_id: &str) -> Result<String, String> {
    let mut url = Url::parse(&format!(
        "wss://{host}/webcast/im/ws_proxy/ws_reuse_supplement/"
    ))
    .map_err(|e| format!("WS URL error: {e}"))?;
    let rtt = format!("{:.3}", 100.0 + rand::thread_rng().gen_range(0.0..80.0));
    let hb_ms = HEARTBEAT_INTERVAL.as_millis().to_string();
    url.query_pairs_mut()
        .append_pair("version_code", "180800")
        .append_pair("device_platform", "web")
        .append_pair("cookie_enabled", "true")
        .append_pair("screen_width", "1920")
        .append_pair("screen_height", "1080")
        .append_pair("browser_language", "en-US")
        .append_pair("browser_platform", "Win32")
        .append_pair("browser_name", "Mozilla")
        .append_pair("browser_version", "5.0 (Windows)")
        .append_pair("browser_online", "true")
        .append_pair("tz_name", "UTC")
        .append_pair("app_name", "tiktok_web")
        .append_pair("sup_ws_ds_opt", "1")
        .append_pair("update_version_code", "2.0.0")
        .append_pair("compress", "gzip")
        .append_pair("webcast_language", "en")
        .append_pair("ws_direct", "1")
        .append_pair("aid", "1988")
        .append_pair("live_id", "12")
        .append_pair("app_language", "en")
        .append_pair("client_enter", "1")
        .append_pair("room_id", room_id)
        .append_pair("identity", "audience")
        .append_pair("history_comment_count", "6")
        .append_pair("last_rtt", &rtt)
        .append_pair("heartbeat_duration", &hb_ms)
        .append_pair("resp_content_type", "protobuf")
        .append_pair("did_rule", "3");
    Ok(url.into())
}

fn run_ws_session(
    host: &str,
    room_id: &str,
    ttwid: &str,
    stop: &AtomicBool,
    gen: u64,
    shared: &Arc<Mutex<ChatSharedState>>,
) -> Result<WsOutcome, String> {
    ensure_tls_provider();
    let ws_url = build_ws_url(host, room_id)?;

    let req = Request::builder()
        .method("GET")
        .uri(&ws_url)
        .header("Host", host)
        .header("Upgrade", "websocket")
        .header("Connection", "Upgrade")
        .header("Sec-WebSocket-Key", generate_key())
        .header("Sec-WebSocket-Version", "13")
        .header("User-Agent", WEB_UA)
        .header("Referer", "https://www.tiktok.com/")
        .header("Origin", "https://www.tiktok.com")
        .header("Accept-Language", "en-US,en;q=0.9")
        .header("Accept-Encoding", "gzip, deflate")
        .header("Cache-Control", "no-cache")
        .header("Cookie", format!("ttwid={ttwid}"))
        .body(())
        .map_err(|e| format!("WS request build error: {e}"))?;

    let (mut ws, _resp) = connect(req).map_err(|e| format!("WebSocket connection failed: {e}"))?;

    match ws.get_mut() {
        MaybeTlsStream::Plain(tcp) => {
            let _ = tcp.set_read_timeout(Some(READ_POLL_TIMEOUT));
        }
        MaybeTlsStream::Rustls(tls) => {
            let _ = tls.get_mut().set_read_timeout(Some(READ_POLL_TIMEOUT));
        }
        _ => {}
    }

    let room_u64: u64 = room_id
        .parse()
        .map_err(|_| "Invalid numeric room ID".to_string())?;

    ws.send(Message::Binary(encode_heartbeat_frame(room_u64)))
        .map_err(|e| format!("Failed to send heartbeat: {e}"))?;
    ws.send(Message::Binary(encode_enter_room_frame(room_u64 as i64)))
        .map_err(|e| format!("Failed to enter live room: {e}"))?;

    set_status(shared, "connected", None);
    push_event(
        shared,
        ChatEvent {
            kind: "system".to_string(),
            user: String::new(),
            handle: String::new(),
            avatar: String::new(),
            text: format!("Connected to live chat (room {room_id})."),
            count: 0,
            value: 0,
        },
    );

    let mut last_hb = Instant::now();
    let mut last_rx = Instant::now();

    while !should_stop(stop, gen) {
        if last_hb.elapsed() >= HEARTBEAT_INTERVAL {
            ws.send(Message::Binary(encode_heartbeat_frame(room_u64)))
                .map_err(|e| format!("Heartbeat failed: {e}"))?;
            last_hb = Instant::now();
        }

        if last_rx.elapsed() >= STALE_TIMEOUT {
            return Err("Connection timed out (no data received).".to_string());
        }

        match ws.read() {
            Ok(Message::Binary(bin)) => {
                last_rx = Instant::now();
                let frame = decode_push_frame(&bin);
                if frame.payload_type != "msg" || frame.payload.is_empty() {
                    continue;
                }
                let raw = decompress_if_gzip(&frame.payload);
                let resp = decode_webcast_response(&raw);

                if resp.needs_ack && !resp.internal_ext.is_empty() {
                    let ack = encode_ack_frame(frame.log_id, resp.internal_ext.as_bytes());
                    let _ = ws.send(Message::Binary(ack));
                }

                for msg in resp.messages {
                    if dispatch_webcast_message(&msg.msg_type, &msg.payload, shared) {
                        let _ = ws.close(None);
                        return Ok(WsOutcome::StreamEnded);
                    }
                }
            }
            Ok(Message::Ping(p)) => {
                last_rx = Instant::now();
                let _ = ws.send(Message::Pong(p));
            }
            Ok(Message::Pong(_)) | Ok(Message::Text(_)) | Ok(Message::Frame(_)) => {
                last_rx = Instant::now();
            }
            Ok(Message::Close(_)) => {
                return Err("Server closed the chat connection.".to_string());
            }
            Err(tungstenite::Error::Io(ref io_err))
                if io_err.kind() == ErrorKind::WouldBlock
                    || io_err.kind() == ErrorKind::TimedOut =>
            {
                continue;
            }
            Err(e) => {
                return Err(format!("Socket error: {e}"));
            }
        }
    }

    let _ = ws.close(None);
    Ok(WsOutcome::Stopped)
}

// ---------- Webcast Protobuf Wire Codec ----------

fn encode_push_frame(log_id: i64, payload_type: &str, payload: &[u8]) -> Vec<u8> {
    let mut w = ProtoWriter::new();
    w.write_int64(2, log_id);
    w.write_string(6, "pb");
    w.write_string(7, payload_type);
    w.write_bytes(8, payload);
    w.into_bytes()
}

fn encode_heartbeat_frame(room_id: u64) -> Vec<u8> {
    let mut inner = ProtoWriter::new();
    inner.write_uint64(1, room_id);
    encode_push_frame(0, "hb", &inner.into_bytes())
}

fn encode_enter_room_frame(room_id: i64) -> Vec<u8> {
    let mut inner = ProtoWriter::new();
    inner.write_int64(1, room_id);
    inner.write_int64(4, 12);
    inner.write_string(5, "audience");
    inner.write_string(9, "0");
    encode_push_frame(0, "im_enter_room", &inner.into_bytes())
}

fn encode_ack_frame(log_id: i64, internal_ext: &[u8]) -> Vec<u8> {
    encode_push_frame(log_id, "ack", internal_ext)
}

struct PushFrame {
    log_id: i64,
    payload_type: String,
    payload: Vec<u8>,
}

fn decode_push_frame(raw: &[u8]) -> PushFrame {
    let mut out = PushFrame {
        log_id: 0,
        payload_type: String::new(),
        payload: Vec::new(),
    };
    let mut r = ProtoReader::new(raw);
    while let Some((num, field)) = r.next_field() {
        match (num, field) {
            (2, WireField::Varint(v)) => out.log_id = v as i64,
            (7, WireField::Bytes(b)) => out.payload_type = bytes_to_string(b),
            (8, WireField::Bytes(b)) => out.payload = b.to_vec(),
            _ => {}
        }
    }
    out
}

fn decompress_if_gzip(data: &[u8]) -> Vec<u8> {
    if data.len() >= 2 && data[0] == 0x1F && data[1] == 0x8B {
        let mut dec = GzDecoder::new(data);
        let mut out = Vec::new();
        if dec.read_to_end(&mut out).is_ok() {
            return out;
        }
    }
    data.to_vec()
}

struct RawWebcastMessage {
    msg_type: String,
    payload: Vec<u8>,
}

struct WebcastResponseData {
    messages: Vec<RawWebcastMessage>,
    internal_ext: String,
    needs_ack: bool,
}

fn decode_webcast_response(raw: &[u8]) -> WebcastResponseData {
    let mut out = WebcastResponseData {
        messages: Vec::new(),
        internal_ext: String::new(),
        needs_ack: false,
    };
    let mut r = ProtoReader::new(raw);
    while let Some((num, field)) = r.next_field() {
        match (num, field) {
            (1, WireField::Bytes(msg_bytes)) => {
                let mut mr = ProtoReader::new(msg_bytes);
                let mut msg_type = String::new();
                let mut payload = Vec::new();
                while let Some((mnum, mf)) = mr.next_field() {
                    match (mnum, mf) {
                        (1, WireField::Bytes(b)) => msg_type = bytes_to_string(b),
                        (2, WireField::Bytes(b)) => payload = b.to_vec(),
                        _ => {}
                    }
                }
                if !msg_type.is_empty() {
                    out.messages.push(RawWebcastMessage { msg_type, payload });
                }
            }
            (5, WireField::Bytes(b)) => out.internal_ext = bytes_to_string(b),
            (9, WireField::Varint(v)) => out.needs_ack = v != 0,
            _ => {}
        }
    }
    out
}

#[derive(Default)]
struct DecodedUser {
    nickname: String,
    unique_id: String,
    avatar: String,
}

impl DecodedUser {
    fn display_name(&self) -> String {
        if !self.nickname.trim().is_empty() {
            self.nickname.trim().to_string()
        } else if !self.unique_id.trim().is_empty() {
            self.unique_id.trim().to_string()
        } else {
            "Viewer".to_string()
        }
    }
}

fn decode_user(raw: &[u8]) -> DecodedUser {
    let mut u = DecodedUser::default();
    let mut r = ProtoReader::new(raw);
    while let Some((num, field)) = r.next_field() {
        match (num, field) {
            (3, WireField::Bytes(b)) => u.nickname = bytes_to_string(b),
            (38, WireField::Bytes(b)) => u.unique_id = bytes_to_string(b),
            // avatarThumb: Image { repeated string url_list = 1 }
            (9, WireField::Bytes(b)) => {
                let mut img = ProtoReader::new(b);
                while let Some((n, f)) = img.next_field() {
                    if let (1, WireField::Bytes(url)) = (n, f) {
                        if u.avatar.is_empty() {
                            u.avatar = bytes_to_string(url);
                        }
                    }
                }
            }
            _ => {}
        }
    }
    u
}

fn dispatch_webcast_message(
    msg_type: &str,
    payload: &[u8],
    shared: &Arc<Mutex<ChatSharedState>>,
) -> bool {
    match msg_type {
        "WebcastChatMessage" => {
            let mut user = DecodedUser::default();
            let mut comment = String::new();
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                match (num, field) {
                    (2, WireField::Bytes(b)) => user = decode_user(b),
                    (3, WireField::Bytes(b)) => comment = bytes_to_string(b),
                    _ => {}
                }
            }
            let clean = comment.trim().to_string();
            if !clean.is_empty() {
                push_event(
                    shared,
                    ChatEvent {
                        kind: "chat".to_string(),
                        user: user.display_name(),
                        handle: user.unique_id,
                        avatar: user.avatar,
                        text: clean,
                        count: 1,
                        value: 0,
                    },
                );
            }
        }
        "WebcastGiftMessage" => {
            let mut user = DecodedUser::default();
            let mut repeat_count: i64 = 1;
            let mut combo_count: i64 = 0;
            let mut repeat_end: i64 = 0;
            let mut gift_name = String::new();
            let mut diamond_count: i64 = 0;
            let mut is_combo = false;

            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                match (num, field) {
                    (5, WireField::Varint(v)) => repeat_count = v as i64,
                    (6, WireField::Varint(v)) => combo_count = v as i64,
                    (7, WireField::Bytes(b)) => user = decode_user(b),
                    (9, WireField::Varint(v)) => repeat_end = v as i64,
                    (15, WireField::Bytes(gb)) => {
                        let mut gr = ProtoReader::new(gb);
                        while let Some((gnum, gf)) = gr.next_field() {
                            match (gnum, gf) {
                                (10, WireField::Varint(v)) => is_combo = v != 0,
                                (12, WireField::Varint(v)) => diamond_count = v as i64,
                                (16, WireField::Bytes(nb)) => gift_name = bytes_to_string(nb),
                                _ => {}
                            }
                        }
                    }
                    _ => {}
                }
            }

            if is_combo && repeat_end == 0 {
                return false;
            }
            let qty = repeat_count.max(combo_count).max(1);
            let label = if gift_name.trim().is_empty() {
                "Gift".to_string()
            } else {
                gift_name.trim().to_string()
            };
            push_event(
                shared,
                ChatEvent {
                    kind: "gift".to_string(),
                    user: user.display_name(),
                    handle: user.unique_id,
                    avatar: user.avatar,
                    text: label,
                    count: qty,
                    value: diamond_count * qty,
                },
            );
        }
        "WebcastRoomUserSeqMessage" => {
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                if let (3, WireField::Varint(v)) = (num, field) {
                    let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
                    st.viewer_count = v as i64;
                }
            }
        }
        "WebcastLikeMessage" => {
            let mut user = DecodedUser::default();
            let mut count: i64 = 0;
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                match (num, field) {
                    (2, WireField::Varint(v)) => count = v as i64,
                    (3, WireField::Varint(v)) => {
                        let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
                        if (v as i64) > st.total_likes {
                            st.total_likes = v as i64;
                        }
                    }
                    (5, WireField::Bytes(b)) => user = decode_user(b),
                    _ => {}
                }
            }
            // Who liked, for the top likes list.
            if count > 0 && (!user.unique_id.is_empty() || !user.nickname.is_empty()) {
                push_event(
                    shared,
                    ChatEvent {
                        kind: "like".to_string(),
                        user: user.display_name(),
                        handle: user.unique_id,
                        avatar: user.avatar,
                        text: "liked".to_string(),
                        count: count.min(10_000),
                        value: 0,
                    },
                );
            }
        }
        "WebcastMemberMessage" => {
            let mut user = DecodedUser::default();
            let mut member_count: i64 = 0;
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                match (num, field) {
                    (2, WireField::Bytes(b)) => user = decode_user(b),
                    (3, WireField::Varint(v)) => member_count = v as i64,
                    _ => {}
                }
            }
            if member_count > 0 {
                let mut st = shared.lock().unwrap_or_else(|e| e.into_inner());
                if st.viewer_count == 0 {
                    st.viewer_count = member_count;
                }
            }
            push_event(
                shared,
                ChatEvent {
                    kind: "join".to_string(),
                    user: user.display_name(),
                    handle: user.unique_id,
                    avatar: user.avatar,
                    text: "joined the live".to_string(),
                    count: 1,
                    value: 0,
                },
            );
        }
        "WebcastSocialMessage" => {
            let mut user = DecodedUser::default();
            let mut action: i64 = 0;
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                match (num, field) {
                    (2, WireField::Bytes(b)) => user = decode_user(b),
                    (4, WireField::Varint(v)) => action = v as i64,
                    _ => {}
                }
            }
            if action == 1 {
                push_event(
                    shared,
                    ChatEvent {
                        kind: "follow".to_string(),
                        user: user.display_name(),
                        handle: user.unique_id,
                        avatar: user.avatar,
                        text: "followed the host".to_string(),
                        count: 1,
                        value: 0,
                    },
                );
            } else if action == 3 {
                push_event(
                    shared,
                    ChatEvent {
                        kind: "share".to_string(),
                        user: user.display_name(),
                        handle: user.unique_id,
                        avatar: user.avatar,
                        text: "shared the live".to_string(),
                        count: 1,
                        value: 0,
                    },
                );
            }
        }
        "WebcastControlMessage" => {
            let mut r = ProtoReader::new(payload);
            while let Some((num, field)) = r.next_field() {
                if let (2, WireField::Varint(action)) = (num, field) {
                    if action == 3 || action == 4 {
                        return true;
                    }
                }
            }
        }
        _ => {}
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn decodes_chat_gift_and_viewer_count_proto_messages() {
        let shared = Arc::new(Mutex::new(ChatSharedState::default()));

        let mut user_w = ProtoWriter::new();
        user_w.write_string(3, "Budi");
        user_w.write_string(38, "budi_gg");
        let user_bytes = user_w.into_bytes();

        let mut chat_w = ProtoWriter::new();
        chat_w.write_bytes(2, &user_bytes);
        chat_w.write_string(3, "Halo bang semangat live!");
        assert!(!dispatch_webcast_message(
            "WebcastChatMessage",
            &chat_w.into_bytes(),
            &shared
        ));

        let mut gd = ProtoWriter::new();
        gd.write_uint64(10, 1);
        gd.write_uint64(12, 1);
        gd.write_string(16, "Rose");
        let mut gift_w = ProtoWriter::new();
        gift_w.write_uint64(5, 5);
        gift_w.write_bytes(7, &user_bytes);
        gift_w.write_uint64(9, 1);
        gift_w.write_bytes(15, &gd.into_bytes());
        assert!(!dispatch_webcast_message(
            "WebcastGiftMessage",
            &gift_w.into_bytes(),
            &shared
        ));

        let mut seq_w = ProtoWriter::new();
        seq_w.write_uint64(3, 128);
        assert!(!dispatch_webcast_message(
            "WebcastRoomUserSeqMessage",
            &seq_w.into_bytes(),
            &shared
        ));

        let mut ctrl_w = ProtoWriter::new();
        ctrl_w.write_uint64(2, 3);
        assert!(dispatch_webcast_message(
            "WebcastControlMessage",
            &ctrl_w.into_bytes(),
            &shared
        ));

        let st = shared.lock().unwrap();
        assert_eq!(st.viewer_count, 128);
        assert_eq!(st.events.len(), 2);
        assert_eq!(st.events[0].kind, "chat");
        assert_eq!(st.events[0].user, "Budi");
        assert_eq!(st.events[0].text, "Halo bang semangat live!");
        assert_eq!(st.events[1].kind, "gift");
        assert_eq!(st.events[1].text, "Rose");
        assert_eq!(st.events[1].count, 5);
        assert_eq!(st.events[1].value, 5);
    }

    #[test]
    fn rustls_default_crypto_provider_is_installed_for_websocket_tls() {
        ensure_tls_provider();
        assert!(rustls::crypto::CryptoProvider::get_default().is_some());
        let _ = rustls::ClientConfig::builder();
    }

    #[test]
    fn resolves_live_room_via_status_stream_id_and_check_alive() {
        let stale_matching = r#"{"statusCode":0,"data":{"user":{"roomId":"7722898559809014548","status":4},"liveRoom":{"status":4,"streamId":"1561822173167878236"}}}"#;
        assert_eq!(
            parse_room_id_json("gixs007", 200, stale_matching, Some("1561822173167878236")).ok(),
            Some("7722898559809014548".to_string())
        );
        assert!(matches!(
            parse_room_id_json("gixs007", 200, stale_matching, Some("other_stream")),
            Err(RoomLookupError::CheckAlive(ref id)) if id == "7722898559809014548"
        ));

        let user_live_only = r#"{"statusCode":0,"data":{"user":{"roomId":"7722898559809014548","status":2},"liveRoom":{"status":0,"streamId":""}}}"#;
        assert_eq!(
            parse_room_id_json("gixs007", 200, user_live_only, None).ok(),
            Some("7722898559809014548".to_string())
        );

        let alive_json = r#"{"data":[{"alive":true,"room_id":7722898559809014548,"room_id_str":"7722898559809014548"}],"status_code":0}"#;
        assert!(parse_check_alive_json(alive_json, "7722898559809014548"));
        let dead_json = r#"{"data":[{"alive":false,"room_id":7722898559809014548,"room_id_str":"7722898559809014548"}],"status_code":0}"#;
        assert!(!parse_check_alive_json(dead_json, "7722898559809014548"));
    }
}

#[cfg(test)]
mod avatar_tests {
    use super::decode_user;

    #[test]
    fn decodes_first_avatar_url_and_nickname() {
        // User { nickname(3): "Ana", avatarThumb(9): Image { url_list(1): "u1", url_list(1): "u2" } }
        let raw = [0x1a, 3, b'A', b'n', b'a', 0x4a, 8, 0x0a, 2, b'u', b'1', 0x0a, 2, b'u', b'2'];
        let user = decode_user(&raw);
        assert_eq!(user.nickname, "Ana");
        assert_eq!(user.avatar, "u1");
    }
}
