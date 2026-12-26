#include "core_logic.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace browsebai {

namespace {

inline char FoldLowerAsciiShield(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool StartsWithLowerNeedle(std::string_view text, std::string_view lower_needle) noexcept {
    if (text.size() < lower_needle.size()) return false;
    for (size_t i = 0; i < lower_needle.size(); ++i) {
        if (FoldLowerAsciiShield(text[i]) != lower_needle[i]) return false;
    }
    return true;
}

} // namespace

namespace {

bool IsTrackingParamKey(std::string_view key_lower) {
    if (key_lower.starts_with("utm_")) return true;
    static constexpr std::string_view kKeys[] = {
        "fbclid", "gclid", "dclid", "msclkid", "gbraid", "wbraid",
        "mc_cid", "mc_eid", "igshid", "si", "yclid", "mkt_tok",
        "_hsenc", "_hsmi", "ref_src", "ref_url", "spm", "vero_id"
    };
    for (auto k : kKeys) {
        if (key_lower == k) return true;
    }
    return false;
}

}
std::string StripTrackingParams(std::string_view url) {
    const std::string s = Trim(url);
    const size_t qpos = s.find('?');
    if (qpos == std::string::npos) return s;

    const size_t hash_pos = s.find('#', qpos);
    const std::string_view base = std::string_view(s).substr(0, qpos);
    const std::string_view query = (hash_pos == std::string::npos)
                                       ? std::string_view(s).substr(qpos + 1)
                                       : std::string_view(s).substr(qpos + 1, hash_pos - qpos - 1);
    const std::string_view frag = (hash_pos == std::string::npos)
                                      ? std::string_view{}
                                      : std::string_view(s).substr(hash_pos);

    std::string kept;
    size_t pos = 0;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view pair = (amp == std::string_view::npos)
                                          ? query.substr(pos)
                                          : query.substr(pos, amp - pos);
        if (!pair.empty()) {
            const size_t eq = pair.find('=');
            const std::string key = ToLowerAscii(eq == std::string_view::npos ? pair : pair.substr(0, eq));
            if (!IsTrackingParamKey(key)) {
                if (!kept.empty()) kept.push_back('&');
                kept.append(pair);
            }
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }

    std::string out(base);
    if (!kept.empty()) {
        out.push_back('?');
        out.append(kept);
    }
    out.append(frag);
    return out;
}


std::string NormalizeBlockDomain(std::string_view raw_input) {
    std::string s = ToLowerAscii(Trim(raw_input));
    if (s.empty()) return {};
    if (s.find("://") != std::string::npos) {
        s = ExtractHost(s);
    } else {
        const size_t slash = s.find_first_of("/?#");
        if (slash != std::string::npos) s.resize(slash);
        const size_t colon = s.find(':');
        if (colon != std::string::npos) s.resize(colon);
    }
    while (!s.empty() && (s.front() == '.' || s.front() == '*')) s.erase(s.begin());
    while (!s.empty() && s.back() == '.') s.pop_back();
    if (s.size() < 4 || s.find('.') == std::string::npos) return {};
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '.' || c == '-')) return {};
    }
    return s;
}


bool IsSameOriginHost(std::string_view url_a, std::string_view page_host) {
    if (page_host.empty()) return false;
    const std::string req_host = ExtractHost(url_a);
    return !req_host.empty() && req_host == page_host;
}


std::string NormalizeProtectedHost(std::string_view raw_input) {
    std::string s = Trim(raw_input);
    if (s.empty()) return {};
    if (s.find("://") != std::string::npos || s.find('/') != std::string::npos) {
        s = ExtractHost(s);
    } else {
        s = ToLowerAscii(s);
        if (s.starts_with("www.")) s.erase(0, 4);
    }
    if (s.empty() || s.find('.') == std::string::npos) return {};
    for (char c : s) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc <= 0x20u || c == '/' || c == '\\' || c == '?' || c == '#') return {};
    }
    return s;
}


