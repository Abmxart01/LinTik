use crate::ingest_api::{
    clear_category_cache, BroadcastSession, CategoryEntry, CreatorStatus, IngestGateway,
};
use crate::session_auth::{cancel_browser_auth, is_browser_auth_active, run_browser_auth};
use crate::updater::{
    check_latest_release, normalize_version, UpdateInfo, CURRENT_VERSION,
};
use crate::vault::{BroadcastDraft, BroadcastPreset, TikLiteProfile};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, OnceLock};

#[derive(Debug, Default)]
struct EngineState {
    profile_path: PathBuf,
    profile: TikLiteProfile,
    cached_status: Option<CreatorStatus>,
    live_session: Option<BroadcastSession>,
    cached_update: Option<UpdateInfo>,
}

static ENGINE: OnceLock<Mutex<EngineState>> = OnceLock::new();
static STARTING_FLAG: AtomicBool = AtomicBool::new(false);
static SHUTDOWN_FLAG: AtomicBool = AtomicBool::new(false);

fn state_mutex() -> &'static Mutex<EngineState> {
    ENGINE.get_or_init(|| {
        let path = TikLiteProfile::default_storage_path();
        let profile = TikLiteProfile::load(&path);
        Mutex::new(EngineState {
            profile_path: path,
            profile,
            cached_status: None,
            live_session: None,
            cached_update: None,
        })
    })
}

pub fn set_shutting_down(shutting_down: bool) {
    SHUTDOWN_FLAG.store(shutting_down, Ordering::SeqCst);
}

pub fn is_starting_broadcast() -> bool {
    STARTING_FLAG.load(Ordering::SeqCst)
}

pub fn is_auth_running() -> bool {
    is_browser_auth_active()
}

pub fn abort_browser_auth() {
    cancel_browser_auth();
}

pub fn initialize_storage(path: PathBuf) -> TikLiteProfile {
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.profile_path = path.clone();
    guard.profile = TikLiteProfile::load(&path);
    guard.cached_status = None;
    guard.live_session = None;
    guard.cached_update = None;
    guard.profile.clone()
}

pub fn current_profile() -> TikLiteProfile {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.profile.clone()
}

pub fn has_credential() -> bool {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    !guard.profile.credential.trim().is_empty()
}

pub fn has_live_session() -> bool {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.live_session.is_some()
}

pub fn live_session() -> Option<BroadcastSession> {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.live_session.clone()
}

pub fn cached_creator_status() -> Option<CreatorStatus> {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.cached_status.clone()
}

pub fn current_version() -> &'static str {
    CURRENT_VERSION
}

pub fn check_for_updates() -> Result<UpdateInfo, String> {
    let skipped = {
        let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
        guard.profile.skipped_update_version.clone()
    };

    let info = check_latest_release(skipped.as_deref())?;

    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    let mut synced = info;
    synced.skipped = synced.has_update
        && guard
            .profile
            .skipped_update_version
            .as_deref()
            .map(|s| normalize_version(s).eq_ignore_ascii_case(&synced.latest_version))
            .unwrap_or(false);
    guard.cached_update = Some(synced.clone());
    Ok(synced)
}

pub fn cached_update_info() -> Option<UpdateInfo> {
    let guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.cached_update.clone().map(|mut info| {
        info.skipped = info.has_update
            && guard
                .profile
                .skipped_update_version
                .as_deref()
                .map(|s| normalize_version(s).eq_ignore_ascii_case(&info.latest_version))
                .unwrap_or(false);
        info
    })
}

pub fn skip_update_version(version: &str) -> Result<(), String> {
    let clean = normalize_version(version);
    if clean.is_empty() {
        return Err("Version cannot be empty.".to_string());
    }
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.profile.skipped_update_version = Some(clean.clone());
    if let Some(ref mut cached) = guard.cached_update {
        if cached.latest_version.eq_ignore_ascii_case(&clean) {
            cached.skipped = true;
        }
    }
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Failed to save update preference: {e}"))
}

fn replace_credential(guard: &mut EngineState, new_cred: String) {
    let clean = new_cred.trim().to_string();
    let changed = guard.profile.credential.trim() != clean;
    guard.profile.credential = clean;
    if changed || guard.profile.credential.is_empty() {
        guard.cached_status = None;
        clear_category_cache();
    }
    if guard.profile.credential.is_empty() {
        guard.live_session = None;
        guard.profile.orphaned_broadcast_id = None;
    }
}

pub fn save_credential(credential: String) -> Result<TikLiteProfile, String> {
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    replace_credential(&mut guard, credential);
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Failed to save profile: {e}"))?;
    Ok(guard.profile.clone())
}

