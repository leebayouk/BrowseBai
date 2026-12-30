#include "core_logic.hpp"

#include <algorithm>
#include <fstream>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace browsebai {

std::string Trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool IsBenignPopupNavError(int web_error_status) {
    // COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED (14) or CONNECTION_ABORTED (8)
    return web_error_status == 14 || web_error_status == 8;
}

bool ShouldDeferExtensionNavigation(std::string_view url, bool extensions_waking) {
    if (!extensions_waking) return false;
    return url.starts_with("chrome-extension://") || url.starts_with("extension://");
}

bool ShouldRetryExtensionPopupLoad(std::string_view url, bool ext_enabled, bool already_retried, bool used_fallback) {
    if (!ext_enabled || already_retried || used_fallback) return false;
    return url.starts_with("chrome-extension://");
}

bool ShouldShowCustomErrorPage(int http_status_code, bool non_catastrophic_error) {
    if (non_catastrophic_error) return false;
    // WebView2 sets IsSuccess=FALSE for HTTP 4xx/5xx responses (including Google /sorry/index HTTP 429 reCAPTCHA).
    // Preserve the server's actual HTML response whenever an HTTP status >= 400 was received.
    if (http_status_code >= 400) return false;
    return true;
}

namespace {

std::string UrlEncode(std::string_view sv) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(sv.size() * 3);
    for (unsigned char c : sv) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

bool HasScheme(std::string_view s) {
    const size_t pos = s.find("://");
    if (pos == std::string_view::npos || pos == 0) return false;
    for (size_t i = 0; i < pos; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return false;
    }
    return true;
}

bool LooksLikeHostOrIp(std::string_view s) {
    if (s.empty() || s.find(' ') != std::string_view::npos) return false;
    const std::string lower = ToLowerAscii(s);
    if (lower == "localhost" || lower.starts_with("localhost:") || lower.starts_with("localhost/")) {
        return true;
    }
    const size_t slash = s.find('/');
    const std::string_view authority = (slash == std::string_view::npos) ? s : s.substr(0, slash);
    const size_t dot = authority.find('.');
    return dot != std::string_view::npos && dot > 0 && dot + 1 < authority.size();
}

std::optional<std::string> ReadJsonStringAt(std::string_view json, size_t open_quote, size_t& end_pos_out) {
    if (open_quote >= json.size() || json[open_quote] != '"') return std::nullopt;
    std::string out;
    size_t i = open_quote + 1;
    while (i < json.size()) {
        char c = json[i++];
        if (c == '"') {
            end_pos_out = i;
            return out;
        }
        if (c == '\\' && i < json.size()) {
            char esc = json[i++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return std::nullopt;
}

std::optional<std::string> FindJsonStringField(std::string_view json, std::string_view key, size_t start_pos, size_t& next_pos_out) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = start_pos;
    while (true) {
        const size_t k = json.find(needle, pos);
        if (k == std::string_view::npos) return std::nullopt;
        size_t i = k + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != ':') {
            pos = k + needle.size();
            continue;
        }
        ++i;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != '"') {
            pos = i;
            continue;
        }
        return ReadJsonStringAt(json, i, next_pos_out);
    }
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

std::string_view GetSearchEngineTemplate(std::string_view engine_id) {
    if (engine_id == "duckduckgo") return "https://duckduckgo.com/?q=";
    if (engine_id == "brave") return "https://search.brave.com/search?q=";
    if (engine_id == "bing") return "https://www.bing.com/search?q=";
    if (engine_id == "startpage") return "https://www.startpage.com/sp/search?query=";
    return "https://www.google.com/search?q=";
}

std::string_view GetSearchEngineName(std::string_view engine_id) {
    if (engine_id == "duckduckgo") return "DuckDuckGo";
    if (engine_id == "brave") return "Brave Search";
    if (engine_id == "bing") return "Bing";
    if (engine_id == "startpage") return "Startpage";
    if (engine_id == "custom") return "Custom";
    return "Google";
}

std::string ResolveSplitPaneUrl(std::string_view engine_id, std::string_view custom_search_url) {
    if (engine_id == "duckduckgo") return "https://duckduckgo.com/";
    if (engine_id == "brave") return "https://search.brave.com/";
    if (engine_id == "bing") return "https://www.bing.com/";
    if (engine_id == "startpage") return "https://www.startpage.com/";
    if (engine_id == "custom") {
        const std::string origin = ExtractPreconnectOrigin(custom_search_url);
        if (!origin.empty()) return origin + "/";
    }
    return "https://www.google.com/";
}

bool CanOpenDownloadFile(bool is_completed, bool has_save_path, bool file_exists) noexcept {
    return is_completed && has_save_path && file_exists;
}

bool IsDownloadedBodyComplete(size_t received_bytes, int64_t expected_content_length) noexcept {
    if (received_bytes == 0) return false;
    if (expected_content_length > 0) {
        return received_bytes == static_cast<size_t>(expected_content_length);
    }
    return true;
}

bool IsPathUnderDirectory(std::string_view path_lower, std::string_view dir_lower) noexcept {
    auto is_sep = [](char c) noexcept { return c == '\\' || c == '/'; };
    while (!dir_lower.empty() && is_sep(dir_lower.back())) dir_lower.remove_suffix(1);
    while (!path_lower.empty() && is_sep(path_lower.back())) path_lower.remove_suffix(1);
    if (dir_lower.empty() || path_lower.size() < dir_lower.size()) return false;
    for (size_t i = 0; i < dir_lower.size(); ++i) {
        const char a = is_sep(path_lower[i]) ? '/' : path_lower[i];
        const char b = is_sep(dir_lower[i]) ? '/' : dir_lower[i];
        if (a != b) return false;
    }
    return path_lower.size() == dir_lower.size() || is_sep(path_lower[dir_lower.size()]);
}

uint64_t ClampIdleMinutes(uint64_t minutes) noexcept {
    return std::min<uint64_t>(minutes, 43200ULL);
}

std::string SanitizeConfigValue(std::string_view raw) {
    std::string s(raw);
    for (char& c : s) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return s;
}

std::string_view StripConfigLineEndingAndBom(std::string_view line, bool is_first_line) noexcept {
    if (is_first_line && line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEFu &&
        static_cast<unsigned char>(line[1]) == 0xBBu &&
        static_cast<unsigned char>(line[2]) == 0xBFu) {
        line.remove_prefix(3);
    }
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    return line;
}

bool IsInternalPageUrl(std::string_view url) {
    const std::string lower = ToLowerAscii(Trim(url));
    return lower == kNewTabUrl || lower == kSettingsUrl || lower == kBookmarksUrl ||
           lower == kHistoryUrl || lower == kExtensionsUrl || lower == kDownloadsUrl ||
           lower == kTasksUrl;
}

std::string NormalizeAddressInput(std::string_view raw_input, std::string_view search_template) {
    const std::string trimmed = Trim(raw_input);
    if (trimmed.empty()) return std::string(kNewTabUrl);
    const std::string lower = ToLowerAscii(trimmed);
    if (IsInternalPageUrl(lower)) return lower;
    if (lower.starts_with("about:") || lower.starts_with("edge:") || HasScheme(trimmed)) {
        return trimmed;
    }
    if (LooksLikeHostOrIp(trimmed)) {
        if (lower.starts_with("localhost") || lower.starts_with("127.") || lower.starts_with("192.168.")) {
            return "http://" + trimmed;
        }
        return "https://" + trimmed;
    }
    return std::string(search_template) + UrlEncode(trimmed);
}

std::string ExtractHost(std::string_view url) {
    const size_t scheme_pos = url.find("://");
    size_t start = (scheme_pos == std::string_view::npos) ? 0 : scheme_pos + 3;
    if (start >= url.size()) return {};
    size_t end = url.find_first_of("/?#", start);
    std::string_view authority = (end == std::string_view::npos)
                                     ? url.substr(start)
                                     : url.substr(start, end - start);
    const size_t at = authority.rfind('@');
    if (at != std::string_view::npos) authority = authority.substr(at + 1);
    if (!authority.empty() && authority.front() == '[') {
        const size_t rb = authority.find(']');
        if (rb != std::string_view::npos) {
            authority = authority.substr(0, rb + 1);
        }
    } else {
        const size_t colon = authority.find(':');
        if (colon != std::string_view::npos) authority = authority.substr(0, colon);
    }
    std::string host = ToLowerAscii(authority);
    while (!host.empty() && host.back() == '.') host.pop_back();
    if (host.starts_with("www.")) host.erase(0, 4);
    return host;
}

std::optional<SemVer> ParseSemVer(std::string_view text) {
    std::string s = Trim(text);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    const size_t dash = s.find('-');
    if (dash != std::string::npos) s.resize(dash);

    SemVer v{};
    size_t pos = 0;
    auto parse_part = [&](int& out) -> bool {
        if (pos > s.size()) return false;
        size_t dot = s.find('.', pos);
        std::string_view token = (dot == std::string::npos)
                                     ? std::string_view(s).substr(pos)
                                     : std::string_view(s).substr(pos, dot - pos);
        if (token.empty()) return false;
        int val = 0;
        auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), val);
        if (ec != std::errc{} || ptr != token.data() + token.size() || val < 0) return false;
        out = val;
        pos = (dot == std::string::npos) ? s.size() + 1 : dot + 1;
        return true;
    };

    if (!parse_part(v.major)) return std::nullopt;
    if (!parse_part(v.minor)) return std::nullopt;
    if (pos <= s.size() && !parse_part(v.patch)) return std::nullopt;
    return v;
}

bool IsNewerVersion(std::string_view current_ver, std::string_view candidate_ver) {
    const auto cur = ParseSemVer(current_ver);
    const auto cand = ParseSemVer(candidate_ver);
    return cur && cand && (*cand > *cur);
}

std::optional<std::string> ParseSha256SumsForFile(std::string_view sums_content,
                                                  std::string_view target_filename) {
    const std::string target_lower = ToLowerAscii(target_filename);
    std::istringstream iss{std::string(sums_content)};
    std::string line;
    while (std::getline(iss, line)) {
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        size_t sep = trimmed.find_first_of(" \t");
        if (sep == std::string::npos) continue;

        std::string hash = ToLowerAscii(trimmed.substr(0, sep));
        if (hash.size() != 64) continue;
        bool hex_ok = std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
            return std::isxdigit(c) != 0;
        });
        if (!hex_ok) continue;

        std::string fname = Trim(trimmed.substr(sep));
        if (!fname.empty() && fname[0] == '*') fname.erase(0, 1);
        const size_t slash = fname.find_last_of("/\\");
        if (slash != std::string::npos) fname = fname.substr(slash + 1);
        if (ToLowerAscii(fname) == target_lower) return hash;
    }
    return std::nullopt;
}

