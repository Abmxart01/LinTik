use serde::{Deserialize, Serialize};
use std::fs::{self, File};
use std::io::Write;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Duration;

const WIN_DPAPI_PREFIX: &str = "win-dpapi:v1:";
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
pub struct BroadcastDraft {
    #[serde(default)]
    pub title: String,
    #[serde(default)]
    pub category_title: String,
    #[serde(default)]
    pub category_id: String,
    #[serde(default)]
    pub mature_audience: bool,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
pub struct BroadcastPreset {
    pub name: String,
    #[serde(default)]
    pub title: String,
    #[serde(default)]
    pub category_title: String,
    #[serde(default)]
    pub category_id: String,
    #[serde(default)]
    pub mature_audience: bool,
}

/// Native TikLite persistent profile (schema v2) for Linux.
/// Stored with owner-only 0600 permissions inside the user's OBS config directory.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct TikLiteProfile {
    #[serde(default = "schema_v2")]
    pub schema_version: u32,
    #[serde(default)]
    pub credential: String,
    #[serde(default)]
    pub draft: BroadcastDraft,
    #[serde(default)]
    pub presets: Vec<BroadcastPreset>,
    #[serde(default)]
    pub orphaned_broadcast_id: Option<String>,
    #[serde(default)]
    pub skipped_update_version: Option<String>,
}

fn schema_v2() -> u32 {
    2
}

impl Default for TikLiteProfile {
    fn default() -> Self {
        Self {
            schema_version: schema_v2(),
            credential: String::new(),
            draft: BroadcastDraft::default(),
            presets: Vec::new(),
            orphaned_broadcast_id: None,
            skipped_update_version: None,
        }
    }
}

impl TikLiteProfile {
    pub fn default_storage_path() -> PathBuf {
        if let Ok(xdg) = std::env::var("XDG_CONFIG_HOME") {
            if !xdg.trim().is_empty() {
                return PathBuf::from(xdg)
                    .join("obs-studio")
                    .join("plugin_config")
                    .join("tiklite")
                    .join("profile.json");
            }
        }
        if let Ok(home) = std::env::var("HOME") {
            if !home.trim().is_empty() {
                return PathBuf::from(home)
                    .join(".config")
                    .join("obs-studio")
                    .join("plugin_config")
                    .join("tiklite")
                    .join("profile.json");
            }
        }
        PathBuf::from("tiklite-profile.json")
    }

    pub fn load(path: &Path) -> Self {
        let Ok(text) = fs::read_to_string(path) else {
            return Self::default();
        };

        let Ok(mut profile) = serde_json::from_str::<TikLiteProfile>(&text) else {
            backup_with_suffix(path, ".corrupt");
            return Self::default();
        };

        profile.schema_version = schema_v2();
        if profile.credential.starts_with(WIN_DPAPI_PREFIX) {
            // Reject Windows DPAPI ciphertext if a Windows profile.json was copied onto Linux.
            backup_with_suffix(path, ".win-backup");
            profile.credential.clear();
        }
        profile
    }

    pub fn save(&self, path: &Path) -> Result<(), std::io::Error> {
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }

        let mut disk_copy = self.clone();
        disk_copy.schema_version = schema_v2();

        let payload = serde_json::to_string_pretty(&disk_copy)
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::Other, e))?;

        let pid = std::process::id();
        let seq = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let mut tmp_os = path.as_os_str().to_os_string();
        tmp_os.push(format!(".{pid}.{seq}.tmp"));
        let tmp_path = PathBuf::from(tmp_os);

        {
            let mut file = File::create(&tmp_path)?;
            let _ = file.set_permissions(fs::Permissions::from_mode(0o600));
            file.write_all(payload.as_bytes())?;
            let _ = file.sync_all();
        }

        let mut last_error = None;
        for attempt in 0..4 {
            match fs::rename(&tmp_path, path) {
                Ok(()) => return Ok(()),
                Err(err) => {
                    last_error = Some(err);
                    if attempt < 3 {
                        std::thread::sleep(Duration::from_millis(25));
                    }
                }
            }
        }

        let _ = fs::remove_file(&tmp_path);
        Err(last_error.unwrap_or_else(|| {
            std::io::Error::new(std::io::ErrorKind::Other, "Atomic profile replacement failed")
        }))
    }
}

fn backup_with_suffix(path: &Path, suffix: &str) {
    let mut dst = path.as_os_str().to_os_string();
    dst.push(suffix);
    let _ = fs::copy(path, PathBuf::from(dst));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn saves_v2_profile_with_0600_permissions_and_presets() {
        let dir = std::env::temp_dir().join("tiklite_linux_vault_v2_test");
        let _ = fs::remove_dir_all(&dir);
        let path = dir.join("profile.json");

        let profile = TikLiteProfile {
            schema_version: 2,
            credential: "secret_token_987654".into(),
            draft: BroadcastDraft {
                title: "Ranked Climb".into(),
                category_title: "League of Legends".into(),
                category_id: "lol_id_1".into(),
                mature_audience: true,
            },
            presets: vec![BroadcastPreset {
                name: "PoE2".into(),
                title: "Mapping T16".into(),
                category_title: "Path of Exile 2".into(),
                category_id: "poe2_id".into(),
                mature_audience: false,
            }],
            orphaned_broadcast_id: Some("room_42".into()),
            skipped_update_version: Some("1.0.1".into()),
        };

        profile.save(&path).unwrap();
        let mode = fs::metadata(&path).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode, 0o600);

        let loaded = TikLiteProfile::load(&path);
        assert_eq!(loaded, profile);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn backs_up_corrupt_and_windows_dpapi_profiles() {
        let dir = std::env::temp_dir().join("tiklite_linux_vault_corrupt_test");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();

        let corrupt_path = dir.join("bad.json");
        fs::write(&corrupt_path, "{not valid").unwrap();
        let fallback = TikLiteProfile::load(&corrupt_path);
        assert_eq!(fallback, TikLiteProfile::default());
        assert!(dir.join("bad.json.corrupt").exists());

        let win_dpapi = dir.join("win_cred.json");
        fs::write(
            &win_dpapi,
            r#"{"schema_version":2,"credential":"win-dpapi:v1:abc","draft":{"title":"KeepMe"}}"#,
        )
        .unwrap();
        let recovered = TikLiteProfile::load(&win_dpapi);
        assert_eq!(recovered.draft.title, "KeepMe");
        assert!(recovered.credential.is_empty());
        assert!(dir.join("win_cred.json.win-backup").exists());

        let _ = fs::remove_dir_all(&dir);
    }
}
