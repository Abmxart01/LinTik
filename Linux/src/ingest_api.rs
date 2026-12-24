use reqwest::blocking::{multipart, Client};
use reqwest::header::{HeaderValue, AUTHORIZATION, USER_AGENT};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};
use thiserror::Error;
use url::Url;

pub const DEFAULT_API_ROOT: &str = "https://streamlabs.com/api/v5/slobs/tiktok";
pub const CLIENT_USER_AGENT: &str = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) StreamlabsDesktop/1.22.6 Chrome/122.0.6261.156 Electron/29.3.1 Safari/537.36";

const CATEGORY_CACHE_TTL: Duration = Duration::from_secs(300);
const CATEGORY_CACHE_MAX_ENTRIES: usize = 64;

static SHARED_CLIENT: OnceLock<Client> = OnceLock::new();
static CATEGORY_CACHE: OnceLock<Mutex<HashMap<String, (Instant, Vec<CategoryEntry>)>>> =
    OnceLock::new();

/// Single pooled blocking HTTP client shared across the entire TikLite runtime so TLS sessions
/// and keep-alive sockets are reused across searches, status checks, and broadcast calls.
pub fn pooled_http_client() -> &'static Client {
    SHARED_CLIENT.get_or_init(|| {
        Client::builder()
            .pool_max_idle_per_host(4)
            .pool_idle_timeout(Duration::from_secs(90))
            .tcp_keepalive(Duration::from_secs(30))
            .connect_timeout(Duration::from_secs(10))
            .timeout(Duration::from_secs(25))
            .build()
            .expect("HTTP client pool initialization")
    })
}

fn category_cache() -> &'static Mutex<HashMap<String, (Instant, Vec<CategoryEntry>)>> {
    CATEGORY_CACHE.get_or_init(|| Mutex::new(HashMap::new()))
}

pub fn clear_category_cache() {
    if let Ok(mut map) = category_cache().lock() {
        map.clear();
    }
}

#[derive(Debug, Error)]
pub enum ApiFailure {
    #[error("No account is connected")]
    MissingCredential,
    #[error("Network request failed: {0}")]
    Transport(#[from] reqwest::Error),
    #[error("Service error: {message}")]
    Remote { message: String, retryable: bool },
}

impl ApiFailure {
    pub fn permanent(message: impl Into<String>) -> Self {
        Self::Remote {
            message: message.into(),
            retryable: false,
        }
    }

    pub fn from_status(status: u16, message: impl Into<String>) -> Self {
        let retryable = status == 408 || status == 429 || (500..=599).contains(&status);
        Self::Remote {
            message: message.into(),
            retryable,
        }
    }