ParsedGitHubRelease ParseGitHubReleaseJson(std::string_view json) {
    ParsedGitHubRelease out;
    size_t next = 0;
    if (auto tag = FindJsonStringField(json, "tag_name", 0, next)) {
        out.tag_name = *tag;
    } else {
        return out;
    }

    size_t name_next = 0;
    if (auto rname = FindJsonStringField(json, "name", 0, name_next)) {
        out.release_name = *rname;
    }

    size_t pos = 0;
    std::string fallback_zip_url;
    std::string fallback_zip_name;
    while (true) {
        size_t after = 0;
        auto url = FindJsonStringField(json, "browser_download_url", pos, after);
        if (!url) break;
        pos = after;

        const std::string lower = ToLowerAscii(*url);
        const size_t slash = url->find_last_of('/');
        const std::string fname = (slash != std::string::npos) ? url->substr(slash + 1) : *url;
        const std::string fname_lower = ToLowerAscii(fname);

        if (fname_lower == "sha256sums.txt" || lower.ends_with("/sha256sums.txt")) {
            out.sums_download_url = *url;
        } else if (fname_lower.ends_with(".zip")) {
            if (fname_lower.find("win64") != std::string::npos || fname_lower.find("x64") != std::string::npos) {
                out.zip_download_url = *url;
                out.zip_asset_name = fname;
            } else if (fallback_zip_url.empty() && fname_lower.find("source") == std::string::npos) {
                fallback_zip_url = *url;
                fallback_zip_name = fname;
            }
        }
    }

    if (out.zip_download_url.empty() && !fallback_zip_url.empty()) {
        out.zip_download_url = fallback_zip_url;
        out.zip_asset_name = fallback_zip_name;
    }

    out.valid = !out.tag_name.empty();
    return out;
}

std::string ExtractReleaseTagFromRedirectUrl(std::string_view location_url) {
    std::string s = Trim(location_url);
    if (s.empty()) return {};
    const size_t q = s.find_first_of("?#");
    if (q != std::string::npos) s.resize(q);
    while (!s.empty() && s.back() == '/') s.pop_back();

    static constexpr std::string_view kMarker = "/releases/tag/";
    const size_t pos = ToLowerAscii(s).rfind(kMarker);
    if (pos == std::string::npos) return {};
    std::string tag = s.substr(pos + kMarker.size());
    if (tag.empty() || tag.find('/') != std::string::npos) return {};
    // Require at least one digit so non-version pages are rejected
    if (std::none_of(tag.begin(), tag.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        return {};
    }
    return tag;
}

bool IsValidExtensionId(std::string_view id) {
    if (id.size() != 32) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        const char lc = static_cast<char>(std::tolower(c));
        return lc >= 'a' && lc <= 'p';
    });
}

ParsedStoreRequest ParseExtensionStoreInput(std::string_view input, ExtensionStoreKind default_store) {
    ParsedStoreRequest out;
    std::string s = Trim(input);
    if (s.empty()) return out;

    const std::string lower = ToLowerAscii(s);
    ExtensionStoreKind store = default_store;
    if (lower.find("microsoftedge.microsoft.com") != std::string::npos ||
        lower.find("edge.microsoft.com") != std::string::npos) {
        store = ExtensionStoreKind::EdgeAddons;
    } else if (lower.find("chromewebstore.google.com") != std::string::npos ||
               lower.find("chrome.google.com/webstore") != std::string::npos) {
        store = ExtensionStoreKind::ChromeWebStore;
    }

    // Strip query string and fragment
    const size_t qpos = s.find_first_of("?#");
    if (qpos != std::string::npos) s.resize(qpos);
    while (!s.empty() && s.back() == '/') s.pop_back();

    std::string ext_id;
    if (IsValidExtensionId(s)) {
        ext_id = ToLowerAscii(s);
    } else {
        // Scan path segments right-to-left for a 32-char a-p extension ID
        size_t end = s.size();
        while (end > 0) {
            const size_t slash = s.rfind('/', end - 1);
            const size_t start = (slash == std::string::npos) ? 0 : slash + 1;
            const std::string_view seg(s.data() + start, end - start);
            if (IsValidExtensionId(seg)) {
                ext_id = ToLowerAscii(seg);
                break;
            }
            if (slash == std::string::npos) break;
            end = slash;
        }
    }

    if (ext_id.empty()) return out;

    out.valid = true;
    out.store = store;
    out.extension_id = ext_id;
    if (store == ExtensionStoreKind::EdgeAddons) {
        out.download_url =
            "https://edge.microsoft.com/extensionwebstorebase/v1/crx?response=redirect"
            "&prod=chromiumcrx&prodchannel=&x=id%3D" + ext_id + "%26installsource%3Dondemand%26uc";
    } else {
        out.download_url =
            "https://clients2.google.com/service/update2/crx?response=redirect"
            "&prodversion=145.0.0.0&acceptformat=crx2,crx3&x=id%3D" + ext_id + "%26uc";
    }
    return out;
}

std::optional<size_t> FindCrxZipPayloadOffset(const uint8_t* data, size_t size) {
    if (!data || size < 16) return std::nullopt;
    // Already a raw ZIP (PK\x03\x04)
    if (data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04) {
        return 0;
    }
    // CRX magic "Cr24"
    if (data[0] != 'C' || data[1] != 'r' || data[2] != '2' || data[3] != '4') {
        return std::nullopt;
    }
    const uint32_t version = ReadLe32(data + 4);
    if (version == 3) {
        const uint32_t header_len = ReadLe32(data + 8);
        const size_t offset = 12ULL + static_cast<size_t>(header_len);
        if (offset + 4 <= size &&
            data[offset] == 'P' && data[offset + 1] == 'K' &&
            data[offset + 2] == 0x03 && data[offset + 3] == 0x04) {
            return offset;
        }
        return std::nullopt;
    }
    if (version == 2) {
        const uint32_t pub_len = ReadLe32(data + 8);
        const uint32_t sig_len = ReadLe32(data + 12);
        const size_t offset = 16ULL + static_cast<size_t>(pub_len) + static_cast<size_t>(sig_len);
        if (offset + 4 <= size &&
            data[offset] == 'P' && data[offset + 1] == 'K' &&
            data[offset + 2] == 0x03 && data[offset + 3] == 0x04) {
            return offset;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::string ExtractManifestName(std::string_view manifest_json) {
    size_t next = 0;
    if (auto name = FindJsonStringField(manifest_json, "name", 0, next)) {
        if (!name->empty() && !name->starts_with("__MSG_")) {
            return *name;
        }
    }
    size_t snext = 0;
    if (auto sname = FindJsonStringField(manifest_json, "short_name", 0, snext)) {
        if (!sname->empty() && !sname->starts_with("__MSG_")) {
            return *sname;
        }
    }
    return {};
}

std::string ExtractManifestDefaultLocale(std::string_view manifest_json) {
    size_t next = 0;
    if (auto loc = FindJsonStringField(manifest_json, "default_locale", 0, next)) {
        return *loc;
    }
    return {};
}

std::string ExtractManifestMessageKey(std::string_view manifest_json) {
    auto extract_key = [](std::string_view val) -> std::string {
        if (val.size() > 8 && val.starts_with("__MSG_") && val.ends_with("__")) {
            return std::string(val.substr(6, val.size() - 8));
        }
        return {};
    };
    size_t next = 0;
    if (auto name = FindJsonStringField(manifest_json, "name", 0, next)) {
        auto k = extract_key(*name);
        if (!k.empty()) return k;
    }
    size_t snext = 0;
    if (auto sname = FindJsonStringField(manifest_json, "short_name", 0, snext)) {
        auto k = extract_key(*sname);
        if (!k.empty()) return k;
    }
    return {};
}

std::string LookupLocaleMessage(std::string_view messages_json, std::string_view key) {
    if (key.empty() || messages_json.empty()) return {};
    const std::string lower_json = ToLowerAscii(messages_json);
    const std::string needle = "\"" + ToLowerAscii(key) + "\"";
    size_t pos = 0;
    while (true) {
        const size_t k = lower_json.find(needle, pos);
        if (k == std::string::npos) return {};
        size_t i = k + needle.size();
        while (i < messages_json.size() && std::isspace(static_cast<unsigned char>(messages_json[i]))) ++i;
        if (i >= messages_json.size() || messages_json[i] != ':') {
            pos = k + needle.size();
            continue;
        }
        ++i;
        while (i < messages_json.size() && std::isspace(static_cast<unsigned char>(messages_json[i]))) ++i;
        if (i >= messages_json.size() || messages_json[i] != '{') {
            pos = i;
            continue;
        }
        const size_t obj_end = messages_json.find('}', i);
        const std::string_view obj = (obj_end == std::string_view::npos)
                                         ? messages_json.substr(i)
                                         : messages_json.substr(i, obj_end - i + 1);
        size_t next = 0;
        if (auto msg = FindJsonStringField(obj, "message", 0, next)) {
            if (!msg->empty()) return *msg;
        }
        pos = i + 1;
    }
}

bool ShouldSuspendTab(const TabSuspendState& state, uint64_t now_ms, uint64_t idle_threshold_ms) {
    if (idle_threshold_ms == 0 || state.is_active || state.is_pinned || state.is_audible || state.is_suspended) {
        return false;
    }
    if (now_ms < state.last_active_ms) return false;
    return (now_ms - state.last_active_ms) >= idle_threshold_ms;
}

bool ShouldHardDiscardTab(const TabSuspendState& state, uint64_t now_ms, uint64_t discard_threshold_ms) {
    if (discard_threshold_ms == 0 || state.is_active || state.is_pinned || state.is_audible || !state.is_suspended) {
        return false;
    }
    if (now_ms < state.last_active_ms) return false;
    return (now_ms - state.last_active_ms) >= discard_threshold_ms;
}

bool IsRestorableTabUrl(std::string_view url) {
    const std::string t = Trim(url);
    if (t.empty()) return false;
    const std::string lower = ToLowerAscii(t);
    if (lower == "about:blank" || IsInternalPageUrl(lower)) return false;
    return lower.starts_with("http://") || lower.starts_with("https://");
}

void AppendJsonEscaped(std::string& out, std::string_view s) {
    out.reserve(out.size() + s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out.append("\\\"", 2); break;
            case '\\': out.append("\\\\", 2); break;
            case '\b': out.append("\\b", 2); break;
            case '\f': out.append("\\f", 2); break;
            case '\n': out.append("\\n", 2); break;
            case '\r': out.append("\\r", 2); break;
            case '\t': out.append("\\t", 2); break;
            case '<': out.append("\\u003c", 6); break;
            case '>': out.append("\\u003e", 6); break;
            case '&': out.append("\\u0026", 6); break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out.append(buf, 6);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
}

std::string JsonEscape(std::string_view s) {
    std::string out;
    AppendJsonEscaped(out, s);
    return out;
}

std::string HtmlEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}


UrlSecurityKind ClassifyUrlSecurity(std::string_view url) {
    const std::string lower = ToLowerAscii(Trim(url));
    if (lower.empty() || IsInternalPageUrl(lower) || lower.starts_with("about:")) {
        return UrlSecurityKind::Internal;
    }
    if (lower.starts_with("https://")) {
        return UrlSecurityKind::SecureHttps;
    }
    if (lower.starts_with("http://")) {
        return UrlSecurityKind::InsecureHttp;
    }
    return UrlSecurityKind::Neutral;
}

namespace {

inline char FoldLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool ContainsLowerNeedle(std::string_view haystack, std::string_view lower_needle) noexcept {
    if (lower_needle.empty()) return true;
    if (haystack.size() < lower_needle.size()) return false;
    const size_t limit = haystack.size() - lower_needle.size();
    const char first = lower_needle[0];
    for (size_t i = 0; i <= limit; ++i) {
        if (FoldLowerAscii(haystack[i]) != first) continue;
        size_t j = 1;
        while (j < lower_needle.size() && FoldLowerAscii(haystack[i + j]) == lower_needle[j]) {
            ++j;
        }
        if (j == lower_needle.size()) return true;
    }
    return false;
}

bool StartsWithLowerNeedle(std::string_view text, std::string_view lower_needle) noexcept {
    if (text.size() < lower_needle.size()) return false;
    for (size_t i = 0; i < lower_needle.size(); ++i) {
        if (FoldLowerAscii(text[i]) != lower_needle[i]) return false;
    }
    return true;
}

} // namespace

std::vector<AutocompleteCandidate> FilterAutocompleteSuggestions(
    std::string_view query,
    const std::vector<AutocompleteCandidate>& pool,
    size_t max_results) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty() || max_results == 0) return {};

    struct Scored {
        int score = 0;
        size_t order = 0;
        const AutocompleteCandidate* item = nullptr;
    };
    std::vector<Scored> scored;
    scored.reserve(std::min<size_t>(pool.size(), 64));
    std::unordered_set<std::string> seen_urls;
    seen_urls.reserve(std::min<size_t>(pool.size(), 64));

    for (size_t idx = 0; idx < pool.size(); ++idx) {
        const auto& c = pool[idx];
        if (c.url.empty()) continue;
        // Fast reject without allocating before full scoring
        const bool url_has = ContainsLowerNeedle(c.url, q);
        const bool title_has = !url_has && ContainsLowerNeedle(c.title, q);
        if (!url_has && !title_has) continue;

        const std::string host_l = ExtractHost(c.url);
        int score = 0;
        if (host_l.starts_with(q)) score = 100;
        else if (StartsWithLowerNeedle(c.url, q)) score = 90;
        else if (StartsWithLowerNeedle(c.title, q)) score = 80;
        else if (host_l.find(q) != std::string::npos) score = 65;
        else if (title_has || ContainsLowerNeedle(c.title, q)) score = 50;
        else score = 35;

        if (c.is_bookmark) score += 20;
        std::string url_l = ToLowerAscii(c.url);
        if (!seen_urls.insert(std::move(url_l)).second) continue;
        scored.push_back({score, idx, &c});
    }

    const size_t n = std::min(max_results, scored.size());
    std::partial_sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(n), scored.end(),
                      [](const Scored& a, const Scored& b) {
                          return (a.score != b.score) ? (a.score > b.score) : (a.order < b.order);
                      });

    std::vector<AutocompleteCandidate> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(*scored[i].item);
    }
    return out;
}