bool IsHostProtectedFromSleep(std::string_view host, const std::unordered_set<std::string>& protected_sites) {
    if (host.empty() || protected_sites.empty()) return false;
    std::string h = ToLowerAscii(host);
    if (h.starts_with("www.")) h.erase(0, 4);
    if (protected_sites.contains(h)) return true;
    std::string_view sv(h);
    while (true) {
        const size_t dot = sv.find('.');
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
        if (sv.find('.') == std::string_view::npos) break;
        if (protected_sites.contains(std::string(sv))) return true;
    }
    return false;
}


bool HasSavedPermissionsForHost(std::string_view host, const std::unordered_map<std::string, bool>& site_permissions) {
    if (host.empty() || site_permissions.empty()) return false;
    std::string prefix = ToLowerAscii(Trim(host));
    if (prefix.empty()) return false;
    prefix.push_back('|');
    for (const auto& kv : site_permissions) {
        if (kv.first.size() > prefix.size() && StartsWithLowerNeedle(kv.first, prefix)) {
            return true;
        }
    }
    return false;
}


size_t ExtractAsciiHostFromWide(std::wstring_view url, char* out_buf, size_t out_cap) noexcept {
    if (!out_buf || out_cap == 0 || url.empty()) return 0;
    const size_t scheme = url.find(L"://");
    const size_t start = (scheme == std::wstring_view::npos) ? 0 : (scheme + 3);
    if (start >= url.size()) return 0;
    size_t end = url.find_first_of(L"/?#", start);
    if (end == std::wstring_view::npos) end = url.size();
    size_t host_start = start;
    for (size_t i = end; i > start; --i) {
        if (url[i - 1] == L'@') {
            host_start = i;
            break;
        }
    }
    if (host_start >= end) return 0;
    size_t host_end = end;
    if (url[host_start] == L'[') {
        const size_t rb = url.find(L']', host_start + 1);
        if (rb != std::wstring_view::npos && rb < end) {
            host_end = rb + 1;
        }
    } else {
        for (size_t i = host_start; i < end; ++i) {
            if (url[i] == L':') {
                host_end = i;
                break;
            }
        }
    }
    while (host_end > host_start && url[host_end - 1] == L'.') {
        --host_end;
    }
    const size_t len = host_end - host_start;
    if (len == 0 || len > out_cap) return 0;
    for (size_t i = 0; i < len; ++i) {
        const wchar_t wc = url[host_start + i];
        if (wc <= 0x20 || wc > 0x7E) return 0;
        char c = static_cast<char>(wc);
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        out_buf[i] = c;
    }
    return len;
}

bool ShouldTrimRuntimeHistory(size_t current_size, size_t max_entries) noexcept {
    return max_entries > 0 && current_size > max_entries;
}

bool ShouldPrewarmPooledController(bool env_ready, bool has_pooled, bool is_ultralight, bool on_native_start, bool boost_mode) noexcept {
    if (!env_ready || has_pooled) return false;
    if (boost_mode) return true;
    return !is_ultralight && on_native_start;
}

uint32_t ComputeHoverWakeDelayMs(bool boost_mode) noexcept {
    return boost_mode ? 80u : 110u;
}

std::string ExtractPreconnectOrigin(std::string_view url) {
    const std::string s = Trim(url);
    const std::string low = ToLowerAscii(s);
    size_t scheme_len = 0;
    if (low.starts_with("https://")) scheme_len = 8;
    else if (low.starts_with("http://")) scheme_len = 7;
    else return {};
    size_t end = scheme_len;
    while (end < s.size() && s[end] != '/' && s[end] != '?' && s[end] != '#') ++end;
    if (end <= scheme_len) return {};
    std::string origin = low.substr(0, end);
    for (size_t i = scheme_len; i < origin.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(origin[i]);
        if (c <= 0x20u || c == 0x7Fu || c == '@') return {};
    }
    return origin;
}