    pub fn is_retryable(&self) -> bool {
        match self {
            ApiFailure::Transport(_) => true,
            ApiFailure::Remote { retryable, .. } => *retryable,
            ApiFailure::MissingCredential => false,
        }
    }
}

pub fn sanitize_response_excerpt(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return "Empty server response".to_string();
    }
    let lower = trimmed.to_ascii_lowercase();
    if lower.contains("<!doctype") || lower.contains("<html") || lower.contains("<body") {
        return "Temporary server error page returned (possible outage or rate limit).".to_string();
    }
    let flat: String = trimmed
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect();
    if flat.chars().count() > 220 {
        let head: String = flat.chars().take(220).collect();
        format!("{head}...")
    } else {
        flat
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct CreatorStatus {
    pub handle: String,
    pub application_state: String,
    pub eligible: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct CategoryEntry {
    pub title: String,
    pub id: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct BroadcastSession {
    pub session_id: String,
    pub ingest_url: String,
    pub stream_key: String,
}

pub struct IngestGateway {
    api_root: String,
    auth_header: HeaderValue,
    timeout: Duration,
}

impl IngestGateway {
    pub fn new(credential: &str) -> Result<Self, ApiFailure> {
        Self::with_options(credential, DEFAULT_API_ROOT, 25)
    }

    pub fn with_timeout(credential: &str, timeout_secs: u64) -> Result<Self, ApiFailure> {
        Self::with_options(credential, DEFAULT_API_ROOT, timeout_secs.clamp(2, 45))
    }

    pub fn with_options(
        credential: &str,
        api_root: &str,
        timeout_secs: u64,
    ) -> Result<Self, ApiFailure> {
        let clean = credential.trim();
        if clean.is_empty() {
            return Err(ApiFailure::MissingCredential);
        }
        let auth_header = HeaderValue::from_str(&format!("Bearer {clean}"))
            .map_err(|e| ApiFailure::permanent(format!("Invalid credential format: {e}")))?;

        Ok(Self {
            api_root: api_root.trim_end_matches('/').to_string(),
            auth_header,
            timeout: Duration::from_secs(timeout_secs),
        })
    }

    pub fn fetch_creator_status(&self) -> Result<CreatorStatus, ApiFailure> {
        let url = format!("{}/info", self.api_root);
        let resp = pooled_http_client()
            .get(&url)
            .timeout(self.timeout)
            .header(USER_AGENT, CLIENT_USER_AGENT)
            .header(AUTHORIZATION, self.auth_header.clone())
            .send()?;

        let code = resp.status();
        let body = resp.text()?;
        let val = parse_json_or_error(code.as_u16(), &body)?;
        if !code.is_success() {
            return Err(remote_error(code.as_u16(), &val, &body));
        }
        Ok(decode_creator_status(&val))
    }

    /// Cached category search (capped at 25 chars as required by upstream endpoint).
    pub fn query_categories(&self, query: &str) -> Result<Vec<CategoryEntry>, ApiFailure> {
        let trimmed = query.trim();
        if trimmed.is_empty() {
            return Ok(Vec::new());
        }

        let truncated: String = trimmed.chars().take(25).collect();
        let cache_key = format!("{}|{}", self.api_root, truncated.to_ascii_lowercase());

        if let Ok(mut cache) = category_cache().lock() {
            if let Some((stored_at, entries)) = cache.get(&cache_key) {
                if stored_at.elapsed() < CATEGORY_CACHE_TTL {
                    return Ok(entries.clone());
                }
                cache.remove(&cache_key);
            }
        }

        let mut url = Url::parse(&format!("{}/info", self.api_root))
            .map_err(|e| ApiFailure::permanent(e.to_string()))?;
        url.query_pairs_mut().append_pair("category", &truncated);

        let resp = pooled_http_client()
            .get(url)
            .timeout(self.timeout)
            .header(USER_AGENT, CLIENT_USER_AGENT)
            .header(AUTHORIZATION, self.auth_header.clone())
            .send()?;

        let code = resp.status();
        let body = resp.text()?;
        let val = parse_json_or_error(code.as_u16(), &body)?;
        if !code.is_success() {
            return Err(remote_error(code.as_u16(), &val, &body));
        }

        let entries = decode_categories(&val);
        if let Ok(mut cache) = category_cache().lock() {
            if cache.len() >= CATEGORY_CACHE_MAX_ENTRIES {
                cache.retain(|_, (ts, _)| ts.elapsed() < CATEGORY_CACHE_TTL);
                if cache.len() >= CATEGORY_CACHE_MAX_ENTRIES {
                    cache.clear();
                }
            }
            cache.insert(cache_key, (Instant::now(), entries.clone()));
        }

        Ok(entries)
    }

    pub fn lookup_cached_category_id(&self, category_title: &str) -> Option<String> {
        let needle = category_title.trim();
        if needle.is_empty() || needle.eq_ignore_ascii_case("Other") {
            return Some(String::new());
        }
        let truncated: String = needle.chars().take(25).collect();
        let cache_key = format!("{}|{}", self.api_root, truncated.to_ascii_lowercase());
        if let Ok(cache) = category_cache().lock() {
            if let Some((ts, entries)) = cache.get(&cache_key) {
                if ts.elapsed() < CATEGORY_CACHE_TTL {
                    for entry in entries {
                        if entry.title.trim().eq_ignore_ascii_case(needle) {
                            return Some(entry.id.clone());
                        }
                    }
                }
            }
        }
        None
    }

    pub fn create_broadcast(
        &self,
        title: &str,
        category_id: &str,
        mature_audience: bool,
    ) -> Result<BroadcastSession, ApiFailure> {
        let url = format!("{}/stream/start", self.api_root);
        let form = multipart::Form::new()
            .text("title", title.trim().to_string())
            .text("device_platform", "win32")
            .text("category", category_id.trim().to_string())
            .text("audience_type", if mature_audience { "1" } else { "0" });

        let resp = pooled_http_client()
            .post(&url)
            .timeout(self.timeout)
            .header(USER_AGENT, CLIENT_USER_AGENT)
            .header(AUTHORIZATION, self.auth_header.clone())
            .multipart(form)
            .send()?;

        let code = resp.status();
        let body = resp.text()?;
        let val = parse_json_or_error(code.as_u16(), &body)?;
        if !code.is_success() {
            return Err(remote_error(code.as_u16(), &val, &body));
        }

        let session_id = scalar_to_string(val.get("id"));
        let ingest_url = val
            .get("rtmp")
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_string();
        let stream_key = val
            .get("key")
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_string();

        if session_id.is_empty() || ingest_url.is_empty() || stream_key.is_empty() {
            return Err(remote_error(code.as_u16(), &val, &body));
        }

        Ok(BroadcastSession {
            session_id,
            ingest_url,
            stream_key,
        })
    }

    pub fn close_broadcast(&self, session_id: &str) -> Result<(), ApiFailure> {
        let sid = session_id.trim();
        if sid.is_empty() {
            return Ok(());
        }

        let mut url =
            Url::parse(&self.api_root).map_err(|e| ApiFailure::permanent(e.to_string()))?;
        {
            let mut segs = url
                .path_segments_mut()
                .map_err(|_| ApiFailure::permanent("Malformed API endpoint"))?;
            segs.push("stream");
            segs.push(sid);
            segs.push("end");
        }

        let resp = pooled_http_client()
            .post(url)
            .timeout(self.timeout)
            .header(USER_AGENT, CLIENT_USER_AGENT)
            .header(AUTHORIZATION, self.auth_header.clone())
            .send()?;

        let code = resp.status();
        let body = resp.text()?;
        let val = parse_json_or_error(code.as_u16(), &body)?;

        if let Some(ok) = val.get("success").and_then(Value::as_bool) {
            return if ok {
                Ok(())
            } else {
                Err(remote_error(code.as_u16(), &val, &body))
            };
        }

        if code.is_success() {
            Ok(())
        } else {
            Err(remote_error(code.as_u16(), &val, &body))
        }
    }
}

fn parse_json_or_error(status: u16, body: &str) -> Result<Value, ApiFailure> {
    serde_json::from_str(body).map_err(|_| {
        ApiFailure::from_status(
            status,
            format!("HTTP {status}: {}", sanitize_response_excerpt(body)),
        )
    })
}

fn remote_error(status: u16, val: &Value, body: &str) -> ApiFailure {
    for field in ["message", "error", "error_description", "reason"] {
        if let Some(msg) = val.get(field).and_then(Value::as_str) {
            if !msg.trim().is_empty() {
                return ApiFailure::from_status(status, sanitize_response_excerpt(msg));
            }
        }
    }
    ApiFailure::from_status(
        status,
        format!("HTTP {status}: {}", sanitize_response_excerpt(body)),
    )
}

fn scalar_to_string(v: Option<&Value>) -> String {
    match v {
        Some(Value::String(s)) => s.clone(),
        Some(Value::Number(n)) => n.to_string(),
        _ => String::new(),
    }
}

pub fn decode_creator_status(val: &Value) -> CreatorStatus {
    let handle = val
        .get("user")
        .and_then(|u| u.get("username"))
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .unwrap_or("Unknown")
        .to_string();

    let application_state = val
        .get("application_status")
        .and_then(|s| s.get("status"))
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .unwrap_or("Unknown")
        .to_string();

    let eligible = val
        .get("can_be_live")
        .and_then(Value::as_bool)
        .unwrap_or(false);

    CreatorStatus {
        handle,
        application_state,
        eligible,
    }
}

pub fn decode_categories(val: &Value) -> Vec<CategoryEntry> {
    let mut list = Vec::new();
    if let Some(arr) = val.get("categories").and_then(Value::as_array) {
        for item in arr {
            if let Some(title) = item.get("full_name").and_then(Value::as_str) {
                list.push(CategoryEntry {
                    title: title.to_string(),
                    id: scalar_to_string(item.get("game_mask_id")),
                });
            }
        }
    }
    list.push(CategoryEntry {
        title: "Other".to_string(),
        id: String::new(),
    });
    list
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Read, Write};
    use std::net::TcpListener;
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::Arc;
    use std::thread;

    #[test]
    fn category_search_uses_in_memory_cache_on_repeat() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let hits = Arc::new(AtomicUsize::new(0));
        let hits_srv = hits.clone();

        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            hits_srv.fetch_add(1, Ordering::SeqCst);
            let mut buf = [0u8; 2048];
            let _ = stream.read(&mut buf);
            let body = r#"{"categories":[{"full_name":"Path of Exile 2","game_mask_id":"poe2_88"}]}"#;
            let resp = format!(
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                body.len(),
                body
            );
            stream.write_all(resp.as_bytes()).unwrap();
        });

        let gw = IngestGateway::with_options("tok_cache", &format!("http://{addr}"), 5).unwrap();
        let first = gw.query_categories("Path of Exile 2").unwrap();
        let second = gw.query_categories("path of exile 2").unwrap();
        assert_eq!(first.len(), 2);
        assert_eq!(first, second);
        assert_eq!(gw.lookup_cached_category_id("Path of Exile 2").as_deref(), Some("poe2_88"));
        assert_eq!(hits.load(Ordering::SeqCst), 1);
        server.join().unwrap();
    }