namespace {

std::string CleanRelativeManifestPath(std::string s) {
    s = Trim(s);
    while (s.starts_with("./") || s.starts_with(".\\")) s.erase(0, 2);
    while (!s.empty() && (s.front() == '/' || s.front() == '\\')) s.erase(0, 1);
    return s;
}

std::string_view FindJsonSubObject(std::string_view src, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = 0;
    while (true) {
        const size_t k = src.find(needle, pos);
        if (k == std::string_view::npos) return {};
        size_t i = k + needle.size();
        while (i < src.size() && std::isspace(static_cast<unsigned char>(src[i]))) ++i;
        if (i >= src.size() || src[i] != ':') { pos = k + needle.size(); continue; }
        ++i;
        while (i < src.size() && std::isspace(static_cast<unsigned char>(src[i]))) ++i;
        if (i >= src.size() || src[i] != '{') { pos = i; continue; }
        int depth = 0;
        bool in_str = false, esc = false;
        for (size_t j = i; j < src.size(); ++j) {
            char c = src[j];
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') ++depth;
                else if (c == '}') {
                    --depth;
                    if (depth == 0) return src.substr(i, j - i + 1);
                }
            }
        }
        return {};
    }
}

bool IsRasterImagePath(std::string_view rel) {
    const std::string l = ToLowerAscii(rel);
    if (l.empty() || l.ends_with(".svg")) return false;
    return l.ends_with(".png") || l.ends_with(".ico") || l.ends_with(".jpg") ||
           l.ends_with(".jpeg") || l.ends_with(".bmp") || l.ends_with(".webp") ||
           l.ends_with(".gif");
}

} // namespace

ExtensionUiTarget ExtractManifestUiTarget(std::string_view manifest_json) {
    // 1. Check action.default_popup / browser_action.default_popup / page_action.default_popup
    for (std::string_view act_key : {std::string_view("action"), std::string_view("browser_action"), std::string_view("page_action")}) {
        auto act_obj = FindJsonSubObject(manifest_json, act_key);
        if (act_obj.empty()) continue;
        size_t next = 0;
        if (auto val = FindJsonStringField(act_obj, "default_popup", 0, next)) {
            std::string rel = CleanRelativeManifestPath(*val);
            if (!rel.empty() && rel.find(".htm") != std::string::npos) {
                return {rel, true};
            }
        }
    }
    // 2. Direct top-level default_popup fallback
    {
        size_t next = 0;
        if (auto val = FindJsonStringField(manifest_json, "default_popup", 0, next)) {
            std::string rel = CleanRelativeManifestPath(*val);
            if (!rel.empty() && rel.find(".htm") != std::string::npos) {
                return {rel, true};
            }
        }
    }
    // 3. Check side_panel.default_path (MV3 side panel UI)
    auto side_panel = FindJsonSubObject(manifest_json, "side_panel");
    if (!side_panel.empty()) {
        size_t next = 0;
        if (auto val = FindJsonStringField(side_panel, "default_path", 0, next)) {
            std::string rel = CleanRelativeManifestPath(*val);
            if (!rel.empty() && rel.find(".htm") != std::string::npos) {
                return {rel, true};
            }
        }
    }
    // 4. Fallback to options_page or options_ui.page
    for (std::string_view key : {std::string_view("options_page"), std::string_view("default_path")}) {
        size_t next = 0;
        if (auto val = FindJsonStringField(manifest_json, key, 0, next)) {
            std::string rel = CleanRelativeManifestPath(*val);
            if (!rel.empty() && rel.find(".htm") != std::string::npos) {
                return {rel, false};
            }
        }
    }
    auto opt_ui = FindJsonSubObject(manifest_json, "options_ui");
    if (!opt_ui.empty()) {
        size_t next = 0;
        if (auto val = FindJsonStringField(opt_ui, "page", 0, next)) {
            std::string rel = CleanRelativeManifestPath(*val);
            if (!rel.empty() && rel.find(".htm") != std::string::npos) {
                return {rel, false};
            }
        }
    }
    return {};
}

std::string ExtractManifestPopupOrOptions(std::string_view manifest_json) {
    return ExtractManifestUiTarget(manifest_json).rel_path;
}

std::string ExtractManifestIconPath(std::string_view manifest_json) {
    auto pick_from_object = [&](std::string_view obj) -> std::string {
        static constexpr std::string_view kSizes[] = {
            "32", "48", "64", "38", "24", "19", "128", "16", "96", "256"
        };
        for (auto sz : kSizes) {
            size_t next = 0;
            if (auto val = FindJsonStringField(obj, sz, 0, next)) {
                auto p = CleanRelativeManifestPath(*val);
                if (IsRasterImagePath(p)) return p;
            }
        }
        // Fallback: first raster image string inside the object for non-standard keys
        size_t pos = 0;
        while (pos < obj.size()) {
            const size_t colon = obj.find(':', pos);
            if (colon == std::string_view::npos) break;
            size_t i = colon + 1;
            while (i < obj.size() && std::isspace(static_cast<unsigned char>(obj[i]))) ++i;
            if (i < obj.size() && obj[i] == '"') {
                size_t next = 0;
                if (auto val = ReadJsonStringAt(obj, i, next)) {
                    auto p = CleanRelativeManifestPath(*val);
                    if (IsRasterImagePath(p)) return p;
                    pos = next;
                    continue;
                }
            }
            pos = colon + 1;
        }
        return {};
    };

    // 1. Prefer action.default_icon / browser_action.default_icon / page_action.default_icon
    for (std::string_view act_key : {std::string_view("action"), std::string_view("browser_action"), std::string_view("page_action")}) {
        auto act_obj = FindJsonSubObject(manifest_json, act_key);
        if (act_obj.empty()) continue;
        auto di_obj = FindJsonSubObject(act_obj, "default_icon");
        if (!di_obj.empty()) {
            auto p = pick_from_object(di_obj);
            if (!p.empty()) return p;
        }
        size_t next = 0;
        if (auto di_str = FindJsonStringField(act_obj, "default_icon", 0, next)) {
            auto p = CleanRelativeManifestPath(*di_str);
            if (IsRasterImagePath(p)) return p;
        }
    }

    // 2. Fallback to top-level "icons" object
    auto icons_obj = FindJsonSubObject(manifest_json, "icons");
    if (!icons_obj.empty()) {
        auto p = pick_from_object(icons_obj);
        if (!p.empty()) return p;
    }

    return {};
}

std::string ExtractExtensionPathFromPreferences(std::string_view prefs_json, std::string_view ext_id) {
    if (prefs_json.empty() || ext_id.empty()) return {};
    auto ext_obj = FindJsonSubObject(prefs_json, ext_id);
    if (ext_obj.empty()) return {};
    size_t next = 0;
    if (auto p = FindJsonStringField(ext_obj, "path", 0, next)) {
        return Trim(*p);
    }
    return {};
}

std::string MakePermissionKey(std::string_view host, std::string_view kind) {
    return ToLowerAscii(Trim(host)) + "|" + ToLowerAscii(Trim(kind));
}

std::string_view PermissionKindDisplayName(std::string_view kind) {
    if (kind == "camera") return "Camera";
    if (kind == "microphone") return "Microphone";
    if (kind == "geolocation") return "Location";
    if (kind == "notifications") return "Notifications";
    if (kind == "clipboard") return "Clipboard";
    return "Site Permission";
}

std::string ExportBookmarksNetscapeHtml(const std::vector<BookmarkExportItem>& bookmarks) {
    std::ostringstream out;
    out << "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
        << "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
        << "<TITLE>BrowseBai Bookmarks</TITLE>\n"
        << "<H1>Bookmarks</H1>\n"
        << "<DL><p>\n";
    for (const auto& bm : bookmarks) {
        if (bm.url.empty()) continue;
        out << "    <DT><A HREF=\"" << HtmlEscape(bm.url) << "\">"
            << HtmlEscape(bm.title.empty() ? bm.url : bm.title) << "</A>\n";
    }
    out << "</DL><p>\n";
    return out.str();
}

std::vector<BookmarkExportItem> ImportBookmarksNetscapeHtml(std::string_view html) {
    std::vector<BookmarkExportItem> out;
    const std::string lower = ToLowerAscii(html);
    size_t pos = 0;
    while (true) {
        const size_t a_start = lower.find("<a ", pos);
        if (a_start == std::string::npos) break;
        const size_t tag_end = lower.find('>', a_start);
        if (tag_end == std::string::npos) break;
        const size_t close_a = lower.find("</a>", tag_end);
        if (close_a == std::string::npos) break;

        const std::string_view attrs_lower = std::string_view(lower).substr(a_start, tag_end - a_start);
        const std::string_view attrs_orig = html.substr(a_start, tag_end - a_start);
        const size_t href_pos = attrs_lower.find("href=");
        if (href_pos != std::string_view::npos) {
            size_t v_start = href_pos + 5;
            if (v_start < attrs_orig.size() && (attrs_orig[v_start] == '"' || attrs_orig[v_start] == '\'')) {
                const char quote = attrs_orig[v_start++];
                const size_t v_end = attrs_orig.find(quote, v_start);
                if (v_end != std::string_view::npos) {
                    std::string url = Trim(attrs_orig.substr(v_start, v_end - v_start));
                    std::string title = Trim(html.substr(tag_end + 1, close_a - tag_end - 1));
                    if (url.starts_with("http://") || url.starts_with("https://")) {
                        out.push_back({title.empty() ? url : title, url});
                    }
                }
            }
        }
        pos = close_a + 4;
    }
    return out;
}