pub fn save_draft(draft: BroadcastDraft) -> Result<TikLiteProfile, String> {
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard.profile.draft = BroadcastDraft {
        title: draft.title.trim().to_string(),
        category_title: draft.category_title.trim().to_string(),
        category_id: draft.category_id.trim().to_string(),
        mature_audience: draft.mature_audience,
    };
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Failed to save stream settings: {e}"))?;
    Ok(guard.profile.clone())
}

pub fn save_preset(preset: BroadcastPreset) -> Result<TikLiteProfile, String> {
    let name = preset.name.trim().to_string();
    if name.is_empty() {
        return Err("Preset name cannot be empty.".to_string());
    }
    let clean = BroadcastPreset {
        name: name.clone(),
        title: preset.title.trim().to_string(),
        category_title: preset.category_title.trim().to_string(),
        category_id: preset.category_id.trim().to_string(),
        mature_audience: preset.mature_audience,
    };

    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    if let Some(existing) = guard
        .profile
        .presets
        .iter_mut()
        .find(|p| p.name.eq_ignore_ascii_case(&name))
    {
        *existing = clean;
    } else {
        guard.profile.presets.push(clean);
    }
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Failed to save preset: {e}"))?;
    Ok(guard.profile.clone())
}

pub fn delete_preset(name: &str) -> Result<TikLiteProfile, String> {
    let target = name.trim();
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    guard
        .profile
        .presets
        .retain(|p| !p.name.eq_ignore_ascii_case(target));
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Failed to remove preset: {e}"))?;
    Ok(guard.profile.clone())
}

pub fn connect_via_browser(timeout_secs: u64) -> Result<TikLiteProfile, String> {
    let credential = run_browser_auth(timeout_secs).map_err(|e| e.to_string())?;
    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    replace_credential(&mut guard, credential);
    guard
        .profile
        .save(&guard.profile_path)
        .map_err(|e| format!("Connected, but failed to save profile: {e}"))?;
    Ok(guard.profile.clone())
}

pub fn fetch_creator_status() -> Result<CreatorStatus, String> {
    let credential = current_profile().credential;
    let gateway = IngestGateway::new(&credential).map_err(|e| e.to_string())?;
    let status = gateway.fetch_creator_status().map_err(|e| e.to_string())?;

    let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
    if guard.profile.credential.trim() == credential.trim() {
        guard.cached_status = Some(status.clone());
    }
    Ok(status)
}

pub fn query_categories(query: &str) -> Result<Vec<CategoryEntry>, String> {
    let credential = current_profile().credential;
    let gateway = IngestGateway::with_timeout(&credential, 12).map_err(|e| e.to_string())?;
    gateway.query_categories(query).map_err(|e| e.to_string())
}

/// Closes any leftover broadcast recorded before an unexpected OBS crash or force close.
pub fn recover_orphaned_broadcast() -> bool {
    let (credential, orphan_id) = {
        let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
        let id = guard.profile.orphaned_broadcast_id.take();
        if id.is_some() {
            let _ = guard.profile.save(&guard.profile_path);
        }
        (guard.profile.credential.clone(), id)
    };

    let Some(sid) = orphan_id else {
        return false;
    };
    if credential.trim().is_empty() || sid.trim().is_empty() {
        return false;
    }

    if let Ok(gw) = IngestGateway::with_timeout(&credential, 5) {
        let _ = gw.close_broadcast(&sid);
        return true;
    }
    false
}

