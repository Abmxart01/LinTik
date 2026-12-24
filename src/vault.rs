use base64::engine::general_purpose::STANDARD as B64;
use base64::Engine;
use serde::{Deserialize, Serialize};
use std::fs::{self, File};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Duration;

const CRED_PREFIX_V2: &str = "win-dpapi:v1:";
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

/// Native TikLite persistent profile (schema v2).
/// Sensitive credentials are protected at rest via Windows DPAPI and never stored in plaintext.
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

#[cfg(target_os = "windows")]
mod win_dpapi {
    use super::*;
    use std::ffi::c_void;
    use std::ptr;

    #[repr(C)]
    struct CryptoBlob {
        size: u32,
        data: *mut u8,
    }

    const UI_FORBIDDEN: u32 = 0x1;

    #[link(name = "crypt32")]
    extern "system" {
        fn CryptProtectData(
            input: *const CryptoBlob,
            descr: *const u16,
            entropy: *const CryptoBlob,
            reserved: *mut c_void,
            prompt: *mut c_void,
            flags: u32,
            output: *mut CryptoBlob,
        ) -> i32;

        fn CryptUnprotectData(
            input: *const CryptoBlob,
            descr_out: *mut *mut u16,
            entropy: *const CryptoBlob,
            reserved: *mut c_void,
            prompt: *mut c_void,
            flags: u32,
            output: *mut CryptoBlob,
        ) -> i32;
    }

    #[link(name = "kernel32")]
    extern "system" {
        fn LocalFree(mem: *mut c_void) -> *mut c_void;
    }

    pub fn seal(secret: &str) -> Option<String> {
        if secret.is_empty() {
            return Some(String::new());
        }
        let raw = secret.as_bytes();
        let src = CryptoBlob {
            size: raw.len() as u32,
            data: raw.as_ptr() as *mut u8,
        };
        let mut dst = CryptoBlob {
            size: 0,
            data: ptr::null_mut(),
        };
        let ok = unsafe {
            CryptProtectData(
                &src,
                ptr::null(),
                ptr::null(),
                ptr::null_mut(),
                ptr::null_mut(),
                UI_FORBIDDEN,
                &mut dst,
            )
        };
        if ok == 0 || dst.data.is_null() {
            return None;
        }
        let cipher = unsafe { std::slice::from_raw_parts(dst.data, dst.size as usize) }.to_vec();
        unsafe {
            LocalFree(dst.data as *mut c_void);
        }
        Some(format!("{CRED_PREFIX_V2}{}", B64.encode(cipher)))
    }

    pub fn unseal(stored: &str) -> Result<String, ()> {
        let Some(encoded) = stored.strip_prefix(CRED_PREFIX_V2) else {
            return Ok(stored.to_string());
        };

        let mut cipher = B64.decode(encoded.trim()).map_err(|_| ())?;
        if cipher.is_empty() {
            return Err(());
        }
        let src = CryptoBlob {
            size: cipher.len() as u32,
            data: cipher.as_mut_ptr(),
        };
        let mut dst = CryptoBlob {
            size: 0,
            data: ptr::null_mut(),
        };
        let ok = unsafe {
            CryptUnprotectData(
                &src,
                ptr::null_mut(),
                ptr::null(),
                ptr::null_mut(),
                ptr::null_mut(),
                UI_FORBIDDEN,
                &mut dst,
            )
        };
        if ok == 0 || dst.data.is_null() {
            return Err(());
        }
        let plain = unsafe { std::slice::from_raw_parts(dst.data, dst.size as usize) }.to_vec();
        unsafe {
            LocalFree(dst.data as *mut c_void);
        }
        String::from_utf8(plain).map_err(|_| ())
    }
}

#[cfg(not(target_os = "windows"))]
mod win_dpapi {
    use super::CRED_PREFIX_V2;

    pub fn seal(secret: &str) -> Option<String> {
        Some(secret.to_string())
    }
    pub fn unseal(stored: &str) -> Result<String, ()> {
        // Reject Windows DPAPI ciphertext if a Windows profile.json was copied to Linux/macOS.
        if stored.starts_with(CRED_PREFIX_V2) {
            return Err(());
        }
        Ok(stored.to_string())
    }
}

impl TikLiteProfile {
    pub fn default_storage_path() -> PathBuf {
        #[cfg(target_os = "windows")]
        {
            if let Ok(appdata) = std::env::var("APPDATA") {
                return PathBuf::from(appdata)
                    .join("obs-studio")
                    .join("plugin_config")
                    .join("tiklite")
                    .join("profile.json");
            }
        }
        #[cfg(not(target_os = "windows"))]
        {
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
        match win_dpapi::unseal(&profile.credential) {
            Ok(plain) => profile.credential = plain,
            Err(()) => {
                backup_with_suffix(path, ".dpapi-backup");
                profile.credential.clear();
            }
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
        if !disk_copy.credential.is_empty() {
            disk_copy.credential = win_dpapi::seal(&disk_copy.credential).ok_or_else(|| {
                std::io::Error::new(
                    std::io::ErrorKind::Other,
                    "Unable to encrypt credential with Windows DPAPI",
                )
            })?;
        }

        let payload = serde_json::to_string_pretty(&disk_copy)
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::Other, e))?;

        let pid = std::process::id();
        let seq = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let mut tmp_os = path.as_os_str().to_os_string();
        tmp_os.push(format!(".{pid}.{seq}.tmp"));
        let tmp_path = PathBuf::from(tmp_os);

        {
            let mut file = File::create(&tmp_path)?;
            #[cfg(unix)]
            {
                use std::os::unix::fs::PermissionsExt;
                let _ = file.set_permissions(fs::Permissions::from_mode(0o600));
            }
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
    fn saves_encrypted_v2_profile_with_presets_and_orphan_marker() {
        let dir = std::env::temp_dir().join("tiklite_vault_v2_test");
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

        #[cfg(target_os = "windows")]
        {
            let raw = fs::read_to_string(&path).unwrap();
            assert!(raw.contains(CRED_PREFIX_V2));
            assert!(!raw.contains("secret_token_987654"));
        }

        let loaded = TikLiteProfile::load(&path);
        assert_eq!(loaded, profile);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn backs_up_corrupt_and_unreadable_dpapi_files() {
        let dir = std::env::temp_dir().join("tiklite_vault_corrupt_test");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();

        let corrupt_path = dir.join("bad.json");
        fs::write(&corrupt_path, "{not valid").unwrap();
        let fallback = TikLiteProfile::load(&corrupt_path);
        assert_eq!(fallback, TikLiteProfile::default());
        assert!(dir.join("bad.json.corrupt").exists());

        #[cfg(target_os = "windows")]
        {
            let bad_dpapi = dir.join("bad_cred.json");
            fs::write(
                &bad_dpapi,
                r#"{"schema_version":2,"credential":"win-dpapi:v1:!!!invalid!!!","draft":{"title":"KeepMe"}}"#,
            )
            .unwrap();
            let recovered = TikLiteProfile::load(&bad_dpapi);
            assert_eq!(recovered.draft.title, "KeepMe");
            assert!(recovered.credential.is_empty());
            assert!(dir.join("bad_cred.json.dpapi-backup").exists());
        }

        let _ = fs::remove_dir_all(&dir);
    }
}