std::string BuildErrorPageHtml(std::string_view failed_url, std::string_view error_name) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Page Unavailable - BrowseBai</title>"
      << "<style>*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,sans-serif}"
      << "body{background:#0e121a;color:#e2e8f0;min-height:100vh;display:flex;align-items:center;justify-content:center;padding:28px}"
      << ".box{max-width:520px;width:100%;background:#141a24;border:1px solid #253044;border-radius:16px;padding:28px}"
      << ".code{display:inline-block;font-size:12px;font-weight:600;color:#f59e0b;background:rgba(245,158,11,.14);border:1px solid rgba(245,158,11,.35);border-radius:999px;padding:3px 10px;margin-bottom:14px}"
      << "h1{font-size:21px;font-weight:700;margin-bottom:8px}"
      << ".url{font-size:13px;color:#94a3b8;word-break:break-all;margin-bottom:20px}"
      << ".actions{display:flex;gap:10px;flex-wrap:wrap}"
      << "a,button{background:#182030;color:#e2e8f0;border:1px solid #253044;border-radius:9px;padding:9px 16px;font-size:13px;font-weight:600;text-decoration:none;cursor:pointer}"
      << "a.primary{background:#38bdf8;color:#0b111a;border-color:#38bdf8}"
      << "a.primary:hover{background:#7dd3fc}"
      << "a:hover{border-color:#38bdf8}"
      << "</style></head><body><div class='box'>"
      << "<div class='code'>" << HtmlEscape(error_name) << "</div>"
      << "<h1>This page could not be reached</h1>"
      << "<div class='url'>" << HtmlEscape(failed_url) << "</div>"
      << "<div class='actions'>"
      << "<a class='primary' href='" << HtmlEscape(failed_url) << "'>Try Again</a>"
      << "<a href='browsebai://newtab'>Back to Start Page</a>"
      << "</div></div></body></html>";
    return h.str();
}


bool ShouldAutoInstallUpdate(std::string_view current_ver,
                             std::string_view latest_tag,
                             std::string_view last_attempted_tag,
                             bool auto_install_enabled) {
    if (!auto_install_enabled) return false;
    if (!IsNewerVersion(current_ver, latest_tag)) return false;
    const std::string latest_norm = ToLowerAscii(Trim(latest_tag));
    const std::string attempted_norm = ToLowerAscii(Trim(last_attempted_tag));
    if (!attempted_norm.empty() && latest_norm == attempted_norm) {
        return false; // Prevent bootloop if the previous attempt did not replace the binary
    }
    return true;
}

bool DoesExeVersionSatisfyTag(std::string_view exe_file_ver, std::string_view target_tag) {
    const auto exe_v = ParseSemVer(exe_file_ver);
    const auto tgt_v = ParseSemVer(target_tag);
    if (!exe_v || !tgt_v) return false;
    return !(*tgt_v > *exe_v);
}

std::string SanitizeCacheFilename(std::string_view host) {
    std::string out;
    out.reserve(host.size());
    for (unsigned char c : host) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_') {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    while (!out.empty() && out.front() == '.') out.erase(out.begin());
    while (!out.empty() && out.back() == '.') out.pop_back();
    if (out.size() > 80) out.resize(80);
    return out;
}


CrxDownloadMatch DetectCrxExtensionDownload(std::string_view download_url,
                                            std::string_view filename,
                                            std::string_view active_tab_url) {
    CrxDownloadMatch out;
    const std::string dl_l = ToLowerAscii(Trim(download_url));
    const std::string fn_l = ToLowerAscii(Trim(filename));
    const std::string tab_l = ToLowerAscii(Trim(active_tab_url));

    const bool fn_is_crx = fn_l.ends_with(".crx");
    const bool url_is_crx =
        dl_l.find(".crx") != std::string::npos ||
        dl_l.find("clients2.google.com/service/update2/crx") != std::string::npos ||
        dl_l.find("clients2.googleusercontent.com/crx") != std::string::npos ||
        dl_l.find("edge.microsoft.com/extensionwebstorebase") != std::string::npos;

    if (!fn_is_crx && !url_is_crx) return out;
    out.is_crx = true;

    if (dl_l.find("edge.microsoft.com") != std::string::npos ||
        tab_l.find("microsoftedge.microsoft.com") != std::string::npos ||
        tab_l.find("edge.microsoft.com") != std::string::npos) {
        out.store = ExtensionStoreKind::EdgeAddons;
    } else {
        out.store = ExtensionStoreKind::ChromeWebStore;
    }

    // 1. Best source: active tab Chrome Web Store / Edge Add-ons URL
    if (!active_tab_url.empty()) {
        const auto parsed = ParseExtensionStoreInput(active_tab_url, out.store);
        if (parsed.valid && IsValidExtensionId(parsed.extension_id)) {
            out.extension_id = parsed.extension_id;
            out.store = parsed.store;
            return out;
        }
    }

    // 2. Scan filename for a 32-char [a-p] extension ID (e.g. ejoleppdfqjdndddcjoehopknmiglojp_10843.crx)
    auto find_id_in = [](std::string_view s) -> std::string {
        size_t run_start = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            const bool valid_ch = (i < s.size()) && (s[i] >= 'a' && s[i] <= 'p');
            if (!valid_ch) {
                if (i - run_start == 32) {
                    return std::string(s.substr(run_start, 32));
                }
                run_start = i + 1;
            }
        }
        return {};
    };

    if (auto id = find_id_in(fn_l); !id.empty()) {
        out.extension_id = std::move(id);
        return out;
    }

    // 3. Scan download URL query/path for id=<32chars> or id%3d<32chars>
    for (std::string_view marker : {std::string_view("id%3d"), std::string_view("id=")}) {
        const size_t pos = dl_l.find(marker);
        if (pos != std::string::npos && pos + marker.size() + 32 <= dl_l.size()) {
            const std::string cand = dl_l.substr(pos + marker.size(), 32);
            if (IsValidExtensionId(cand)) {
                out.extension_id = cand;
                return out;
            }
        }
    }
    if (auto id = find_id_in(dl_l); !id.empty()) {
        out.extension_id = std::move(id);
    }
    return out;
}

std::string BuildExtensionFallbackPopupHtml(std::string_view ext_name,
                                            std::string_view ext_id,
                                            bool enabled,
                                            std::string_view accent_hex) {
    const std::string name_esc = HtmlEscape(ext_name.empty() ? ext_id : ext_name);
    const std::string id_esc = HtmlEscape(ext_id);
    const std::string acc = accent_hex.empty() ? "#38bdf8" : std::string(accent_hex);
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
      << "<style>*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,sans-serif}"
      << "body{background:#121824;color:#e2e8f0;padding:16px;min-width:310px}"
      << ".head{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:12px}"
      << ".title{font-size:15px;font-weight:700;color:#f1f5f9;word-break:break-word}"
      << ".badge{font-size:11px;font-weight:600;padding:3px 9px;border-radius:999px;white-space:nowrap;"
      << (enabled ? "background:rgba(16,185,129,.16);color:#34d399;border:1px solid rgba(16,185,129,.35)}"
                  : "background:rgba(148,163,184,.14);color:#94a3b8;border:1px solid rgba(148,163,184,.3)}")
      << ".desc{font-size:12.5px;color:#94a3b8;line-height:1.45;margin-bottom:16px}"
      << ".btns{display:flex;gap:8px;flex-wrap:wrap}"
      << "button{flex:1;background:#1a2232;color:#e2e8f0;border:1px solid #2b3548;border-radius:9px;"
      << "padding:8px 12px;font-size:12.5px;font-weight:600;cursor:pointer}"
      << "button.primary{background:" << acc << ";color:#0b0f17;border-color:" << acc << "}"
      << "button:hover{filter:brightness(1.08)}"
      << "</style></head><body>"
      << "<div class='head'><div class='title'>" << name_esc << "</div>"
      << "<div class='badge'>" << (enabled ? "Active" : "Disabled") << "</div></div>"
      << "<div class='desc'>This extension runs automatically in the background and does not declare a separate popup page.</div>"
      << "<div class='btns'>"
      << "<button class='primary' onclick=\"window.chrome.webview.postMessage('ext_popup_toggle:" << id_esc << ":" << (enabled ? "0" : "1") << "')\">"
      << (enabled ? "Disable Extension" : "Enable Extension") << "</button>"
      << "<button onclick=\"window.chrome.webview.postMessage('ext_popup_reload:" << id_esc << "')\">Reload</button>"
      << "<button onclick=\"window.chrome.webview.postMessage('ext_popup_mgr:')\">Manage</button>"
      << "</div></body></html>";
    return h.str();
}


std::string BuildExtensionLoadingPopupHtml(std::string_view ext_name, std::string_view accent_hex) {
    const std::string name_esc = HtmlEscape(ext_name.empty() ? "Extension" : ext_name);
    const std::string acc = accent_hex.empty() ? "#38bdf8" : std::string(accent_hex);
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
      << "<style>*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,sans-serif}"
      << "body{background:#121824;color:#e2e8f0;padding:24px 18px;min-width:300px;display:flex;align-items:center;gap:12px}"
      << ".spin{width:18px;height:18px;border:2.5px solid #243044;border-top-color:" << acc << ";border-radius:50%;animation:sp .7s linear infinite;flex-shrink:0}"
      << "@keyframes sp{to{transform:rotate(360deg)}}"
      << ".t{font-size:13.5px;font-weight:600;color:#f1f5f9}"
      << ".s{font-size:11.5px;color:#94a3b8;margin-top:2px}"
      << "</style></head><body><div class='spin'></div><div><div class='t'>Starting " << name_esc << "...</div>"
      << "<div class='s'>Waking extension runtime</div></div></body></html>";
    return h.str();
}

std::string FormatUpdateErrorSummary(std::string_view raw_log) {
    std::string s = Trim(raw_log);
    if (s.empty()) return {};
    // Take first non-empty line and cap length for crisp banner display
    const size_t nl = s.find_first_of("\r\n");
    if (nl != std::string::npos) {
        s = Trim(s.substr(0, nl));
    }
    if (s.size() > 120) {
        s.resize(117);
        s += "...";
    }
    return s;
}


bool ManifestHasPublicKey(std::string_view manifest_json) {
    size_t next = 0;
    auto k = FindJsonStringField(manifest_json, "key", 0, next);
    return k.has_value() && !Trim(*k).empty();
}