pub fn create_broadcast(
    title: &str,
    category_title: &str,
    category_id: &str,
    mature_audience: bool,
) -> Result<BroadcastSession, String> {
    if SHUTDOWN_FLAG.load(Ordering::SeqCst) {
        return Err("OBS is shutting down.".to_string());
    }
    if STARTING_FLAG
        .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
        .is_err()
    {
        return Err("A TikTok Live broadcast is already starting.".to_string());
    }

    struct ResetStart;
    impl Drop for ResetStart {
        fn drop(&mut self) {
            STARTING_FLAG.store(false, Ordering::SeqCst);
        }
    }
    let _reset = ResetStart;

    // Clean up any leftover crashed session before opening a fresh room.
    let (credential, stale_id) = {
        let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
        if guard.live_session.is_some() {
            return Err("A TikTok Live broadcast is already active.".to_string());
        }
        let stale = guard.profile.orphaned_broadcast_id.take();
        if stale.is_some() {
            let _ = guard.profile.save(&guard.profile_path);
        }
        (guard.profile.credential.clone(), stale)
    };

    if credential.trim().is_empty() {
        return Err(
            "No TikTok Live account connected. Open OBS Settings -> Stream -> TikTok Live and click Connect Account."
                .to_string(),
        );
    }

    if let Some(old_id) = stale_id {
        if let Ok(gw) = IngestGateway::with_timeout(&credential, 4) {
            let _ = gw.close_broadcast(&old_id);
        }
    }

    let clean_title = title.trim();
    let clean_category = category_title.trim();
    let mut resolved_id = if clean_category.is_empty() || clean_category.eq_ignore_ascii_case("Other")
    {
        String::new()
    } else {
        category_id.trim().to_string()
    };

    if resolved_id.is_empty()
        && !clean_category.is_empty()
        && !clean_category.eq_ignore_ascii_case("Other")
    {
        if let Ok(gw) = IngestGateway::with_timeout(&credential, 5) {
            if let Some(cached) = gw.lookup_cached_category_id(clean_category) {
                resolved_id = cached;
            } else if let Ok(entries) = gw.query_categories(clean_category) {
                for entry in entries {
                    if entry.title.trim().eq_ignore_ascii_case(clean_category) {
                        resolved_id = entry.id;
                        break;
                    }
                }
            }
        }
    }

    if SHUTDOWN_FLAG.load(Ordering::SeqCst) {
        return Err("OBS is shutting down.".to_string());
    }

    let gateway = IngestGateway::new(&credential).map_err(|e| e.to_string())?;
    let session = gateway
        .create_broadcast(clean_title, &resolved_id, mature_audience)
        .map_err(|e| e.to_string())?;

    let should_rollback = {
        let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
        if SHUTDOWN_FLAG.load(Ordering::SeqCst)
            || guard.profile.credential.trim() != credential.trim()
        {
            true
        } else {
            guard.profile.draft = BroadcastDraft {
                title: clean_title.to_string(),
                category_title: clean_category.to_string(),
                category_id: resolved_id,
                mature_audience,
            };
            guard.profile.orphaned_broadcast_id = Some(session.session_id.clone());
            let _ = guard.profile.save(&guard.profile_path);
            guard.live_session = Some(session.clone());
            false
        }
    };

    if should_rollback {
        if let Ok(gw) = IngestGateway::with_timeout(&credential, 3) {
            let _ = gw.close_broadcast(&session.session_id);
        }
        return Err(if SHUTDOWN_FLAG.load(Ordering::SeqCst) {
            "OBS is shutting down.".to_string()
        } else {
            "Account changed while starting broadcast.".to_string()
        });
    }

    Ok(session)
}

pub fn close_broadcast() -> Result<(), String> {
    close_broadcast_internal(25, false)
}

pub fn close_broadcast_fast(timeout_secs: u64) -> Result<(), String> {
    close_broadcast_internal(timeout_secs, true)
}

fn close_broadcast_internal(timeout_secs: u64, force_drop: bool) -> Result<(), String> {
    let (credential, active) = {
        let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
        let sess = guard.live_session.take();
        if sess.is_some() {
            guard.profile.orphaned_broadcast_id = None;
            let _ = guard.profile.save(&guard.profile_path);
        }
        (guard.profile.credential.clone(), sess)
    };

    let Some(session) = active else {
        return Ok(());
    };

    let gateway = match IngestGateway::with_timeout(&credential, timeout_secs) {
        Ok(gw) => gw,
        Err(e) => return Err(e.to_string()),
    };

    match gateway.close_broadcast(&session.session_id) {
        Ok(()) => Ok(()),
        Err(err) => {
            if !force_drop && err.is_retryable() {
                let mut guard = state_mutex().lock().unwrap_or_else(|e| e.into_inner());
                if guard.live_session.is_none() {
                    guard.profile.orphaned_broadcast_id = Some(session.session_id.clone());
                    let _ = guard.profile.save(&guard.profile_path);
                    guard.live_session = Some(session);
                }
            }
            Err(err.to_string())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preset_crud_and_credential_switch_invalidation() {
        let dir = std::env::temp_dir().join("tiklite_engine_test");
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join("profile.json");
        initialize_storage(path);

        save_credential("account_a".into()).unwrap();
        {
            let mut guard = state_mutex().lock().unwrap();
            guard.cached_status = Some(CreatorStatus {
                handle: "streamer_a".into(),
                application_state: "approved".into(),
                eligible: true,
            });
        }

        let after_preset = save_preset(BroadcastPreset {
            name: "LoL".into(),
            title: "Climbing".into(),
            category_title: "League of Legends".into(),
            category_id: "lol_1".into(),
            mature_audience: false,
        })
        .unwrap();
        assert_eq!(after_preset.presets.len(), 1);

        // Switching account clears stale cached status but preserves presets
        let switched = save_credential("account_b".into()).unwrap();
        assert_eq!(switched.credential, "account_b");
        assert_eq!(switched.presets.len(), 1);
        assert!(cached_creator_status().is_none());

        let after_del = delete_preset("lol").unwrap();
        assert!(after_del.presets.is_empty());

        let _ = std::fs::remove_dir_all(&dir);
    }
}
