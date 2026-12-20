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

const std::unordered_set<std::string_view>& AdTrackerDomainSet() {
    static const std::unordered_set<std::string_view> kDomains = {
        "doubleclick.net", "googlesyndication.com", "googleadservices.com", "adservice.google.com",
        "pagead2.googlesyndication.com", "google-analytics.com", "googletagmanager.com", "googletagservices.com",
        "adnxs.com", "adsrvr.org", "criteo.com", "criteo.net", "outbrain.com", "taboola.com",
        "pubmatic.com", "rubiconproject.com", "openx.net", "scorecardresearch.com", "quantserve.com",
        "moatads.com", "amazon-adsystem.com", "advertising.com", "ads-twitter.com", "analytics.tiktok.com",
        "pixel.facebook.com", "an.facebook.com", "hotjar.com", "mixpanel.com", "segment.io", "segment.com",
        "bugsnag.com", "newrelic.com", "nr-data.net", "chartbeat.com", "chartbeat.net", "omtrdc.net",
        "demdex.net", "krxd.net", "bluekai.com", "casalemedia.com", "bidswitch.net", "popads.net",
        "popcash.net", "propellerads.com", "exoclick.com", "juicyads.com", "mgid.com", "revcontent.com",
        "zedo.com", "yieldmo.com", "sharethrough.com", "33across.com", "smartadserver.com", "indexww.com",
        "lijit.com", "spotxchange.com", "innovid.com", "serving-sys.com", "mathtag.com", "rlcdn.com",
        "tapad.com", "branch.io", "adjust.com", "appsflyer.com", "clarity.ms", "bat.bing.com",
        "adform.net", "adroll.com", "mediavine.com", "adthrive.com", "media.net", "infolinks.com",
        "buysellads.com", "carbonads.net", "adsafeprotected.com", "doubleverify.com", "imrworldwide.com",
        "fullstory.com", "mouseflow.com", "crazyegg.com", "kissmetrics.com", "heapanalytics.com",
        "amplitude.com", "pendo.io", "intercom.io", "drift.com", "onesignal.com", "pushengage.com",
        "adsterra.com", "highperformanceformat.com", "profitableratecpm.com", "effectivegatecpm.com",
        "ads.reddit.com", "ads.linkedin.com", "ads.pinterest.com", "tr.snapchat.com",
        "mc.yandex.ru", "browser-intake-datadoghq.com", "sentry.io", "logrocket.com",
        "logr-ingest.com", "adcolony.com", "unityads.unity3d.com", "vungle.com",
        "flurry.com", "kochava.com", "singular.net", "tenjin.com"
    };
    return kDomains;
}

std::string_view ExtractRegistrableTail(std::string_view host) {
    const size_t last = host.rfind('.');
    if (last == std::string_view::npos || last == 0) return host;
    const size_t prev = host.rfind('.', last - 1);
    return (prev == std::string_view::npos) ? host : host.substr(prev + 1);
}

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
bool IsBlockedAdOrTrackerUrl(std::string_view request_url, std::string_view page_host) {
    if (request_url.empty()) return false;
    if (request_url.starts_with("browsebai://") || request_url.starts_with("chrome-extension://") ||
        request_url.starts_with("data:") || request_url.starts_with("blob:")) {
        return false;
    }

    const std::string req_host = ExtractHost(request_url);
    if (req_host.empty()) return false;

    // Never block first-party same-site requests (fast-path when page_host is already lowercase)
    if (!page_host.empty()) {
        bool has_upper = false;
        for (char c : page_host) {
            if (c >= 'A' && c <= 'Z') { has_upper = true; break; }
        }
        if (!has_upper) {
            if (req_host == page_host || ExtractRegistrableTail(req_host) == ExtractRegistrableTail(page_host)) {
                return false;
            }
        } else {
            const std::string page_l = ToLowerAscii(page_host);
            if (req_host == page_l || ExtractRegistrableTail(req_host) == ExtractRegistrableTail(page_l)) {
                return false;
            }
        }
    }

    const auto& blocked = AdTrackerDomainSet();
    std::string_view sv(req_host);
    while (true) {
        if (blocked.contains(sv)) return true;
        const size_t dot = sv.find('.');
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
    }
    return false;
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


bool IsCustomBlockedUrl(std::string_view request_url, std::string_view page_host,
                        const std::unordered_set<std::string>& custom_domains) {
    if (custom_domains.empty() || request_url.empty()) return false;
    if (request_url.starts_with("browsebai://") || request_url.starts_with("chrome-extension://") ||
        request_url.starts_with("data:") || request_url.starts_with("blob:")) {
        return false;
    }
    const std::string req_host = ExtractHost(request_url);
    if (req_host.empty()) return false;

    std::string_view sv(req_host);
    while (true) {
        if (custom_domains.contains(std::string(sv))) return true;
        const size_t dot = sv.find('.');
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
    }
    (void)page_host;
    return false;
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


bool IsBlockedAdOrTrackerHost(std::string_view req_host, std::string_view page_host) {
    if (req_host.empty()) return false;
    if (!page_host.empty()) {
        bool has_upper = false;
        for (char c : page_host) {
            if (c >= 'A' && c <= 'Z') { has_upper = true; break; }
        }
        if (!has_upper) {
            if (req_host == page_host || ExtractRegistrableTail(req_host) == ExtractRegistrableTail(page_host)) {
                return false;
            }
        } else {
            const std::string page_l = ToLowerAscii(page_host);
            if (req_host == page_l || ExtractRegistrableTail(req_host) == ExtractRegistrableTail(page_l)) {
                return false;
            }
        }
    }
    const auto& blocked = AdTrackerDomainSet();
    std::string_view sv(req_host);
    while (true) {
        if (blocked.contains(sv)) return true;
        const size_t dot = sv.find('.');
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
    }
    return false;
}


bool IsCustomBlockedHost(std::string_view req_host, std::string_view page_host,
                         const std::unordered_set<std::string>& custom_domains) {
    if (req_host.empty() || custom_domains.empty()) return false;
    if (!page_host.empty() && req_host.size() == page_host.size() && StartsWithLowerNeedle(page_host, req_host)) {
        return false;
    }
    std::string_view sv(req_host);
    while (true) {
        if (custom_domains.contains(std::string(sv))) return true;
        const size_t dot = sv.find('.');
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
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

bool ShouldPrewarmPooledController(bool env_ready, bool has_pooled, bool is_ultralight, bool on_native_start) noexcept {
    return env_ready && !has_pooled && !is_ultralight && on_native_start;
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

bool ShouldBlockMetaSeenUrl(std::string_view url, std::string_view page_host,
                            bool block_stories, bool block_messages, bool block_typing) noexcept {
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

} // namespace browsebai