std::vector<std::string> FindMissingSavedExtensionFolders(
    const std::vector<SavedExtEntry>& saved,
    const std::vector<ExtensionIdentity>& installed) {
    std::unordered_set<std::string> inst_ids;
    std::unordered_set<std::string> inst_names;
    for (const auto& e : installed) {
        if (!e.id.empty()) inst_ids.insert(ToLowerAscii(Trim(e.id)));
        if (!e.name.empty()) inst_names.insert(ToLowerAscii(Trim(e.name)));
    }

    std::vector<std::string> missing;
    std::unordered_set<std::string> seen_folders;
    for (const auto& s : saved) {
        if (s.folder.empty()) continue;
        const std::string fl = ToLowerAscii(Trim(s.folder));
        if (seen_folders.contains(fl)) continue;
        seen_folders.insert(fl);

        const std::string id_l = ToLowerAscii(Trim(s.id));
        const std::string name_l = ToLowerAscii(Trim(s.name));
        const bool already_loaded =
            (!id_l.empty() && inst_ids.contains(id_l)) ||
            (!name_l.empty() && inst_names.contains(name_l));
        if (!already_loaded) {
            missing.push_back(s.folder);
        }
    }
    return missing;
}

std::vector<std::string> FindDuplicateExtensionIds(const std::vector<ExtensionIdentity>& extensions,
                                                   std::string_view preferred_id) {
    std::unordered_map<std::string, std::vector<ExtensionIdentity>> by_name;
    for (const auto& ext : extensions) {
        const std::string key = ToLowerAscii(Trim(ext.name));
        if (key.empty() || ext.id.empty()) continue;
        by_name[key].push_back(ext);
    }

    const std::string pref_l = ToLowerAscii(Trim(preferred_id));
    std::vector<std::string> to_remove;
    for (const auto& [name_key, group] : by_name) {
        if (group.size() <= 1) continue;

        // Priority: 1) explicit preferred_id, 2) official keyed Store copy, 3) last installed copy
        std::string keep = group.back().id;
        bool picked = false;
        if (!pref_l.empty()) {
            for (const auto& item : group) {
                if (ToLowerAscii(item.id) == pref_l) {
                    keep = item.id;
                    picked = true;
                    break;
                }
            }
        }
        if (!picked) {
            for (const auto& item : group) {
                if (item.has_manifest_key) {
                    keep = item.id;
                    picked = true;
                    break;
                }
            }
        }
        for (const auto& item : group) {
            if (item.id != keep) {
                to_remove.push_back(item.id);
            }
        }
    }
    return to_remove;
}

std::string UrlEncodeQueryComponent(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 2);
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        }
    }
    return out;
}

std::vector<AutocompleteCandidate> MatchTopSites(std::string_view query, size_t max_results) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty() || max_results == 0) return {};

    struct TopSite {
        const char* title;
        const char* url;
        const char* domain;
    };
    static constexpr TopSite kSites[] = {
        {"Facebook",       "https://www.facebook.com/",       "facebook.com"},
        {"YouTube",        "https://www.youtube.com/",        "youtube.com"},
        {"Google",         "https://www.google.com/",         "google.com"},
        {"Gmail",          "https://mail.google.com/",        "mail.google.com"},
        {"Google Drive",   "https://drive.google.com/",       "drive.google.com"},
        {"Google Maps",    "https://maps.google.com/",        "maps.google.com"},
        {"Google Gemini",  "https://gemini.google.com/",      "gemini.google.com"},
        {"GitHub",         "https://github.com/",             "github.com"},
        {"Reddit",         "https://www.reddit.com/",         "reddit.com"},
        {"Instagram",      "https://www.instagram.com/",      "instagram.com"},
        {"TikTok",         "https://www.tiktok.com/",         "tiktok.com"},
        {"X (Twitter)",    "https://x.com/",                  "x.com"},
        {"Messenger",      "https://www.messenger.com/",      "messenger.com"},
        {"Discord",        "https://discord.com/app",         "discord.com"},
        {"Twitch",         "https://www.twitch.tv/",          "twitch.tv"},
        {"Netflix",        "https://www.netflix.com/",        "netflix.com"},
        {"Spotify",        "https://open.spotify.com/",       "spotify.com"},
        {"Wikipedia",      "https://www.wikipedia.org/",      "wikipedia.org"},
        {"ChatGPT",        "https://chatgpt.com/",            "chatgpt.com"},
        {"Shopee",         "https://shopee.ph/",              "shopee.ph"},
        {"Lazada",         "https://www.lazada.com.ph/",      "lazada.com.ph"},
        {"Amazon",         "https://www.amazon.com/",         "amazon.com"},
        {"Steam",          "https://store.steampowered.com/", "steampowered.com"},
        {"Valorant",       "https://playvalorant.com/",       "playvalorant.com"},
        {"Stack Overflow", "https://stackoverflow.com/",      "stackoverflow.com"},
        {"LinkedIn",       "https://www.linkedin.com/",       "linkedin.com"},
        {"Pinterest",      "https://www.pinterest.com/",      "pinterest.com"},
        {"Canva",          "https://www.canva.com/",          "canva.com"},
        {"Notion",         "https://www.notion.so/",          "notion.so"},
        {"Outlook",        "https://outlook.live.com/",       "outlook.live.com"},
        {"Chrome Web Store","https://chromewebstore.google.com/", "chromewebstore.google.com"},
    };

    std::vector<std::pair<int, AutocompleteCandidate>> scored;
    for (const auto& s : kSites) {
        const std::string t_l = ToLowerAscii(s.title);
        const std::string d_l = ToLowerAscii(s.domain);
        int score = 0;
        if (d_l.starts_with(q) || t_l.starts_with(q)) {
            score = 100;
        } else if (d_l.find(q) != std::string::npos || t_l.find(q) != std::string::npos) {
            score = 50;
        }
        if (score > 0) {
            scored.push_back({score, {s.title, s.url, false}});
        }
    }

    std::stable_sort(scored.begin(), scored.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });

    std::vector<AutocompleteCandidate> out;
    for (const auto& [sc, cand] : scored) {
        out.push_back(cand);
        if (out.size() >= max_results) break;
    }
    return out;
}

std::vector<std::string> ParseGoogleSuggestJson(std::string_view json, size_t max_results) {
    // Format from suggestqueries.google.com/complete/search?client=firefox&q=...:
    // ["query",["suggestion 1","suggestion 2",...]]
    std::vector<std::string> out;
    if (json.empty() || max_results == 0) return out;

    const size_t outer = json.find('[');
    if (outer == std::string_view::npos) return out;
    const size_t inner = json.find('[', outer + 1);
    if (inner == std::string_view::npos) return out;

    size_t pos = inner + 1;
    while (pos < json.size() && out.size() < max_results) {
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
                                     json[pos] == '\n' || json[pos] == ',')) {
            ++pos;
        }
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] != '"') break;
        ++pos;

        std::string item;
        bool closed = false;
        while (pos < json.size()) {
            const char c = json[pos++];
            if (c == '"') {
                closed = true;
                break;
            }
            if (c == '\\' && pos < json.size()) {
                const char esc = json[pos++];
                if (esc == '"' || esc == '\\' || esc == '/') item.push_back(esc);
                else if (esc == 'n') item.push_back(' ');
                else if (esc == 't') item.push_back(' ');
                else if (esc == 'u' && pos + 4 <= json.size()) {
                    // Decode simple ASCII \u00XX escapes (e.g. \u0027)
                    unsigned int cp = 0;
                    bool ok_hex = true;
                    for (int k = 0; k < 4; ++k) {
                        const char hc = json[pos + k];
                        cp <<= 4;
                        if (hc >= '0' && hc <= '9') cp |= static_cast<unsigned int>(hc - '0');
                        else if (hc >= 'a' && hc <= 'f') cp |= static_cast<unsigned int>(hc - 'a' + 10);
                        else if (hc >= 'A' && hc <= 'F') cp |= static_cast<unsigned int>(hc - 'A' + 10);
                        else ok_hex = false;
                    }
                    pos += 4;
                    if (ok_hex && cp >= 32 && cp < 127) item.push_back(static_cast<char>(cp));
                }
            } else {
                item.push_back(c);
            }
        }
        if (!closed) break;
        item = Trim(item);
        if (!item.empty()) out.push_back(std::move(item));
    }
    return out;
}


std::string BuildCrashRecoveryHtml(std::string_view title, std::string_view url,
                                   std::string_view accent_hex) {
    const std::string safe_title = HtmlEscape(title.empty() ? "This tab" : title);
    const std::string safe_url = HtmlEscape(url);
    const std::string acc = accent_hex.empty() ? std::string("#38bdf8") : std::string(accent_hex);
    std::ostringstream oss;
    oss << "<!doctype html><html><head><meta charset='utf-8'><title>Tab Crashed - BrowseBai</title>"
        << "<style>*{box-sizing:border-box}body{margin:0;min-height:100vh;display:flex;align-items:center;"
        << "justify-content:center;background:#0f172a;color:#e2e8f0;font-family:'Segoe UI',system-ui,sans-serif}"
        << ".card{max-width:460px;width:92%;padding:28px;border-radius:16px;background:#162033;"
        << "border:1px solid #2b3a55;box-shadow:0 18px 48px rgba(0,0,0,.45)}"
        << ".badge{display:inline-block;padding:4px 10px;border-radius:999px;font-size:12px;font-weight:600;"
        << "background:rgba(248,113,113,.16);color:#fca5a5;margin-bottom:12px}"
        << "h1{margin:0 0 8px;font-size:20px;font-weight:600}"
        << "p{margin:0 0 14px;color:#94a3b8;font-size:13.5px;line-height:1.5;word-break:break-all}"
        << ".btn{border:0;border-radius:10px;padding:10px 18px;font-size:13.5px;font-weight:600;cursor:pointer;"
        << "background:" << acc << ";color:#0b1120}</style></head><body>"
        << "<div class='card'><div class='badge'>Renderer Interrupted</div>"
        << "<h1>" << safe_title << " stopped responding</h1>"
        << "<p>BrowseBai caught a renderer crash or hang so the rest of your tabs stayed safe.</p>"
        << "<p>" << safe_url << "</p>"
        << "<button class='btn' onclick=\"location.reload()\">Reload Tab</button>"
        << "</div></body></html>";
    return oss.str();
}


int ResolveBookmarkDeleteIndex(std::string_view value, const std::vector<std::string>& urls) {
    const std::string trimmed = Trim(value);
    if (trimmed.empty()) return -1;
    const bool all_digits = std::all_of(trimmed.begin(), trimmed.end(), [](unsigned char c) {
        return std::isdigit(c) != 0;
    });
    if (all_digits) {
        try {
            const size_t idx = std::stoull(trimmed);
            if (idx < urls.size()) return static_cast<int>(idx);
        } catch (...) {}
    }
    const std::string target_low = ToLowerAscii(trimmed);
    for (size_t i = 0; i < urls.size(); ++i) {
        if (urls[i] == trimmed || ToLowerAscii(urls[i]) == target_low) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string NormalizeCustomSearchUrl(std::string_view raw_url) {
    for (char c : raw_url) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20u && c != '\t') return {};
    }
    std::string s = Trim(raw_url);
    if (s.empty()) return {};
    for (char c : s) {
        if (static_cast<unsigned char>(c) < 0x20u) return {};
    }
    const std::string low = ToLowerAscii(s);
    if (!low.starts_with("https://") && !low.starts_with("http://")) return {};
    if (s.find("%s") == std::string::npos) return {};
    return s;
}

