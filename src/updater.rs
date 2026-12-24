use crate::ingest_api::pooled_http_client;
use reqwest::header::{ACCEPT, USER_AGENT};
use serde::{Deserialize, Serialize};
use std::time::Duration;
use url::Url;

pub const CURRENT_VERSION: &str = env!("CARGO_PKG_VERSION");
pub const RELEASES_API_URL: &str =
    "https://api.github.com/repos/sergioregar/TikLite/releases/latest";
pub const FALLBACK_RELEASES_URL: &str = "https://github.com/sergioregar/TikLite/releases/latest";
const ALLOWED_RELEASE_PATH_PREFIX: &str = "/sergioregar/TikLite/releases/";
const MAX_NOTES_CHARS: usize = 1200;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct UpdateInfo {
    pub current_version: String,
    pub latest_version: String,
    pub has_update: bool,
    pub skipped: bool,
    pub download_url: String,
    pub release_url: String,
    pub notes: String,
}

#[derive(Debug, Deserialize)]
struct GitHubAsset {
    #[serde(default)]
    name: String,
    #[serde(default)]
    browser_download_url: String,
}

#[derive(Debug, Deserialize)]
struct GitHubRelease {
    #[serde(default)]
    tag_name: String,
    #[serde(default)]
    html_url: String,
    #[serde(default)]
    body: String,
    #[serde(default)]
    draft: bool,
    #[serde(default)]
    prerelease: bool,
    #[serde(default)]
    assets: Vec<GitHubAsset>,
}

/// Parses a stable SemVer string (e.g. "v1.0.1", "1.2.0", "1.0") into (major, minor, patch).
/// Returns None for pre-release versions (e.g. "1.0.1-beta.1") or malformed strings.
pub fn parse_stable_semver(raw: &str) -> Option<(u64, u64, u64)> {
    let trimmed = raw.trim();
    let no_v = trimmed
        .strip_prefix('v')
        .or_else(|| trimmed.strip_prefix('V'))
        .unwrap_or(trimmed);

    // Strip optional build metadata (+...)
    let core = no_v.split('+').next().unwrap_or("");
    // Reject pre-release tags (-alpha, -beta, -rc, etc.)
    if core.is_empty() || core.contains('-') {
        return None;
    }

    let mut parts = core.split('.');
    let major = parts.next()?.parse::<u64>().ok()?;
    let minor = parts.next().unwrap_or("0").parse::<u64>().ok()?;
    let patch = parts.next().unwrap_or("0").parse::<u64>().ok()?;
    if parts.next().is_some() {
        return None;
    }
    Some((major, minor, patch))
}

pub fn normalize_version(raw: &str) -> String {
    let trimmed = raw.trim();
    trimmed
        .strip_prefix('v')
        .or_else(|| trimmed.strip_prefix('V'))
        .unwrap_or(trimmed)
        .to_string()
}

pub fn is_newer_version(current: &str, candidate: &str) -> bool {
    match (parse_stable_semver(current), parse_stable_semver(candidate)) {
        (Some(cur), Some(cand)) => cand > cur,
        _ => false,
    }
}

/// Strict allowlist check ensuring update links can only ever point to TikLite's GitHub Releases.
pub fn validate_release_url(raw: &str) -> Option<String> {
    let parsed = Url::parse(raw.trim()).ok()?;
    if parsed.scheme() != "https" {
        return None;
    }
    if parsed.host_str() != Some("github.com") {
        return None;
    }
    if !parsed.path().starts_with(ALLOWED_RELEASE_PATH_PREFIX) {
        return None;
    }
    Some(parsed.into())
}

fn trim_notes(body: &str) -> String {
    let normalized = body.replace("\r\n", "\n").trim().to_string();
    if normalized.chars().count() <= MAX_NOTES_CHARS {
        return normalized;
    }
    let truncated: String = normalized.chars().take(MAX_NOTES_CHARS).collect();
    format!("{}...", truncated.trim_end())
}

fn parse_release_payload(
    json_body: &str,
    current_version: &str,
    skipped_version: Option<&str>,
) -> Result<UpdateInfo, String> {
    let release: GitHubRelease =
        serde_json::from_str(json_body).map_err(|e| format!("Invalid release JSON: {e}"))?;

    let latest_version = normalize_version(&release.tag_name);
    let release_url = validate_release_url(&release.html_url)
        .unwrap_or_else(|| FALLBACK_RELEASES_URL.to_string());

    // Pick the best release asset for the current OS, falling back to the release page.
    #[cfg(target_os = "windows")]
    let installer_url = release
        .assets
        .iter()
        .find(|a| {
            let lower = a.name.to_ascii_lowercase();
            lower.ends_with(".exe") && lower.contains("setup")
        })
        .or_else(|| {
            release
                .assets
                .iter()
                .find(|a| a.name.to_ascii_lowercase().ends_with(".exe"))
        })
        .and_then(|a| validate_release_url(&a.browser_download_url));

    #[cfg(target_os = "linux")]
    let installer_url = release
        .assets
        .iter()
        .find(|a| a.name.to_ascii_lowercase().ends_with(".deb"))
        .or_else(|| {
            release.assets.iter().find(|a| {
                let lower = a.name.to_ascii_lowercase();
                lower.contains("linux") && lower.ends_with(".tar.gz")
            })
        })
        .and_then(|a| validate_release_url(&a.browser_download_url));

    #[cfg(not(any(target_os = "windows", target_os = "linux")))]
    let installer_url: Option<String> = None;

    let download_url = installer_url.unwrap_or_else(|| release_url.clone());

    let has_update =
        !release.draft && !release.prerelease && is_newer_version(current_version, &latest_version);

    let skipped = has_update
        && skipped_version
            .map(|s| normalize_version(s).eq_ignore_ascii_case(&latest_version))
            .unwrap_or(false);

    Ok(UpdateInfo {
        current_version: normalize_version(current_version),
        latest_version,
        has_update,
        skipped,
        download_url,
        release_url,
        notes: trim_notes(&release.body),
    })
}

