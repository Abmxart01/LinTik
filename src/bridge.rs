use crate::engine;
use crate::live_chat;
use crate::vault::{BroadcastDraft, BroadcastPreset};
use serde::Serialize;
use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;

#[derive(Serialize)]
struct RpcEnvelope<T: Serialize> {
    ok: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    data: Option<T>,
    #[serde(skip_serializing_if = "Option::is_none")]
    error: Option<String>,
}

fn reply_ok<T: Serialize>(data: T) -> *mut c_char {
    let env = RpcEnvelope {
        ok: true,
        data: Some(data),
        error: None,
    };
    alloc_c_str(
        serde_json::to_string(&env)
            .unwrap_or_else(|_| r#"{"ok":false,"error":"serialization error"}"#.into()),
    )
}

fn reply_err(msg: impl Into<String>) -> *mut c_char {
    let env: RpcEnvelope<()> = RpcEnvelope {
        ok: false,
        data: None,
        error: Some(msg.into()),
    };
    alloc_c_str(
        serde_json::to_string(&env)
            .unwrap_or_else(|_| r#"{"ok":false,"error":"unknown error"}"#.into()),
    )
}

fn alloc_c_str(s: String) -> *mut c_char {
    let clean = s.replace('\0', "");
    CString::new(clean)
        .unwrap_or_else(|_| CString::new(r#"{"ok":false,"error":"nul error"}"#).unwrap())
        .into_raw()
}

unsafe fn read_c_str(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    CStr::from_ptr(ptr).to_string_lossy().into_owned()
}

fn safe_call<F: FnOnce() -> *mut c_char>(f: F) -> *mut c_char {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(ptr) => ptr,
        Err(_) => reply_err("Unexpected internal error in TikLite engine"),
    }
}

#[no_mangle]
pub extern "C" fn tiklite_free_str(ptr: *mut c_char) {
    if !ptr.is_null() {
        unsafe {
            let _ = CString::from_raw(ptr);
        }
    }
}

#[no_mangle]
pub extern "C" fn tiklite_init(profile_path: *const c_char) -> *mut c_char {
    safe_call(|| {
        live_chat::ensure_tls_provider();
        let p = unsafe { read_c_str(profile_path) };
        let path = if p.is_empty() {
            crate::vault::TikLiteProfile::default_storage_path()
        } else {
            PathBuf::from(p)
        };
        reply_ok(engine::initialize_storage(path))
    })
}

#[no_mangle]
pub extern "C" fn tiklite_get_profile() -> *mut c_char {
    safe_call(|| reply_ok(engine::current_profile()))
}

#[no_mangle]
pub extern "C" fn tiklite_save_credential(credential: *const c_char) -> *mut c_char {
    safe_call(|| {
        let cred = unsafe { read_c_str(credential) };
        match engine::save_credential(cred) {
            Ok(profile) => reply_ok(profile),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_save_draft(
    title: *const c_char,
    category_title: *const c_char,
    category_id: *const c_char,
    mature_audience: bool,
) -> *mut c_char {
    safe_call(|| {
        let draft = BroadcastDraft {
            title: unsafe { read_c_str(title) },
            category_title: unsafe { read_c_str(category_title) },
            category_id: unsafe { read_c_str(category_id) },
            mature_audience,
        };
        match engine::save_draft(draft) {
            Ok(profile) => reply_ok(profile),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_save_preset(
    name: *const c_char,
    title: *const c_char,
    category_title: *const c_char,
    category_id: *const c_char,
    mature_audience: bool,
) -> *mut c_char {
    safe_call(|| {
        let preset = BroadcastPreset {
            name: unsafe { read_c_str(name) },
            title: unsafe { read_c_str(title) },
            category_title: unsafe { read_c_str(category_title) },
            category_id: unsafe { read_c_str(category_id) },
            mature_audience,
        };
        match engine::save_preset(preset) {
            Ok(profile) => reply_ok(profile),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_delete_preset(name: *const c_char) -> *mut c_char {
    safe_call(|| {
        let target = unsafe { read_c_str(name) };
        match engine::delete_preset(&target) {
            Ok(profile) => reply_ok(profile),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_begin_browser_auth(timeout_secs: u64) -> *mut c_char {
    safe_call(|| {
        let secs = if timeout_secs == 0 { 300 } else { timeout_secs };
        match engine::connect_via_browser(secs) {
            Ok(profile) => reply_ok(profile),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_cancel_browser_auth() {
    let _ = catch_unwind(AssertUnwindSafe(engine::abort_browser_auth));
}

#[no_mangle]
pub extern "C" fn tiklite_fetch_creator_status() -> *mut c_char {
    safe_call(|| match engine::fetch_creator_status() {
        Ok(status) => reply_ok(status),
        Err(e) => reply_err(e),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_get_cached_status() -> *mut c_char {
    safe_call(|| match engine::cached_creator_status() {
        Some(status) => reply_ok(status),
        None => reply_ok(serde_json::Value::Null),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_query_categories(query: *const c_char) -> *mut c_char {
    safe_call(|| {
        let q = unsafe { read_c_str(query) };
        match engine::query_categories(&q) {
            Ok(entries) => reply_ok(entries),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_create_broadcast(
    title: *const c_char,
    category_title: *const c_char,
    category_id: *const c_char,
    mature_audience: bool,
) -> *mut c_char {
    safe_call(|| {
        let t = unsafe { read_c_str(title) };
        let c = unsafe { read_c_str(category_title) };
        let cid = unsafe { read_c_str(category_id) };
        match engine::create_broadcast(&t, &c, &cid, mature_audience) {
            Ok(session) => reply_ok(session),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_close_broadcast() -> *mut c_char {
    safe_call(|| match engine::close_broadcast() {
        Ok(()) => reply_ok(serde_json::json!({ "closed": true })),
        Err(e) => reply_err(e),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_close_broadcast_fast(timeout_secs: u64) -> *mut c_char {
    safe_call(|| match engine::close_broadcast_fast(timeout_secs) {
        Ok(()) => reply_ok(serde_json::json!({ "closed": true })),
        Err(e) => reply_err(e),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_recover_orphaned() -> bool {
    catch_unwind(AssertUnwindSafe(engine::recover_orphaned_broadcast)).unwrap_or(false)
}

#[no_mangle]
pub extern "C" fn tiklite_get_live_session() -> *mut c_char {
    safe_call(|| match engine::live_session() {
        Some(session) => reply_ok(session),
        None => reply_ok(serde_json::Value::Null),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_has_credential() -> bool {
    catch_unwind(AssertUnwindSafe(engine::has_credential)).unwrap_or(false)
}

#[no_mangle]
pub extern "C" fn tiklite_has_live_session() -> bool {
    catch_unwind(AssertUnwindSafe(engine::has_live_session)).unwrap_or(false)
}

#[no_mangle]
pub extern "C" fn tiklite_is_starting() -> bool {
    catch_unwind(AssertUnwindSafe(engine::is_starting_broadcast)).unwrap_or(false)
}

#[no_mangle]
pub extern "C" fn tiklite_is_auth_active() -> bool {
    catch_unwind(AssertUnwindSafe(engine::is_auth_running)).unwrap_or(false)
}

#[no_mangle]
pub extern "C" fn tiklite_set_shutdown(shutting_down: bool) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        engine::set_shutting_down(shutting_down);
    }));
}

#[no_mangle]
pub extern "C" fn tiklite_get_version() -> *mut c_char {
    safe_call(|| reply_ok(engine::current_version()))
}

#[no_mangle]
pub extern "C" fn tiklite_check_updates() -> *mut c_char {
    safe_call(|| match engine::check_for_updates() {
        Ok(info) => reply_ok(info),
        Err(e) => reply_err(e),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_get_cached_update() -> *mut c_char {
    safe_call(|| match engine::cached_update_info() {
        Some(info) => reply_ok(info),
        None => reply_ok(serde_json::Value::Null),
    })
}

#[no_mangle]
pub extern "C" fn tiklite_skip_update_version(version: *const c_char) -> *mut c_char {
    safe_call(|| {
        let v = unsafe { read_c_str(version) };
        match engine::skip_update_version(&v) {
            Ok(()) => reply_ok(serde_json::json!({ "skipped": true })),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_chat_connect(username: *const c_char) -> *mut c_char {
    safe_call(|| {
        let user = unsafe { read_c_str(username) };
        match live_chat::connect_chat(&user) {
            Ok(()) => reply_ok(serde_json::json!({ "connecting": true })),
            Err(e) => reply_err(e),
        }
    })
}

#[no_mangle]
pub extern "C" fn tiklite_chat_disconnect() {
    let _ = catch_unwind(AssertUnwindSafe(live_chat::disconnect_chat));
}

#[no_mangle]
pub extern "C" fn tiklite_chat_poll() -> *mut c_char {
    safe_call(|| reply_ok(live_chat::poll_chat()))
}

#[no_mangle]
pub extern "C" fn tiklite_chat_is_active() -> bool {
    catch_unwind(AssertUnwindSafe(live_chat::is_chat_active)).unwrap_or(false)
}