std::string ResolveSearchTemplate(std::string_view engine_id, std::string_view custom_url) {
    if (engine_id == "custom") {
        const std::string norm = NormalizeCustomSearchUrl(custom_url);
        if (!norm.empty()) return norm;
    }
    return std::string(GetSearchEngineTemplate(engine_id));
}

std::string FormatSearchQueryUrl(std::string_view tpl, std::string_view query) {
    const std::string enc = UrlEncode(query);
    const size_t pos = tpl.find("%s");
    if (pos != std::string_view::npos) {
        std::string out(tpl.substr(0, pos));
        out.append(enc);
        out.append(tpl.substr(pos + 2));
        return out;
    }
    return std::string(tpl) + enc;
}

std::string NormalizeSearchKeyword(std::string_view raw_kw) {
    std::string t = ToLowerAscii(Trim(raw_kw));
    if (!t.empty() && t.front() == '@') t.erase(t.begin());
    std::string out;
    out.reserve(t.size());
    for (unsigned char c : t) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        }
        if (out.size() >= 16) break;
    }
    return out;
}

std::string ResolveBangSearchUrl(std::string_view raw_input) {
    const std::string trimmed = Trim(raw_input);
    if (trimmed.size() < 4 || trimmed[0] != '@') return {};
    const size_t sp = trimmed.find(' ');
    if (sp == std::string::npos || sp < 2) return {};
    const std::string bang = ToLowerAscii(trimmed.substr(1, sp - 1));
    const std::string q = Trim(trimmed.substr(sp + 1));
    if (q.empty()) return {};
    if (bang == "yt" || bang == "youtube") return "https://www.youtube.com/results?search_query=" + UrlEncode(q);
    if (bang == "gh" || bang == "github") return "https://github.com/search?q=" + UrlEncode(q);
    if (bang == "rd" || bang == "reddit") return "https://www.reddit.com/search/?q=" + UrlEncode(q);
    if (bang == "w" || bang == "wiki") return "https://en.wikipedia.org/wiki/Special:Search?search=" + UrlEncode(q);
    if (bang == "g" || bang == "google") return "https://www.google.com/search?q=" + UrlEncode(q);
    if (bang == "ddg") return "https://duckduckgo.com/?q=" + UrlEncode(q);
    if (bang == "b" || bang == "brave") return "https://search.brave.com/search?q=" + UrlEncode(q);
    return {};
}

std::string ResolveSearchKeywordUrl(std::string_view raw_input,
                                    const std::vector<SearchKeywordRule>& custom_keywords) {
    const std::string trimmed = Trim(raw_input);
    if (trimmed.size() < 3) return {};
    const size_t sp = trimmed.find(' ');
    if (sp == std::string::npos || sp == 0) return {};
    std::string token = ToLowerAscii(trimmed.substr(0, sp));
    const bool has_at = (!token.empty() && token.front() == '@');
    if (has_at) token.erase(token.begin());
    if (token.empty()) return {};
    const std::string q = Trim(trimmed.substr(sp + 1));
    if (q.empty()) return {};

    for (const auto& rule : custom_keywords) {
        const std::string rk = NormalizeSearchKeyword(rule.keyword);
        const std::string rt = NormalizeCustomSearchUrl(rule.url_template);
        if (!rk.empty() && !rt.empty() && rk == token) {
            return FormatSearchQueryUrl(rt, q);
        }
    }
    if (has_at) {
        return ResolveBangSearchUrl(trimmed);
    }
    if (token == "yt") return "https://www.youtube.com/results?search_query=" + UrlEncode(q);
    if (token == "gh") return "https://github.com/search?q=" + UrlEncode(q);
    if (token == "rd") return "https://www.reddit.com/search/?q=" + UrlEncode(q);
    if (token == "w" || token == "wiki") return "https://en.wikipedia.org/wiki/Special:Search?search=" + UrlEncode(q);
    if (token == "ddg") return "https://duckduckgo.com/?q=" + UrlEncode(q);
    return {};
}

std::string NormalizeAddressInputWithCustom(std::string_view raw_input,
                                            std::string_view engine_id,
                                            std::string_view custom_search_url,
                                            const std::vector<SearchKeywordRule>& custom_keywords) {
    const std::string bang = ResolveSearchKeywordUrl(raw_input, custom_keywords);
    if (!bang.empty()) return bang;
    const std::string trimmed = Trim(raw_input);
    if (trimmed.empty()) return std::string(kNewTabUrl);
    const std::string lower = ToLowerAscii(trimmed);
    if (IsInternalPageUrl(lower)) return lower;
    if (lower.starts_with("about:") || lower.starts_with("edge:") || HasScheme(trimmed)) {
        return trimmed;
    }
    if (LooksLikeHostOrIp(trimmed)) {
        if (lower.starts_with("localhost") || lower.starts_with("127.") || lower.starts_with("192.168.")) {
            return "http://" + trimmed;
        }
        return "https://" + trimmed;
    }
    const std::string tpl = ResolveSearchTemplate(engine_id, custom_search_url);
    return FormatSearchQueryUrl(tpl, trimmed);
}

std::string FindInlineAutocompleteUrl(std::string_view typed,
                                      const std::vector<AutocompleteCandidate>& candidates) {
    if (typed.size() < 2 || typed[0] == '@') return {};
    for (char ch : typed) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') return {};
    }
    const std::string low_typed = ToLowerAscii(typed);
    const bool typed_has_slash = (typed.find('/') != std::string_view::npos);
    for (const auto& c : candidates) {
        if (c.url.empty()) continue;
        std::string_view u = c.url;
        std::string low_u = ToLowerAscii(u);
        if (low_u.starts_with("https://")) { u.remove_prefix(8); low_u.erase(0, 8); }
        else if (low_u.starts_with("http://")) { u.remove_prefix(7); low_u.erase(0, 7); }
        if (low_u.starts_with("www.") && !low_typed.starts_with("www.")) {
            u.remove_prefix(4);
            low_u.erase(0, 4);
        }
        if (low_u.starts_with(low_typed) && u.size() > typed.size()) {
            // Complete to clean domain unless user explicitly typed a path slash
            std::string_view candidate_u = u;
            if (!typed_has_slash) {
                const size_t sl = candidate_u.find('/');
                if (sl != std::string_view::npos && sl >= typed.size()) {
                    candidate_u = candidate_u.substr(0, sl);
                }
            }
            if (candidate_u.size() > typed.size()) {
                std::string out(typed);
                out.append(candidate_u.substr(typed.size()));
                if (out.size() > typed.size() && out.back() == '/' && out.find('/', typed.size()) == out.size() - 1) {
                    out.pop_back();
                }
                if (out.size() > typed.size()) return out;
            }
        }
    }
    return {};
}

bool IsValidBackupFileContent(std::string_view content) {
    if (content.empty() || content.size() > 8u * 1024u * 1024u) return false;
    bool has_known_key = false;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.starts_with("search_engine=") || line.starts_with("accent_color=") ||
            line.starts_with("bookmark=") || line.starts_with("quick_link=") ||
            line.starts_with("ad_shield=") || line.starts_with("memory_mode=")) {
            has_known_key = true;
            break;
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return has_known_key;
}

std::string BuildFileUrlFromPath(std::string_view local_path) {
    std::string p = Trim(local_path);
    if (p.empty()) return {};
    if (p.size() >= 2 && p.front() == '"' && p.back() == '"') {
        p = p.substr(1, p.size() - 2);
    }
    if (p.empty()) return {};
    std::string out = "file:///";
    out.reserve(p.size() + 16);
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < p.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c == '\\') {
            out.push_back('/');
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || (c == ':' && i == 1)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        }
    }
    return out;
}

std::string ParseInternetShortcutUrl(std::string_view ini_content) {
    size_t pos = 0;
    while (pos < ini_content.size()) {
        size_t end = ini_content.find('\n', pos);
        if (end == std::string_view::npos) end = ini_content.size();
        std::string line = Trim(ini_content.substr(pos, end - pos));
        if (line.size() > 4) {
            const std::string pref = ToLowerAscii(std::string_view(line).substr(0, 4));
            if (pref == "url=") {
                std::string val = Trim(std::string_view(line).substr(4));
                const std::string low = ToLowerAscii(val);
                if (low.starts_with("http://") || low.starts_with("https://") || low.starts_with("file:///")) {
                    return val;
                }
            }
        }
        pos = (end < ini_content.size()) ? (end + 1) : ini_content.size();
    }
    return {};
}

bool IsSupportedDroppedFileExt(std::string_view path) {
    const size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= path.size()) return false;
    const std::string ext = ToLowerAscii(path.substr(dot + 1));
    static const std::unordered_set<std::string_view> kExts = {
        "pdf", "html", "htm", "xhtml", "svg", "png", "jpg", "jpeg",
        "webp", "gif", "bmp", "txt", "md", "json", "xml", "mp4",
        "webm", "mp3", "wav", "url"
    };
    return kExts.contains(ext);
}

std::string NormalizeSearchEngineId(std::string_view raw, bool has_custom_url) {
    const std::string low = ToLowerAscii(Trim(raw));
    if (low == "google" || low == "duckduckgo" || low == "brave" || low == "bing" || low == "startpage") {
        return low;
    }
    if (low == "custom" && has_custom_url) {
        return "custom";
    }
    return "google";
}

bool IsSafeExternalDownloaderUrl(std::string_view url) {
    if (url.size() < 10 || url.size() > 4096) return false;
    const std::string low_scheme = ToLowerAscii(url.substr(0, 8));
    if (!low_scheme.starts_with("https://") && !low_scheme.starts_with("http://")) return false;
    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7F || c == '"' || c == '`' || c == '\r' || c == '\n') return false;
    }
    return true;
}


std::string SerializeSessionTabRecord(const SessionTabRecord& rec) {
    auto clean = [](std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (char c : sv) {
            if (c == '\t' || c == '\r' || c == '\n') continue;
            out.push_back(c);
        }
        return out;
    };
    const std::string u = clean(Trim(rec.url));
    if (u.empty()) return {};
    const std::string g = clean(NormalizeTabGroupName(rec.group_name));
    if (!rec.pinned && g.empty() && rec.group_color_rgb == 0 && !rec.group_collapsed) {
        return u;
    }
    char hex_buf[16];
    std::snprintf(hex_buf, sizeof(hex_buf), "%06X", rec.group_color_rgb & 0xFFFFFFu);
    std::string out;
    out.reserve(u.size() + g.size() + 20);
    out.append(u);
    out.push_back('\t');
    out.push_back(rec.pinned ? '1' : '0');
    out.push_back('\t');
    out.append(g);
    out.push_back('\t');
    out.append(hex_buf);
    out.push_back('\t');
    out.push_back((rec.group_collapsed && !g.empty()) ? '1' : '0');
    return out;
}

