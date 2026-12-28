use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};

/// Takes a JSON command, returns `{"ok":..,"data":..|"error":..}`.
/// Free the result with `lintik_free`.
///
/// # Safety
/// `request` must be null or a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn lintik_call(request: *const c_char) -> *mut c_char {
    let text = if request.is_null() { String::new() } else { CStr::from_ptr(request).to_string_lossy().into_owned() };
    let reply = catch_unwind(AssertUnwindSafe(|| {
        serde_json::from_str(&text).map_err(|e| e.to_string()).and_then(crate::state::dispatch)
    }))
    .unwrap_or_else(|_| Err("Internal LinTik core error".into()));
    let out = match reply {
        Ok(data) => serde_json::json!({ "ok": true, "data": data }),
        Err(error) => serde_json::json!({ "ok": false, "error": error }),
    };
    // serde_json escapes NUL, so this cannot fail.
    CString::new(out.to_string()).unwrap_or_default().into_raw()
}

/// # Safety
/// `ptr` must come from `lintik_call`.
#[no_mangle]
pub unsafe extern "C" fn lintik_free(ptr: *mut c_char) {
    if !ptr.is_null() {
        drop(CString::from_raw(ptr));
    }
}