pub fn check_latest_release(skipped_version: Option<&str>) -> Result<UpdateInfo, String> {
    let resp = pooled_http_client()
        .get(RELEASES_API_URL)
        .timeout(Duration::from_secs(8))
        .header(USER_AGENT, format!("TikLite/{CURRENT_VERSION}"))
        .header(ACCEPT, "application/vnd.github+json")
        .send()
        .map_err(|e| format!("Update check request failed: {e}"))?;

    let status = resp.status();
    let text = resp
        .text()
        .map_err(|e| format!("Failed to read update response: {e}"))?;

    if !status.is_success() {
        return Err(format!("GitHub API returned HTTP {}", status.as_u16()));
    }

    parse_release_payload(&text, CURRENT_VERSION, skipped_version)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compares_stable_semver_versions_accurately() {
        assert!(is_newer_version("1.0.0", "1.0.1"));
        assert!(is_newer_version("1.0.0", "v1.1.0"));
        assert!(is_newer_version("1.2.0", "1.10.0"));
        assert!(!is_newer_version("1.0.0", "1.0.0"));
        assert!(!is_newer_version("1.0.1", "1.0.0"));
        assert!(!is_newer_version("1.0.0", "1.0.1-beta.1"));
        assert!(!is_newer_version("1.0.0", "not-a-version"));
    }

    #[test]
    fn enforces_strict_github_release_url_allowlist() {
        assert!(validate_release_url(
            "https://github.com/sergioregar/TikLite/releases/download/v1.0.1/TikLite-1.0.1-OBS33-Setup.exe"
        )
        .is_some());
        assert!(validate_release_url(
            "https://github.com/sergioregar/TikLite/releases/tag/v1.0.1"
        )
        .is_some());
        assert!(validate_release_url("http://github.com/sergioregar/TikLite/releases/latest").is_none());
        assert!(validate_release_url("https://evil.example.com/sergioregar/TikLite/releases/Setup.exe").is_none());
        assert!(validate_release_url("https://github.com/someoneelse/TikLite/releases/latest").is_none());
        assert!(validate_release_url("javascript:alert(1)").is_none());
    }

    #[test]
    fn parses_release_and_picks_setup_exe_and_respects_skip() {
        let sample = r#"{
            "tag_name": "v1.0.1",
            "html_url": "https://github.com/sergioregar/TikLite/releases/tag/v1.0.1",
            "body": "Bug fixes and faster startup.",
            "draft": false,
            "prerelease": false,
            "assets": [
                {
                    "name": "TikLite-1.0.1-OBS33-win64.zip",
                    "browser_download_url": "https://github.com/sergioregar/TikLite/releases/download/v1.0.1/TikLite-1.0.1-OBS33-win64.zip"
                },
                {
                    "name": "TikLite-1.0.1-OBS33-Setup.exe",
                    "browser_download_url": "https://github.com/sergioregar/TikLite/releases/download/v1.0.1/TikLite-1.0.1-OBS33-Setup.exe"
                },
                {
                    "name": "TikLite-1.0.1-ubuntu-x86_64.deb",
                    "browser_download_url": "https://github.com/sergioregar/TikLite/releases/download/v1.0.1/TikLite-1.0.1-ubuntu-x86_64.deb"
                }
            ]
        }"#;

        let info = parse_release_payload(sample, "1.0.0", None).unwrap();
        assert!(info.has_update);
        assert!(!info.skipped);
        assert_eq!(info.latest_version, "1.0.1");
        #[cfg(target_os = "windows")]
        assert!(info.download_url.ends_with("TikLite-1.0.1-OBS33-Setup.exe"));
        #[cfg(target_os = "linux")]
        assert!(info.download_url.ends_with("TikLite-1.0.1-ubuntu-x86_64.deb"));
        assert_eq!(info.notes, "Bug fixes and faster startup.");

        let skipped = parse_release_payload(sample, "1.0.0", Some("v1.0.1")).unwrap();
        assert!(skipped.has_update);
        assert!(skipped.skipped);

        let same = parse_release_payload(sample, "1.0.1", None).unwrap();
        assert!(!same.has_update);
    }
}