SessionTabRecord ParseSessionTabRecord(std::string_view line) {
    SessionTabRecord rec;
    const size_t t1 = line.find('\t');
    if (t1 == std::string_view::npos) {
        rec.url = Trim(line);
        return rec;
    }
    rec.url = Trim(line.substr(0, t1));
    const size_t t2 = line.find('\t', t1 + 1);
    const std::string_view pin_sv = (t2 == std::string_view::npos) ? line.substr(t1 + 1) : line.substr(t1 + 1, t2 - t1 - 1);
    rec.pinned = (pin_sv == "1");
    if (t2 == std::string_view::npos) return rec;

    const size_t t3 = line.find('\t', t2 + 1);
    const std::string_view grp_sv = (t3 == std::string_view::npos) ? line.substr(t2 + 1) : line.substr(t2 + 1, t3 - t2 - 1);
    rec.group_name = NormalizeTabGroupName(grp_sv);
    if (t3 == std::string_view::npos) return rec;

    const size_t t4 = line.find('\t', t3 + 1);
    const std::string_view col_sv = (t4 == std::string_view::npos) ? line.substr(t3 + 1) : line.substr(t3 + 1, t4 - t3 - 1);
    if (!col_sv.empty() && col_sv.size() <= 8) {
        uint32_t parsed = 0;
        bool valid_hex = true;
        for (char c : col_sv) {
            parsed <<= 4;
            if (c >= '0' && c <= '9') parsed |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') parsed |= static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') parsed |= static_cast<uint32_t>(10 + (c - 'A'));
            else { valid_hex = false; break; }
        }
        if (valid_hex) rec.group_color_rgb = parsed & 0xFFFFFFu;
    }
    if (t4 != std::string_view::npos) {
        rec.group_collapsed = (!rec.group_name.empty() && line.substr(t4 + 1) == "1");
    }
    return rec;
}

std::vector<int> FindDuplicateTabIndices(const std::vector<std::string>& urls, int active_index) {
    auto canonical = [](std::string_view raw) -> std::string {
        std::string s = Trim(raw);
        if (s.empty()) return {};
        const size_t scheme_pos = s.find("://");
        if (scheme_pos != std::string::npos) {
            for (size_t i = 0; i < scheme_pos; ++i) {
                if (s[i] >= 'A' && s[i] <= 'Z') s[i] = static_cast<char>(s[i] + ('a' - 'A'));
            }
            const size_t host_start = scheme_pos + 3;
            const size_t host_end = s.find_first_of("/?#", host_start);
            const size_t lim = (host_end == std::string::npos) ? s.size() : host_end;
            for (size_t i = host_start; i < lim; ++i) {
                if (s[i] >= 'A' && s[i] <= 'Z') s[i] = static_cast<char>(s[i] + ('a' - 'A'));
            }
            if (s.size() > host_start && s.back() == '/' && s.find('?') == std::string::npos && s.find('#') == std::string::npos) {
                s.pop_back();
            }
        } else {
            s = ToLowerAscii(s);
        }
        return s;
    };

    std::unordered_map<std::string, int> keeper;
    keeper.reserve(urls.size());
    std::vector<int> dups;
    for (int i = 0; i < static_cast<int>(urls.size()); ++i) {
        const std::string key = canonical(urls[static_cast<size_t>(i)]);
        if (key.empty() || key == kNewTabUrl) continue;
        auto it = keeper.find(key);
        if (it == keeper.end()) {
            keeper.emplace(key, i);
        } else if (i == active_index) {
            dups.push_back(it->second);
            it->second = i;
        } else {
            dups.push_back(i);
        }
    }
    std::sort(dups.begin(), dups.end());
    return dups;
}


std::string ClassifyMouseGesture(int dx, int dy, int threshold_px) {
    const int thr = std::max(16, threshold_px);
    const int adx = dx < 0 ? -dx : dx;
    const int ady = dy < 0 ? -dy : dy;
    if (adx < thr && ady < thr) return {};
    if (adx >= ady) {
        if (adx * 2 < ady * 3) return {};
        return (dx < 0) ? "left" : "right";
    }
    if (ady * 2 < adx * 3) return {};
    return (dy < 0) ? "up" : "down";
}

std::string ParseMouseGestureMessage(std::string_view msg, std::string_view expected_nonce) {
    if (expected_nonce.empty()) return {};
    const std::string pfx = "__bb_gesture:" + std::string(expected_nonce) + "|";
    if (!msg.starts_with(pfx)) return {};
    const std::string_view dir = msg.substr(pfx.size());
    if (dir == "left" || dir == "right" || dir == "up" || dir == "down") {
        return std::string(dir);
    }
    return {};
}

std::string NormalizeTranslateLangCode(std::string_view raw_lang) {
    const std::string t = ToLowerAscii(Trim(raw_lang));
    if (t == "zh-cn" || t == "zh") return "zh-CN";
    if (t == "zh-tw") return "zh-TW";
    static constexpr std::string_view kAllowed[] = {
        "en", "tl", "es", "fr", "de", "ja", "ko", "pt", "ru", "ar", "hi", "vi", "id", "it", "th"
    };
    for (auto a : kAllowed) {
        if (t == a) return std::string(a);
    }
    return "en";
}

double ClampMediaPlaybackSpeed(double speed) noexcept {
    if (!(speed >= 0.25)) return 1.0;
    return std::clamp(speed, 0.25, 4.0);
}

int ClampVolumeBoostPct(int pct) noexcept {
    return std::clamp(pct, 100, 200);
}

bool IsAllowedFacebookMediaUrl(std::string_view url) noexcept {
    if (url.size() < 12 || url.size() > 4096) return false;
    auto low_ch = [](char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    static constexpr std::string_view kHttps = "https://";
    for (size_t i = 0; i < kHttps.size(); ++i) {
        if (low_ch(url[i]) != kHttps[i]) return false;
    }
    size_t host_end = kHttps.size();
    while (host_end < url.size() && url[host_end] != '/' && url[host_end] != '?' && url[host_end] != '#' && url[host_end] != ':') {
        const unsigned char uc = static_cast<unsigned char>(url[host_end]);
        if (uc <= 0x20u || uc == 0x7Fu || uc == '@') return false;
        ++host_end;
    }
    if (host_end <= kHttps.size()) return false;
    std::string_view host = url.substr(kHttps.size(), host_end - kHttps.size());
    while (!host.empty() && host.back() == '.') host.remove_suffix(1);
    auto ends_dom = [&](std::string_view dom) noexcept {
        if (host.size() < dom.size()) return false;
        const size_t off = host.size() - dom.size();
        if (off > 0 && host[off - 1] != '.') return false;
        for (size_t i = 0; i < dom.size(); ++i) {
            if (low_ch(host[off + i]) != dom[i]) return false;
        }
        return true;
    };
    return ends_dom("fbcdn.net") || ends_dom("cdninstagram.com") ||
           ends_dom("facebook.com") || ends_dom("fbsbx.com");
}

std::string StripFacebookRangeParams(std::string_view url) {
    const size_t q = url.find('?');
    if (q == std::string_view::npos) return std::string(url);
    const size_t hash = url.find('#', q);
    const std::string_view base = url.substr(0, q);
    const std::string_view query = (hash == std::string_view::npos) ? url.substr(q + 1) : url.substr(q + 1, hash - q - 1);
    const std::string_view frag = (hash == std::string_view::npos) ? std::string_view{} : url.substr(hash);

    std::string rebuilt;
    rebuilt.reserve(url.size());
    rebuilt.append(base);
    bool first_kept = true;
    size_t pos = 0;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view part = (amp == std::string_view::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        if (!part.empty()) {
            const size_t eq = part.find('=');
            const std::string key = ToLowerAscii((eq == std::string_view::npos) ? part : part.substr(0, eq));
            if (key != "bytestart" && key != "byteend") {
                rebuilt.push_back(first_kept ? '?' : '&');
                rebuilt.append(part);
                first_kept = false;
            }
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    rebuilt.append(frag);
    return rebuilt;
}

std::string SanitizeDownloadFilename(std::string_view raw, std::string_view default_ext) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 96u) + default_ext.size() + 2u);
    for (char c : raw) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20u || uc == 0x7Fu) continue;
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') {
            out.push_back('_');
        } else {
            out.push_back(c);
        }
        if (out.size() >= 84u) break;
    }
    out = Trim(out);
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    if (out.empty()) out = "FB-Story";
    std::string ext = ToLowerAscii(Trim(default_ext));
    if (!ext.empty() && ext.front() != '.') ext.insert(ext.begin(), '.');
    if (!ext.empty()) {
        const std::string low = ToLowerAscii(out);
        const bool has_known_ext = low.ends_with(".mp4") || low.ends_with(".jpg") ||
                                   low.ends_with(".jpeg") || low.ends_with(".png") || low.ends_with(".webp");
        if (!has_known_ext) out.append(ext);
    }
    return out;
}

FbDashTracks ExtractFacebookDashTracks(std::string_view dash_xml) {
    FbDashTracks out;
    if (dash_xml.empty()) return out;

    auto unescape_xml = [](std::string_view s) {
        std::string res;
        res.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '&') {
                if (s.substr(i, 5) == "&amp;") { res.push_back('&'); i += 4; continue; }
                if (s.substr(i, 4) == "&lt;") { res.push_back('<'); i += 3; continue; }
                if (s.substr(i, 4) == "&gt;") { res.push_back('>'); i += 3; continue; }
                if (s.substr(i, 6) == "&quot;") { res.push_back('"'); i += 5; continue; }
            }
            res.push_back(s[i]);
        }
        return res;
    };

    auto get_attr = [](std::string_view tag, std::string_view attr_name) -> std::string {
        const std::string low = ToLowerAscii(tag);
        const std::string key = ToLowerAscii(attr_name) + "=";
        size_t p = low.find(key);
        while (p != std::string::npos) {
            if (p == 0 || !std::isalnum(static_cast<unsigned char>(low[p - 1]))) {
                size_t q = p + key.size();
                if (q < tag.size() && (tag[q] == '"' || tag[q] == '\'')) {
                    const char quote = tag[q];
                    const size_t end = tag.find(quote, q + 1);
                    if (end != std::string_view::npos) {
                        return std::string(tag.substr(q + 1, end - q - 1));
                    }
                }
            }
            p = low.find(key, p + 1);
        }
        return {};
    };

    const std::string low_xml = ToLowerAscii(dash_xml);
    uint64_t best_v_score = 0;
    uint64_t best_a_score = 0;
    size_t pos = 0;

    while (pos < dash_xml.size()) {
        const size_t rep_start = low_xml.find("<representation", pos);
        if (rep_start == std::string::npos) break;
        const size_t tag_end = dash_xml.find('>', rep_start);
        if (tag_end == std::string::npos) break;
        const size_t rep_close = low_xml.find("</representation>", tag_end);
        if (rep_close == std::string::npos) break;

        const std::string_view open_tag = dash_xml.substr(rep_start, tag_end - rep_start + 1);
        const std::string_view inner = dash_xml.substr(tag_end + 1, rep_close - (tag_end + 1));
        const std::string inner_low = ToLowerAscii(inner);

        const size_t bu_open = inner_low.find("<baseurl");
        if (bu_open != std::string::npos) {
            const size_t bu_gt = inner.find('>', bu_open);
            const size_t bu_close = (bu_gt != std::string::npos) ? inner_low.find("</baseurl>", bu_gt + 1) : std::string::npos;
            if (bu_gt != std::string::npos && bu_close != std::string::npos) {
                std::string raw_url = Trim(unescape_xml(inner.substr(bu_gt + 1, bu_close - (bu_gt + 1))));
                raw_url = StripFacebookRangeParams(raw_url);
                if (IsAllowedFacebookMediaUrl(raw_url)) {
                    // Check mimeType/codecs on <Representation> or its enclosing <AdaptationSet>
                    std::string mime = ToLowerAscii(get_attr(open_tag, "mimeType"));
                    std::string codecs = ToLowerAscii(get_attr(open_tag, "codecs"));
                    if (mime.empty()) {
                        const size_t as_pos = low_xml.rfind("<adaptationset", rep_start);
                        if (as_pos != std::string::npos) {
                            const size_t as_end = dash_xml.find('>', as_pos);
                            if (as_end != std::string::npos && as_end < rep_start) {
                                mime = ToLowerAscii(get_attr(dash_xml.substr(as_pos, as_end - as_pos + 1), "mimeType"));
                            }
                        }
                    }
                    uint64_t bw = 1;
                    const std::string bw_s = get_attr(open_tag, "bandwidth");
                    if (!bw_s.empty()) {
                        try { bw = std::max<uint64_t>(1ULL, std::stoull(bw_s)); } catch (...) {}
                    }
                    const bool is_audio = mime.starts_with("audio/") || codecs.starts_with("mp4a") || codecs.starts_with("opus");
                    const bool is_video = !is_audio && (mime.starts_with("video/") || codecs.starts_with("avc") || codecs.starts_with("vp") || codecs.starts_with("av01") || !get_attr(open_tag, "width").empty());
                    if (is_video) {
                        // Strongly prefer H.264 (avc1) for universal Media Foundation MP4 remuxing
                        const uint64_t codec_bonus = (codecs.find("avc") != std::string::npos) ? 100000000000ULL : 0ULL;
                        const uint64_t score = codec_bonus + bw;
                        if (score > best_v_score) {
                            best_v_score = score;
                            out.video_url = std::move(raw_url);
                        }
                    } else if (is_audio) {
                        const uint64_t codec_bonus = (codecs.find("mp4a") != std::string::npos) ? 100000000000ULL : 0ULL;
                        const uint64_t score = codec_bonus + bw;
                        if (score > best_a_score) {
                            best_a_score = score;
                            out.audio_url = std::move(raw_url);
                        }
                    }
                }
            }
        }
        pos = rep_close + 17;
    }
    return out;
}