OriginHostPort ParseOriginHostPort(std::string_view origin) {
    OriginHostPort out;
    const std::string s = Trim(origin);
    const std::string low = ToLowerAscii(s);
    size_t pos = 0;
    if (low.starts_with("https://")) {
        out.is_https = true;
        out.port = 443;
        pos = 8;
    } else if (low.starts_with("http://")) {
        out.is_https = false;
        out.port = 80;
        pos = 7;
    } else {
        return out;
    }
    size_t end = pos;
    while (end < low.size() && low[end] != '/' && low[end] != '?' && low[end] != '#') ++end;
    if (end <= pos) return out;
    const std::string_view auth(low.data() + pos, end - pos);
    std::string_view host_sv;
    std::string_view port_sv;
    if (auth.front() == '[') {
        const size_t rb = auth.find(']');
        if (rb == std::string_view::npos || rb <= 1) return out;
        host_sv = auth.substr(1, rb - 1);
        if (rb + 1 < auth.size()) {
            if (auth[rb + 1] != ':') return out;
            port_sv = auth.substr(rb + 2);
        }
    } else {
        const size_t colon = auth.rfind(':');
        if (colon != std::string_view::npos) {
            host_sv = auth.substr(0, colon);
            port_sv = auth.substr(colon + 1);
        } else {
            host_sv = auth;
        }
    }
    if (host_sv.empty()) return out;
    for (char c : host_sv) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc <= 0x20u || uc == 0x7Fu || uc == '@') return out;
    }
    if (!port_sv.empty()) {
        if (port_sv.size() > 5) return out;
        uint32_t p = 0;
        for (char c : port_sv) {
            if (c < '0' || c > '9') return out;
            p = p * 10u + static_cast<uint32_t>(c - '0');
        }
        if (p == 0u || p > 65535u) return out;
        out.port = static_cast<uint16_t>(p);
    }
    out.host.assign(host_sv.data(), host_sv.size());
    return out;
}

bool ShouldTriggerSpaAutoTranslate(std::string_view prev_url, std::string_view next_url) noexcept {
    auto strip_qh = [](std::string_view u) noexcept {
        const size_t q = u.find_first_of("?#");
        return (q == std::string_view::npos) ? u : u.substr(0, q);
    };
    const std::string_view a = strip_qh(prev_url);
    const std::string_view b = strip_qh(next_url);
    return !b.empty() && a != b;
}

bool ShouldReplaceTabWithCrashPage(bool is_main_render_exited) noexcept {
    return is_main_render_exited;
}

bool ShouldPushSnapshotToTab(bool is_internal_page, bool is_active_or_split) noexcept {
    return is_internal_page && is_active_or_split;
}

bool ShouldHoverWakeTab(bool is_suspended, bool is_discarded, bool is_active, bool is_native_start) noexcept {
    return is_suspended && !is_discarded && !is_active && !is_native_start;
}

bool ShouldSkipRectUpdate(int l1, int t1, int r1, int b1, int l2, int t2, int r2, int b2, bool has_prev) noexcept {
    return has_prev && l1 == l2 && t1 == t2 && r1 == r2 && b1 == b2;
}

bool ShouldSkipVisibilityUpdate(int prev_visible, bool want_visible) noexcept {
    return (prev_visible == 1 && want_visible) || (prev_visible == 0 && !want_visible);
}

std::string_view DefaultWebView2BrowserArgs(bool ultralight) noexcept {
    if (ultralight) {
        return "--disable-background-networking --disable-sync --disable-breakpad "
               "--disable-component-update --disable-domain-reliability --metrics-recording-only "
               "--no-first-run --disable-speech-api --disk-cache-size=104857600 --media-cache-size=33554432 "
               "--renderer-process-limit=6 --enable-smooth-scrolling "
               "--enable-features=BackForwardCache,FluentOverlayScrollbar,FluentScrollbar,OverlayScrollbar:mode/overlay "
               "--disable-features=msEdgeSidebarV2,msEdgeCollections,msEdgeShoppingAssistant,msEdgeReadAloud,msEdgeDiscover,Translate,OptimizationHints,AutofillServerCommunication,InterestFeedContentSuggestions,MediaEngagementBypassAutoplayPolicies";
    }
    return "--disable-background-networking --disable-sync --disable-breakpad "
           "--disable-component-update --disable-domain-reliability --metrics-recording-only "
           "--no-first-run --disable-speech-api --disk-cache-size=104857600 --media-cache-size=33554432 "
           "--enable-smooth-scrolling "
           "--enable-features=BackForwardCache,FluentOverlayScrollbar,FluentScrollbar,OverlayScrollbar:mode/overlay "
           "--disable-features=msEdgeSidebarV2,msEdgeCollections,msEdgeShoppingAssistant,msEdgeReadAloud,msEdgeDiscover,Translate,OptimizationHints,AutofillServerCommunication,InterestFeedContentSuggestions,MediaEngagementBypassAutoplayPolicies";
}