    #[test]
    fn creates_and_closes_broadcast_and_rejects_false_success() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();

        let server = thread::spawn(move || {
            for step in 0..3 {
                let (mut stream, _) = listener.accept().unwrap();
                let mut buf = [0u8; 4096];
                let n = stream.read(&mut buf).unwrap();
                let req = String::from_utf8_lossy(&buf[..n]);
                let body = match step {
                    0 => {
                        assert!(req.contains("POST /stream/start"));
                        r#"{"id":"bc_55","rtmp":"rtmps://ingest.test/live","key":"k_secret"}"#
                    }
                    1 => {
                        assert!(req.contains("POST /stream/bc_55/end"));
                        r#"{"success":true}"#
                    }
                    _ => r#"{"success":false,"message":"Already ended"}"#,
                };
                let resp = format!(
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                    body.len(),
                    body
                );
                stream.write_all(resp.as_bytes()).unwrap();
            }
        });

        let gw = IngestGateway::with_options("tok_live", &format!("http://{addr}"), 5).unwrap();
        let session = gw.create_broadcast("Chill Stream", "123", true).unwrap();
        assert_eq!(session.session_id, "bc_55");
        assert_eq!(session.ingest_url, "rtmps://ingest.test/live");
        gw.close_broadcast(&session.session_id).unwrap();
        let err = gw.close_broadcast("bc_55").unwrap_err();
        assert!(err.to_string().contains("Already ended"));
        assert!(!err.is_retryable());
        server.join().unwrap();
    }

    #[test]
    fn html_error_and_retryable_status_classification() {
        assert!(sanitize_response_excerpt("<html><body>502</body></html>").contains("outage"));
        assert!(ApiFailure::from_status(429, "limit").is_retryable());
        assert!(ApiFailure::from_status(503, "down").is_retryable());
        assert!(!ApiFailure::from_status(401, "expired").is_retryable());
    }
}