FbStoryDownloadRequest ParseFbStoryDownloadMessage(std::string_view msg, std::string_view expected_nonce) {
    FbStoryDownloadRequest out;
    if (expected_nonce.empty()) return out;
    const std::string pfx = "__bb_fbstory:" + std::string(expected_nonce) + "|";
    if (!msg.starts_with(pfx)) return out;
    const std::string_view body = msg.substr(pfx.size());
    // Format: <kind>|<primary_url>|<audio_url>|<suggested_name>
    const size_t p1 = body.find('|');
    if (p1 == std::string_view::npos) return out;
    const size_t p2 = body.find('|', p1 + 1);
    if (p2 == std::string_view::npos) return out;
    const size_t p3 = body.find('|', p2 + 1);
    if (p3 == std::string_view::npos) return out;

    const std::string kind = ToLowerAscii(Trim(body.substr(0, p1)));
    if (kind != "video" && kind != "dash" && kind != "photo") return out;

    const std::string primary = StripFacebookRangeParams(Trim(body.substr(p1 + 1, p2 - p1 - 1)));
    const std::string audio = StripFacebookRangeParams(Trim(body.substr(p2 + 1, p3 - p2 - 1)));
    const std::string raw_name = Trim(body.substr(p3 + 1));

    if (!IsAllowedFacebookMediaUrl(primary)) return out;
    if (!audio.empty() && !IsAllowedFacebookMediaUrl(audio)) return out;

    const std::string def_ext = (kind == "photo") ? ".jpg" : ".mp4";
    out.valid = true;
    out.kind = kind;
    out.primary_url = primary;
    out.audio_url = audio;
    out.filename = SanitizeDownloadFilename(raw_name.empty() ? "FB-Story" : raw_name, def_ext);
    return out;
}

std::string ExtractExePathFromShellCommand(std::string_view cmd) {
    std::string s = Trim(cmd);
    if (s.empty()) return {};
    if (s.front() == '"') {
        const size_t close = s.find('"', 1);
        if (close == std::string::npos || close <= 1) return {};
        return Trim(s.substr(1, close - 1));
    }
    const size_t sp = s.find_first_of(" \t");
    return (sp == std::string::npos) ? s : s.substr(0, sp);
}

std::string SelectActiveUserChoiceProgId(std::string_view latest_prog_id, std::string_view legacy_prog_id) {
    const std::string latest = Trim(latest_prog_id);
    if (!latest.empty()) return latest;
    return Trim(legacy_prog_id);
}

bool IsAllowedExtPopupNewWindowUrl(std::string_view url) noexcept {
    if (IsPreviewableLinkUrl(url)) return true;
    const std::string low = ToLowerAscii(Trim(url));
    return low.starts_with("chrome-extension://") || low.starts_with("extension://") || IsInternalPageUrl(low);
}

uint64_t ComputeEffectiveSuspendThresholdMs(uint64_t base_suspend_ms, uint32_t mem_load_pct) noexcept {
    if (base_suspend_ms == 0) return 0;
    if (mem_load_pct >= 90u) return std::min<uint64_t>(base_suspend_ms, 60ULL * 1000ULL);
    if (mem_load_pct >= 85u) return std::min<uint64_t>(base_suspend_ms, 180ULL * 1000ULL);
    return base_suspend_ms;
}

bool ShouldEvictIdlePoolsUnderRamPressure(uint32_t mem_load_pct) noexcept {
    return mem_load_pct >= 85u;
}

bool ShouldAutoTrimHostUnderRamPressure(uint32_t mem_load_pct, uint64_t now_ms,
                                        uint64_t last_auto_trim_ms, uint64_t cooldown_ms) noexcept {
    if (mem_load_pct < 88u) return false;
    if (last_auto_trim_ms == 0) return true;
    return now_ms >= last_auto_trim_ms && (now_ms - last_auto_trim_ms) >= cooldown_ms;
}

bool ShouldApplyLowMemTargetToBgTab(bool is_active_or_split, bool is_suspended, bool is_discarded,
                                    bool is_audible, bool is_pinned, bool is_protected) noexcept {
    (void)is_pinned;
    (void)is_protected;
    return !is_active_or_split && !is_suspended && !is_discarded && !is_audible;
}

std::string FormatRamBadgeTooltip(uint64_t ram_mb, size_t total_tabs, size_t sleeping_tabs) {
    std::string out = std::to_string(ram_mb) + " MB across " + std::to_string(total_tabs)
        + (total_tabs == 1 ? " tab" : " tabs");
    if (sleeping_tabs > 0) {
        out += " (" + std::to_string(sleeping_tabs) + " sleeping)";
    }
    out += " | Click for Task Manager, Right-click to trim RAM";
    return out;
}

bool ShouldPauseForExternalFullscreen(int quns_state, bool is_window_active, bool is_minimized, bool boost_mode) noexcept {
    if (is_window_active || is_minimized || boost_mode) return false;
    return (quns_state == 2 /*QUNS_BUSY*/ || quns_state == 3 /*QUNS_RUNNING_D3D_FULL_SCREEN*/);
}

size_t ClampMaxLiveTabs(size_t raw_cap) noexcept {
    if (raw_cap == 0) return 0;
    return std::clamp<size_t>(raw_cap, 4u, 32u);
}

int SelectLruDiscardCandidateIndex(const std::vector<LiveTabCandidate>& candidates, size_t max_live_tabs) noexcept {
    if (max_live_tabs == 0) return -1;
    size_t live_count = 0;
    int victim = -1;
    uint64_t oldest_ms = UINT64_MAX;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        if (!c.has_controller || c.is_native_start) continue;
        ++live_count;
        if (c.is_active_or_split || c.is_pinned || c.is_audible || c.is_protected) continue;
        if (victim == -1 || c.last_active_ms < oldest_ms) {
            oldest_ms = c.last_active_ms;
            victim = static_cast<int>(i);
        }
    }
    return (live_count > max_live_tabs) ? victim : -1;
}

std::string NormalizeProfileName(std::string_view raw) {
    std::string out;
    out.reserve(std::min<size_t>(32u, raw.size()));
    for (char c : raw) {
        const unsigned char uc = static_cast<unsigned char>(c);
        const bool ok = (uc >= 'a' && uc <= 'z') || (uc >= 'A' && uc <= 'Z') ||
                        (uc >= '0' && uc <= '9') || c == '#' || c == '@' || c == '$' ||
                        c == '(' || c == ')' || c == '+' || c == '-' || c == '_' ||
                        c == '~' || c == '.' || c == ' ';
        if (!ok) continue;
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out.push_back(c);
        if (out.size() >= 32u) break;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    if (ToLowerAscii(out) == "default") return {};
    return out;
}

bool IsDefaultProfileName(std::string_view name) {
    return NormalizeProfileName(name).empty();
}

std::string FormatProfileWindowTitle(std::string_view profile_name) {
    const std::string norm = NormalizeProfileName(profile_name);
    return norm.empty() ? std::string("BrowseBai") : ("BrowseBai - " + norm);
}

bool IsExtensionStoreHost(std::string_view host) noexcept {
    auto eq_ci = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + ('a' - 'A')) : a[i];
            if (ca != b[i]) return false;
        }
        return true;
    };
    return eq_ci(host, "microsoftedge.microsoft.com") ||
           eq_ci(host, "chromewebstore.google.com") ||
           eq_ci(host, "chrome.google.com");
}

bool IsFacebookStoryHost(std::string_view host) noexcept {
    auto ends_dom = [&](std::string_view dom) noexcept {
        if (host.size() < dom.size()) return false;
        const size_t off = host.size() - dom.size();
        if (off > 0 && host[off - 1] != '.') return false;
        for (size_t i = 0; i < dom.size(); ++i) {
            const char c = (host[off + i] >= 'A' && host[off + i] <= 'Z') ? static_cast<char>(host[off + i] + ('a' - 'A')) : host[off + i];
            if (c != dom[i]) return false;
        }
        return true;
    };
    return ends_dom("facebook.com") || ends_dom("fb.com");
}

uint32_t ComputeJobPidListCapacity(uint32_t assigned_processes) noexcept {
    const uint32_t clamped = std::clamp<uint32_t>(assigned_processes, 64u, 512u);
    return std::min<uint32_t>(512u, clamped + 16u);
}

std::string ExtractFacebookStoryIdFromUrl(std::string_view url) {
    const std::string low = ToLowerAscii(url);
    const size_t st = low.find("/stories/");
    if (st == std::string::npos) return {};
    size_t pos = st + 9;
    size_t end = url.find_first_of("?#", pos);
    std::string_view path = (end == std::string_view::npos) ? url.substr(pos) : url.substr(pos, end - pos);
    while (!path.empty() && path.back() == '/') path.remove_suffix(1);
    if (path.empty()) return {};
    // /stories/<bucket_id>/<story_token> -> prefer second segment if present, else first
    const size_t slash = path.find('/');
    std::string_view seg = (slash != std::string_view::npos && slash + 1 < path.size())
                               ? path.substr(slash + 1)
                               : path;
    const size_t next_slash = seg.find('/');
    if (next_slash != std::string_view::npos) seg = seg.substr(0, next_slash);
    if (seg.size() < 4 || seg.size() > 128) return {};
    return std::string(seg);
}

} // namespace browsebai