bool ShouldFocusStartSearchOnNewTab(bool is_native_start, bool has_split_view, bool is_fullscreen) noexcept {
    return is_native_start && !has_split_view && !is_fullscreen;
}


bool IsInternalPageUrlWide(std::wstring_view url) noexcept {
    static constexpr std::wstring_view kPrefix = L"browsebai://";
    if (url.size() < kPrefix.size()) return false;
    for (size_t i = 0; i < kPrefix.size(); ++i) {
        wchar_t c = url[i];
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
        if (c != kPrefix[i]) return false;
    }
    return true;
}

bool IsPrintableStartSearchChar(uint32_t ch) noexcept {
    return ch >= 0x20u && ch != 0x7Fu;
}


std::string NormalizeShellLaunchTarget(std::string_view raw_arg) {
    std::string s = Trim(raw_arg);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = Trim(std::string_view(s).substr(1, s.size() - 2));
    }
    if (s.empty()) return {};
    const std::string low = ToLowerAscii(s);
    if (low.starts_with("http://") || low.starts_with("https://") ||
        low.starts_with("file://") || low.starts_with("browsebai://") ||
        low.starts_with("about:")) {
        return s;
    }
    const bool is_drive_path = (s.size() >= 3 &&
        ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
        s[1] == ':' && (s[2] == '\\' || s[2] == '/'));
    const bool is_unc_path = (s.size() >= 3 && s[0] == '\\' && s[1] == '\\');
    if (is_drive_path || is_unc_path) {
        return BuildFileUrlFromPath(s);
    }
    return s;
}

bool IsBrowseBaiDefaultProgId(std::string_view prog_id) noexcept {
    if (prog_id.empty()) return false;
    auto eq_ci = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        auto low_ch = [](char c) noexcept {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
        };
        for (size_t i = 0; i < a.size(); ++i) {
            if (low_ch(a[i]) != low_ch(b[i])) return false;
        }
        return true;
    };
    return eq_ci(prog_id, "BrowseBaiURL") ||
           eq_ci(prog_id, "BrowseBaiHTML") ||
           eq_ci(prog_id, "BrowseBaiPDF");
}


bool IsPreviewableLinkUrl(std::string_view url) noexcept {
    if (url.size() < 10 || url.size() > 4096) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto starts_ci = [&](std::string_view pfx) noexcept {
        if (url.size() <= pfx.size()) return false;
        for (size_t i = 0; i < pfx.size(); ++i) {
            if (low_ch(url[i]) != pfx[i]) return false;
        }
        return true;
    };
    if (!starts_ci("http://") && !starts_ci("https://")) return false;
    for (unsigned char c : url) {
        if (c <= 0x20u || c == 0x7Fu) return false;
    }
    return true;
}


StoreInstallRequest ParseStoreInstallMessage(std::string_view msg, std::string_view expected_nonce) {
    StoreInstallRequest out;
    if (expected_nonce.empty()) return out;
    const std::string pfx = "__bb_store_install:" + std::string(expected_nonce) + "|";
    if (!msg.starts_with(pfx)) return out;
    const std::string_view body = msg.substr(pfx.size());
    const size_t sep = body.find('|');
    if (sep == std::string_view::npos) return out;
    const std::string_view store_tok = body.substr(0, sep);
    const std::string_view id_tok = body.substr(sep + 1);
    if (!IsValidExtensionId(id_tok)) return out;
    if (store_tok == "edge") {
        out.store = ExtensionStoreKind::EdgeAddons;
    } else if (store_tok == "chrome") {
        out.store = ExtensionStoreKind::ChromeWebStore;
    } else {
        return out;
    }
    out.extension_id = ToLowerAscii(id_tok);
    out.valid = true;
    return out;
}

