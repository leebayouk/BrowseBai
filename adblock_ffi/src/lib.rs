use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::ptr;

use adblock::lists::{FilterSet, ParseOptions};
use adblock::request::Request;
use adblock::Engine;

pub struct AdblockHandle {
    engine: Engine,
}

#[repr(C)]
pub struct BrowseBaiBlockDecision {
    pub blocked: bool,
    pub redirect_data_uri: *mut c_char,
}

#[repr(C)]
pub struct BrowseBaiCosmeticResult {
    pub hide_css: *mut c_char,
    pub injected_script: *mut c_char,
    pub generichide: bool,
}

fn to_c_string_ptr(value: String) -> *mut c_char {
    if value.is_empty() {
        return ptr::null_mut();
    }
    let sanitized = value.replace('\0', "");
    match CString::new(sanitized) {
        Ok(c) => c.into_raw(),
        Err(_) => ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn browsebai_adblock_create(filter_list_utf8: *const c_char) -> *mut AdblockHandle {
    let mut filter_set = FilterSet::new(false);
    if !filter_list_utf8.is_null() {
        if let Ok(text) = CStr::from_ptr(filter_list_utf8).to_str() {
            filter_set.add_filter_list(text.to_owned(), ParseOptions::default());
        }
    }
    let engine = Engine::new_with_filter_set(filter_set);
    Box::into_raw(Box::new(AdblockHandle { engine }))
}

#[no_mangle]
pub unsafe extern "C" fn browsebai_adblock_destroy(handle: *mut AdblockHandle) {
    if !handle.is_null() {
        drop(Box::from_raw(handle));
    }
}

#[no_mangle]
pub unsafe extern "C" fn browsebai_adblock_check(
    handle: *const AdblockHandle,
    url_utf8: *const c_char,
    source_url_utf8: *const c_char,
    request_type_utf8: *const c_char,
) -> BrowseBaiBlockDecision {
    let allow = BrowseBaiBlockDecision {
        blocked: false,
        redirect_data_uri: ptr::null_mut(),
    };
    if handle.is_null() || url_utf8.is_null() {
        return allow;
    }

    let Ok(url_str) = CStr::from_ptr(url_utf8).to_str() else {
        return allow;
    };
    let source_str = if source_url_utf8.is_null() {
        url_str
    } else {
        CStr::from_ptr(source_url_utf8).to_str().unwrap_or(url_str)
    };
    let type_str = if request_type_utf8.is_null() {
        "other"
    } else {
        CStr::from_ptr(request_type_utf8).to_str().unwrap_or("other")
    };

    let Ok(req) = Request::new(url_str, source_str, type_str, "get") else {
        return allow;
    };

    let result = (*handle).engine.check_network_request(&req);
    let blocked = result.should_block();
    let redirect = result
        .redirect
        .map(to_c_string_ptr)
        .unwrap_or(ptr::null_mut());

    BrowseBaiBlockDecision {
        blocked,
        redirect_data_uri: redirect,
    }
}

#[no_mangle]
pub unsafe extern "C" fn browsebai_adblock_cosmetic(
    handle: *const AdblockHandle,
    url_utf8: *const c_char,
) -> BrowseBaiCosmeticResult {
    let empty = BrowseBaiCosmeticResult {
        hide_css: ptr::null_mut(),
        injected_script: ptr::null_mut(),
        generichide: false,
    };
    if handle.is_null() || url_utf8.is_null() {
        return empty;
    }
    let Ok(url_str) = CStr::from_ptr(url_utf8).to_str() else {
        return empty;
    };

    let resources = (*handle).engine.url_cosmetic_resources(url_str);
    let mut css = String::new();
    if !resources.hide_selectors.is_empty() {
        let joined: Vec<&str> = resources.hide_selectors.iter().map(|s| s.as_str()).collect();
        css = format!("{} {{ display: none !important; }}", joined.join(", "));
    }

    BrowseBaiCosmeticResult {
        hide_css: to_c_string_ptr(css),
        injected_script: to_c_string_ptr(resources.injected_script),
        generichide: resources.generichide,
    }
}

#[no_mangle]
pub unsafe extern "C" fn browsebai_adblock_free_string(ptr_val: *mut c_char) {
    if !ptr_val.is_null() {
        drop(CString::from_raw(ptr_val));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn blocks_ad_network_and_honors_exception() {
        let rules = CString::new(
            "||doubleclick.net^\n@@||safe.doubleclick.net^\nexample.com##.ad-banner\n",
        )
        .unwrap();
        unsafe {
            let handle = browsebai_adblock_create(rules.as_ptr());
            assert!(!handle.is_null());

            let ad_url = CString::new("https://ads.doubleclick.net/pagead/ads.js").unwrap();
            let safe_url = CString::new("https://safe.doubleclick.net/ok.js").unwrap();
            let src = CString::new("https://example.com/").unwrap();
            let rtype = CString::new("script").unwrap();

            let d1 = browsebai_adblock_check(handle, ad_url.as_ptr(), src.as_ptr(), rtype.as_ptr());
            assert!(d1.blocked);
            browsebai_adblock_free_string(d1.redirect_data_uri);

            let d2 = browsebai_adblock_check(handle, safe_url.as_ptr(), src.as_ptr(), rtype.as_ptr());
            assert!(!d2.blocked);
            browsebai_adblock_free_string(d2.redirect_data_uri);

            let cosm = browsebai_adblock_cosmetic(handle, src.as_ptr());
            assert!(!cosm.hide_css.is_null());
            let css_str = CStr::from_ptr(cosm.hide_css).to_str().unwrap();
            assert!(css_str.contains(".ad-banner"));
            browsebai_adblock_free_string(cosm.hide_css);
            browsebai_adblock_free_string(cosm.injected_script);

            browsebai_adblock_destroy(handle);
        }
    }
}