bool IsYouTubeHost(std::string_view host) noexcept {
    if (host.empty()) return false;
    while (!host.empty() && host.back() == '.') host.remove_suffix(1);
    auto ends_domain = [&](std::string_view dom) noexcept {
        if (host.size() < dom.size()) return false;
        const size_t off = host.size() - dom.size();
        if (off > 0 && host[off - 1] != '.') return false;
        for (size_t i = 0; i < dom.size(); ++i) {
            char c = host[off + i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            if (c != dom[i]) return false;
        }
        return true;
    };
    return ends_domain("youtube.com") || ends_domain("youtube-nocookie.com");
}

bool ShouldSanitizeYouTubeApiUrl(std::string_view url) noexcept {
    if (url.empty()) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto has_ci = [&](std::string_view needle) noexcept {
        if (needle.empty() || url.size() < needle.size()) return false;
        for (size_t i = 0; i + needle.size() <= url.size(); ++i) {
            bool ok = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                if (low_ch(url[i + j]) != needle[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    };
    if (has_ci("googlevideo.com")) return false;
    return has_ci("/youtubei/v1/player") || has_ci("/youtubei/v1/next") ||
           has_ci("/youtubei/v1/browse") || has_ci("/youtubei/v1/search");
}

bool ShouldHandleNetworkChange(uint64_t now_ms, uint64_t last_handled_ms, uint64_t cooldown_ms) noexcept {
    if (last_handled_ms == 0 || now_ms < last_handled_ms) return true;
    return (now_ms - last_handled_ms) >= cooldown_ms;
}

bool IsMetaSocialHost(std::string_view host) noexcept {
    if (host.empty()) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto match_domain = [&](std::string_view dom) noexcept {
        if (host.size() < dom.size()) return false;
        const size_t off = host.size() - dom.size();
        if (off > 0 && host[off - 1] != '.') return false;
        for (size_t i = 0; i < dom.size(); ++i) {
            if (low_ch(host[off + i]) != dom[i]) return false;
        }
        return true;
    };
    return match_domain("instagram.com") ||
           match_domain("facebook.com") ||
           match_domain("messenger.com") ||
           match_domain("fb.com");
}

bool IsMetaUploadOrMediaUrl(std::string_view url) noexcept {
    if (url.empty()) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto has_ci = [&](std::string_view needle) noexcept {
        if (needle.empty() || url.size() < needle.size()) return false;
        for (size_t i = 0; i + needle.size() <= url.size(); ++i) {
            bool ok = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                if (low_ch(url[i + j]) != needle[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    };
    return has_ci("rupload.") || has_ci("//upload.") || has_ci("fbcdn.net") ||
           has_ci("/upload") || has_ci("upload.php") || has_ci("file_upload") ||
           has_ci("media_upload") || has_ci("attachment_upload") ||
           has_ci("messenger_file") || has_ci("blob:");
}

bool ShouldBlockMetaSeenUrl(std::string_view url, std::string_view page_host,
                            bool block_stories, bool block_messages, bool block_typing) noexcept {
    if (IsMetaUploadOrMediaUrl(url)) return false;
    if ((!block_stories && !block_messages && !block_typing) || url.empty()) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto contains_ci = [&](std::string_view needle) noexcept {
        if (needle.empty() || url.size() < needle.size()) return false;
        for (size_t i = 0; i + needle.size() <= url.size(); ++i) {
            bool ok = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                if (low_ch(url[i + j]) != needle[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    };

    bool on_meta = IsMetaSocialHost(page_host);
    if (!on_meta) {
        // Strict host boundary extraction (prevents false positives on lookalike hosts like fakefacebook.com)
        size_t s = url.find("://");
        s = (s == std::string_view::npos) ? 0 : (s + 3);
        size_t e = s;
        while (e < url.size() && url[e] != '/' && url[e] != '?' && url[e] != '#' && url[e] != ':') ++e;
        if (e > s) {
            on_meta = IsMetaSocialHost(url.substr(s, e - s));
        }
    }
    if (!on_meta) return false;

    if (block_stories) {
        if (contains_ci("/stories/reel/seen") ||
            contains_ci("polarisstoriesv3seenmutation") ||
            contains_ci("storiesupdateseenstatemutation") ||
            contains_ci("directstoryseenmutation") ||
            contains_ci("mark_story_seen")) {
            return true;
        }
    }
    if (contains_ci("send_messages") || contains_ci("send_message") || contains_ci("broadcast/text")) {
        return false;
    }
    if (block_messages) {
        if (contains_ci("change_read_status") ||
            contains_ci("mark_seen.php") ||
            contains_ci("delivery_receipts") ||
            contains_ci("markthreadasread") ||
            contains_ci("igdirectitemseenmutation") ||
            contains_ci("send_thread_seen_marker") ||
            contains_ci("mark_thread_seen")) {
            return true;
        }
    }
    if (block_typing) {
        if (contains_ci("/messaging/typ.php") ||
            contains_ci("send_typing_indicator") ||
            contains_ci("typing_activity") ||
            contains_ci("update_typing_state")) {
            return true;
        }
    }
    return false;
}


bool ShouldBlockMetaSeenUrlWide(std::wstring_view url, std::string_view page_host,
                                bool block_stories, bool block_messages, bool block_typing) noexcept {
    if ((!block_stories && !block_messages && !block_typing) || url.empty()) return false;
    auto low_wch = [](wchar_t c) noexcept -> wchar_t {
        return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
    };
    auto contains_ci = [&](std::wstring_view needle) noexcept {
        if (needle.empty() || url.size() < needle.size()) return false;
        for (size_t i = 0; i + needle.size() <= url.size(); ++i) {
            bool ok = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                if (low_wch(url[i + j]) != needle[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    };

    bool on_meta = IsMetaSocialHost(page_host);
    if (!on_meta) {
        char host_buf[256];
        const size_t hlen = ExtractAsciiHostFromWide(url, host_buf, sizeof(host_buf));
        if (hlen > 0) {
            on_meta = IsMetaSocialHost(std::string_view(host_buf, hlen));
        }
    }
    if (!on_meta) return false;

    if (block_stories) {
        if (contains_ci(L"/stories/reel/seen") ||
            contains_ci(L"polarisstoriesv3seenmutation") ||
            contains_ci(L"storiesupdateseenstatemutation") ||
            contains_ci(L"directstoryseenmutation") ||
            contains_ci(L"mark_story_seen")) {
            return true;
        }
    }
    if (contains_ci(L"rupload.") || contains_ci(L"//upload.") || contains_ci(L"fbcdn.net") ||
        contains_ci(L"/upload") || contains_ci(L"upload.php") || contains_ci(L"file_upload") ||
        contains_ci(L"media_upload") || contains_ci(L"attachment_upload") ||
        contains_ci(L"send_messages") || contains_ci(L"send_message") || contains_ci(L"broadcast/text")) {
        return false;
    }
    if (block_messages) {
        if (contains_ci(L"change_read_status") ||
            contains_ci(L"mark_seen.php") ||
            contains_ci(L"delivery_receipts") ||
            contains_ci(L"markthreadasread") ||
            contains_ci(L"igdirectitemseenmutation") ||
            contains_ci(L"send_thread_seen_marker") ||
            contains_ci(L"mark_thread_seen")) {
            return true;
        }
    }
    if (block_typing) {
        if (contains_ci(L"/messaging/typ.php") ||
            contains_ci(L"send_typing_indicator") ||
            contains_ci(L"typing_activity") ||
            contains_ci(L"update_typing_state")) {
            return true;
        }
    }
    return false;
}


bool IsMetaMessageSendPayload(std::string_view payload) noexcept {
    if (payload.empty()) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    auto has_ci = [&](std::string_view needle) noexcept {
        if (needle.empty() || payload.size() < needle.size()) return false;
        for (size_t i = 0; i + needle.size() <= payload.size(); ++i) {
            bool ok = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                if (low_ch(payload[i + j]) != needle[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    };
    return has_ci("\"label\":\"46\"") || has_ci("\\\"label\\\":\\\"46\\\"") ||
           has_ci("\"label\": \"46\"") || has_ci("\"label\":\"29\"") ||
           has_ci("\\\"label\\\":\\\"29\\\"") || has_ci("\"label\":\"30\"") ||
           has_ci("\\\"label\\\":\\\"30\\\"") || has_ci("\"otid\"") ||
           has_ci("\\\"otid\\\"") || has_ci("send_message") ||
           has_ci("send_messages") || has_ci("send_text") ||
           has_ci("send_media") || has_ci("send_attachment") ||
           has_ci("attachment_fbid") || has_ci("attachment_id") ||
           has_ci("media_id") || has_ci("file_id") || has_ci("upload_id") ||
           has_ci("rupload") || has_ci("upload.php") || has_ci("mercury/upload") ||
           has_ci("encrypted_file") || has_ci("media_key") || has_ci("decryption_key") ||
           has_ci("broadcast/text") || has_ci("broadcast/media") ||
           has_ci("broadcast/reel") || has_ci("broadcast/configure") ||
           has_ci("send_item");
}

bool ShouldDropMetaSeenPayload(std::string_view url, std::string_view payload, bool is_ws,
                               bool block_stories, bool block_messages, bool block_typing) noexcept {
    if (!block_stories && !block_messages && !block_typing) return false;
    if (IsMetaUploadOrMediaUrl(url) || IsMetaMessageSendPayload(url) || IsMetaMessageSendPayload(payload)) return false;

    std::string hay;
    hay.reserve(url.size() + payload.size() + 1);
    for (char c : url) hay.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c);
    hay.push_back(' ');
    for (char c : payload) hay.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c);

    auto has = [&](std::string_view k) noexcept {
        return hay.find(k) != std::string::npos;
    };
    if (block_stories) {
        if (has("polarisstoriesv3seenmutation") || has("storiesupdateseenstatemutation") ||
            has("directstoryseenmutation") || has("stories/reel/seen") ||
            has("mark_story_seen") || has("reel_seen")) {
            return true;
        }
    }
    if (block_messages) {
        if (has("markthreadasread") || has("useigdmarkthreadasread") ||
            has("igdirectitemseenmutation") || has("xig_direct_item_seen") ||
            has("send_thread_seen_marker") || has("mark_thread_seen") ||
            has("mark_thread_read") || has("change_read_status") ||
            has("mark_seen.php") || has("delivery_receipts") ||
            ((has("\"label\":\"21\"") || has("\\\"label\\\":\\\"21\\\"")) &&
             (has("last_read_watermark_ts") || has("sync_group")))) {
            return true;
        }
    }
    if (block_typing) {
        if (has("typing_activity") || has("typing_on") ||
            has("send_typing_indicator") || has("update_typing_state") ||
            has("messaging/typ.php") ||
            ((has("\"label\":\"3\"") || has("\\\"label\\\":\\\"3\\\"")) && has("is_typing"))) {
            return true;
        }
    }
    if (is_ws && (block_messages || block_typing) && has("co_presence")) {
        return true;
    }
    return false;
}


TranslateChunkRequest ParseTranslateChunkMessage(std::string_view msg, std::string_view expected_nonce) {
    TranslateChunkRequest out;
    if (expected_nonce.empty()) return out;
    const std::string pfx = "__bb_tr:" + std::string(expected_nonce) + "|";
    if (!msg.starts_with(pfx)) return out;
    const std::string_view body = msg.substr(pfx.size());
    const size_t sep = body.find('|');
    if (sep == std::string_view::npos || sep == 0 || sep > 9) return out;
    int rid = 0;
    for (size_t i = 0; i < sep; ++i) {
        const char c = body[i];
        if (c < '0' || c > '9') return out;
        rid = rid * 10 + (c - '0');
    }
    const std::string_view txt = body.substr(sep + 1);
    if (txt.empty() || txt.size() > 6000) return out;
    out.valid = true;
    out.req_id = rid;
    out.text.assign(txt.data(), txt.size());
    return out;
}

std::string BuildGoogleTranslatePostBody(std::string_view utf8_text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out = "q=";
    out.reserve(2 + utf8_text.size() * 2);
    for (unsigned char c : utf8_text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        }
    }
    return out;
}

std::string BuildGoogleTranslateGtxPath(std::string_view utf8_text, std::string_view target_lang) {
    const std::string tl = NormalizeTranslateLangCode(target_lang);
    return "/translate_a/single?client=gtx&sl=auto&tl=" + tl + "&dt=t&ie=UTF-8&oe=UTF-8&" +
           BuildGoogleTranslatePostBody(utf8_text);
}

std::string ParseGoogleTranslateGtxJson(std::string_view json, std::string* detected_lang_out) {
    if (detected_lang_out) detected_lang_out->clear();
    auto skip_ws = [&](size_t& p) {
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
    };
    auto append_utf8_cp = [](std::string& dst, uint32_t cp) {
        if (cp <= 0x7Fu) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };
    auto parse_hex4 = [&](size_t p, uint32_t& val) -> bool {
        if (p + 4 > json.size()) return false;
        val = 0;
        for (size_t i = 0; i < 4; ++i) {
            char c = json[p + i];
            uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + c - 'A');
            else return false;
            val = (val << 4) | d;
        }
        return true;
    };
    auto parse_json_str = [&](size_t& p, std::string& out) -> bool {
        skip_ws(p);
        if (p >= json.size() || json[p] != '"') return false;
        ++p;
        while (p < json.size()) {
            const char c = json[p++];
            if (c == '"') return true;
            if (c == '\\' && p < json.size()) {
                const char e = json[p++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (parse_hex4(p, cp)) {
                            p += 4;
                            if (cp >= 0xD800u && cp <= 0xDBFFu && p + 6 <= json.size() &&
                                json[p] == '\\' && json[p + 1] == 'u') {
                                uint32_t low = 0;
                                if (parse_hex4(p + 2, low) && low >= 0xDC00u && low <= 0xDFFFu) {
                                    p += 6;
                                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                                }
                            }
                            append_utf8_cp(out, cp);
                        }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    };
    auto skip_value = [&](auto&& self, size_t& p) -> void {
        skip_ws(p);
        if (p >= json.size()) return;
        const char c = json[p];
        if (c == '"') {
            std::string dummy;
            parse_json_str(p, dummy);
            return;
        }
        if (c == '[' || c == '{') {
            const char close_ch = (c == '[') ? ']' : '}';
            ++p;
            while (p < json.size()) {
                skip_ws(p);
                if (p < json.size() && json[p] == close_ch) { ++p; return; }
                self(self, p);
                skip_ws(p);
                if (p < json.size() && (json[p] == ',' || json[p] == ':')) ++p;
            }
            return;
        }
        while (p < json.size() && json[p] != ',' && json[p] != ']' && json[p] != '}' &&
               json[p] != ' ' && json[p] != '\t' && json[p] != '\r' && json[p] != '\n') {
            ++p;
        }
    };

    size_t p = 0;
    skip_ws(p);
    if (p >= json.size() || json[p] != '[') return {};
    ++p;
    skip_ws(p);
    if (p >= json.size() || json[p] != '[') return {};
    ++p;

    std::string result;
    while (p < json.size()) {
        skip_ws(p);
        if (p < json.size() && json[p] == ']') { ++p; break; }
        if (p < json.size() && json[p] == '[') {
            ++p;
            std::string seg;
            if (parse_json_str(p, seg)) {
                result.append(seg);
            }
            int depth = 1;
            while (p < json.size() && depth > 0) {
                if (json[p] == '"') { std::string d; parse_json_str(p, d); continue; }
                if (json[p] == '[') ++depth;
                else if (json[p] == ']') --depth;
                ++p;
            }
        } else {
            skip_value(skip_value, p);
        }
        skip_ws(p);
        if (p < json.size() && json[p] == ',') ++p;
    }

    if (detected_lang_out) {
        skip_ws(p);
        if (p < json.size() && json[p] == ',') {
            ++p;
            skip_value(skip_value, p);
            skip_ws(p);
            if (p < json.size() && json[p] == ',') {
                ++p;
                std::string lang;
                if (parse_json_str(p, lang)) {
                    *detected_lang_out = ToLowerAscii(Trim(lang));
                }
            }
        }
    }
    return result;
}

std::string JsonQuoteString(std::string_view utf8) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(utf8.size() + 8);
    out.push_back('"');
    for (unsigned char c : utf8) {
        switch (c) {
            case '"': out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20u) {
                    out.append("\\u00");
                    out.push_back(kHex[(c >> 4) & 0x0Fu]);
                    out.push_back(kHex[c & 0x0Fu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

} // namespace browsebai
