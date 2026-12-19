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

std::string_view GetSearchEngineHomeUrl(std::string_view engine_id) {
    if (engine_id == "duckduckgo") return "https://duckduckgo.com/";
    if (engine_id == "brave") return "https://search.brave.com/";
    if (engine_id == "bing") return "https://www.bing.com/";
    if (engine_id == "startpage") return "https://www.startpage.com/";
    return "https://www.google.com/";
}

std::string_view GetSearchEngineName(std::string_view engine_id) {
    if (engine_id == "duckduckgo") return "DuckDuckGo";
    if (engine_id == "brave") return "Brave Search";
    if (engine_id == "bing") return "Bing";
    if (engine_id == "startpage") return "Startpage";
    if (engine_id == "custom") return "Custom";
    return "Google";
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
            "&prodversion=131.0.6778.109&acceptformat=crx2,crx3&x=id%3D" + ext_id + "%26uc";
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

std::string FormatBytes(int64_t bytes) {
    if (bytes <= 0) return "0 B";
    static constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    char buf[32]{};
    if (unit == 0) std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    else std::snprintf(buf, sizeof(buf), "%.1f %s", val, kUnits[unit]);
    return buf;
}

double ClampZoomFactor(double factor) {
    if (!std::isfinite(factor)) return 1.0;
    return std::clamp(factor, 0.25, 3.0);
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

int NormalizeTrackingLevel(int level) {
    return std::clamp(level, 0, 3);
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

int ComputeProgressPercent(int64_t received, int64_t total) {
    if (received <= 0 || total <= 0) return 0;
    if (received >= total) return 100;
    return static_cast<int>((received * 100LL) / total);
}

float LerpTabX(float current, float target, float alpha) {
    const float diff = target - current;
    if (std::abs(diff) < 0.5f) return target;
    return current + diff * std::clamp(alpha, 0.05f, 1.0f);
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


AccentPalette GetAccentPalette(std::string_view accent_id) {
    const std::string id = ToLowerAscii(Trim(accent_id));
    if (id == "indigo")  return {"indigo",  "Indigo",  0x818CF8u, "#818cf8", "#a5b4fc"};
    if (id == "emerald") return {"emerald", "Emerald", 0x34D399u, "#34d399", "#6ee7b7"};
    if (id == "amber")   return {"amber",   "Amber",   0xFBBF24u, "#fbbf24", "#fde68a"};
    if (id == "rose")    return {"rose",    "Rose",    0xFB7185u, "#fb7185", "#fda4af"};
    if (id == "neon")    return {"neon",    "Neon",    0x22D3EEu, "#22d3ee", "#c084fc"};
    return {"cyan", "Cyan", 0x38BDF8u, "#38bdf8", "#7dd3fc"};
}

std::string NormalizeAccentId(std::string_view accent_id) {
    return std::string(GetAccentPalette(accent_id).id);
}


ScaledDimensions ComputeScaledIconSize(uint32_t w, uint32_t h, uint32_t max_dim) {
    if (w == 0 || h == 0 || max_dim == 0) return {0, 0};
    if (w <= max_dim && h <= max_dim) return {w, h};
    if (w >= h) {
        const uint32_t nh = std::max<uint32_t>(1u, static_cast<uint32_t>((static_cast<uint64_t>(h) * max_dim) / w));
        return {max_dim, nh};
    }
    const uint32_t nw = std::max<uint32_t>(1u, static_cast<uint32_t>((static_cast<uint64_t>(w) * max_dim) / h));
    return {nw, max_dim};
}

bool ShouldThrottleEvent(uint64_t now_ms, uint64_t last_ms, uint64_t min_interval_ms) {
    if (last_ms == 0 || now_ms < last_ms) return false;
    return (now_ms - last_ms) < min_interval_ms;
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

} // namespace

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

float ClampSplitRatio(float ratio) {
    if (!std::isfinite(ratio)) return 0.5f;
    return std::clamp(ratio, 0.25f, 0.75f);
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


namespace {

std::array<uint8_t, 32> Sha256Bytes(const uint8_t* data, size_t len) {
    static constexpr uint32_t kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    auto rotr = [](uint32_t x, uint32_t n) -> uint32_t { return (x >> n) | (x << (32u - n)); };

    const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    const size_t pad_len = ((len + 9 + 63) / 64) * 64;
    std::vector<uint8_t> msg(pad_len, 0);
    if (len > 0 && data) std::copy(data, data + len, msg.begin());
    msg[len] = 0x80u;
    for (int i = 0; i < 8; ++i) {
        msg[pad_len - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    }

    for (size_t off = 0; off < pad_len; off += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[off + i * 4]) << 24) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(msg[off + i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
    }
    return out;
}

bool ReadProtoVarint(const uint8_t* buf, size_t size, size_t& pos, uint64_t& val_out) {
    val_out = 0;
    int shift = 0;
    while (pos < size && shift < 64) {
        const uint8_t b = buf[pos++];
        val_out |= static_cast<uint64_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) return true;
        shift += 7;
    }
    return false;
}

bool SkipProtoField(const uint8_t* buf, size_t size, size_t& pos, uint64_t wire_type) {
    if (wire_type == 0) {
        uint64_t dummy = 0;
        return ReadProtoVarint(buf, size, pos, dummy);
    }
    if (wire_type == 1) {
        if (pos + 8 > size) return false;
        pos += 8;
        return true;
    }
    if (wire_type == 2) {
        uint64_t len = 0;
        if (!ReadProtoVarint(buf, size, pos, len) || pos + len > size) return false;
        pos += static_cast<size_t>(len);
        return true;
    }
    if (wire_type == 5) {
        if (pos + 4 > size) return false;
        pos += 4;
        return true;
    }
    return false;
}

std::string BytesToCrxExtId(const uint8_t* raw16) {
    std::string id;
    id.reserve(32);
    for (int i = 0; i < 16; ++i) {
        id.push_back(static_cast<char>('a' + ((raw16[i] >> 4) & 0x0Fu)));
        id.push_back(static_cast<char>('a' + (raw16[i] & 0x0Fu)));
    }
    return id;
}

} // namespace

std::string ComputeExtensionIdFromPublicKey(const uint8_t* key_data, size_t key_size) {
    if (!key_data || key_size == 0) return {};
    const auto digest = Sha256Bytes(key_data, key_size);
    return BytesToCrxExtId(digest.data());
}

std::string Base64EncodeBytes(const uint8_t* data, size_t size) {
    if (!data || size == 0) return {};
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < size) ? data[i + 1] : 0;
        const uint32_t b2 = (i + 2 < size) ? data[i + 2] : 0;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTab[(triple >> 18) & 0x3Fu]);
        out.push_back(kTab[(triple >> 12) & 0x3Fu]);
        out.push_back((i + 1 < size) ? kTab[(triple >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2 < size) ? kTab[triple & 0x3Fu] : '=');
    }
    return out;
}

std::string ExtractCrxPublicKeyBase64(const uint8_t* crx_data, size_t crx_size, std::string_view expected_ext_id) {
    if (!crx_data || crx_size < 16) return {};
    if (crx_data[0] != 'C' || crx_data[1] != 'r' || crx_data[2] != '2' || crx_data[3] != '4') return {};

    const uint32_t ver = ReadLe32(crx_data + 4);
    if (ver == 2) {
        const uint32_t pk_len = ReadLe32(crx_data + 8);
        if (pk_len == 0 || 16ULL + pk_len > crx_size) return {};
        return Base64EncodeBytes(crx_data + 16, pk_len);
    }
    if (ver != 3) return {};

    const uint32_t hdr_len = ReadLe32(crx_data + 8);
    if (hdr_len == 0 || 12ULL + hdr_len > crx_size) return {};

    const uint8_t* hdr = crx_data + 12;
    std::string target_id = ToLowerAscii(Trim(expected_ext_id));
    std::vector<std::pair<const uint8_t*, size_t>> candidate_keys;

    size_t pos = 0;
    while (pos < hdr_len) {
        uint64_t tag = 0;
        if (!ReadProtoVarint(hdr, hdr_len, pos, tag)) break;
        const uint64_t field = tag >> 3;
        const uint64_t wire = tag & 0x7u;

        if ((field == 2 || field == 3) && wire == 2) {
            uint64_t proof_len = 0;
            if (!ReadProtoVarint(hdr, hdr_len, pos, proof_len) || pos + proof_len > hdr_len) break;
            const uint8_t* proof = hdr + pos;
            pos += static_cast<size_t>(proof_len);

            // AsymmetricKeyProof: field 1 = public_key (bytes)
            size_t ppos = 0;
            while (ppos < proof_len) {
                uint64_t ptag = 0;
                if (!ReadProtoVarint(proof, static_cast<size_t>(proof_len), ppos, ptag)) break;
                const uint64_t pfield = ptag >> 3;
                const uint64_t pwire = ptag & 0x7u;
                if (pfield == 1 && pwire == 2) {
                    uint64_t klen = 0;
                    if (!ReadProtoVarint(proof, static_cast<size_t>(proof_len), ppos, klen) || ppos + klen > proof_len) break;
                    if (klen > 0) candidate_keys.push_back({proof + ppos, static_cast<size_t>(klen)});
                    ppos += static_cast<size_t>(klen);
                } else {
                    if (!SkipProtoField(proof, static_cast<size_t>(proof_len), ppos, pwire)) break;
                }
            }
        } else if (field == 10000 && wire == 2) {
            uint64_t sd_len = 0;
            if (!ReadProtoVarint(hdr, hdr_len, pos, sd_len) || pos + sd_len > hdr_len) break;
            const uint8_t* sd = hdr + pos;
            pos += static_cast<size_t>(sd_len);
            if (target_id.empty()) {
                size_t spos = 0;
                while (spos < sd_len) {
                    uint64_t stag = 0;
                    if (!ReadProtoVarint(sd, static_cast<size_t>(sd_len), spos, stag)) break;
                    const uint64_t sfield = stag >> 3;
                    const uint64_t swire = stag & 0x7u;
                    if (sfield == 1 && swire == 2) {
                        uint64_t cid_len = 0;
                        if (!ReadProtoVarint(sd, static_cast<size_t>(sd_len), spos, cid_len) || spos + cid_len > sd_len) break;
                        if (cid_len == 16) target_id = BytesToCrxExtId(sd + spos);
                        spos += static_cast<size_t>(cid_len);
                    } else {
                        if (!SkipProtoField(sd, static_cast<size_t>(sd_len), spos, swire)) break;
                    }
                }
            }
        } else {
            if (!SkipProtoField(hdr, hdr_len, pos, wire)) break;
        }
    }

    if (candidate_keys.empty()) return {};
    if (!target_id.empty()) {
        for (const auto& [kptr, klen] : candidate_keys) {
            if (ComputeExtensionIdFromPublicKey(kptr, klen) == target_id) {
                return Base64EncodeBytes(kptr, klen);
            }
        }
    }
    return Base64EncodeBytes(candidate_keys.front().first, candidate_keys.front().second);
}

std::string InjectManifestKey(std::string_view manifest_json, std::string_view key_b64) {
    std::string out(manifest_json);
    if (key_b64.empty() || out.empty()) return out;

    // Preserve existing "key" if already present
    size_t next = 0;
    if (FindJsonStringField(manifest_json, "key", 0, next).has_value()) {
        return out;
    }

    size_t start = 0;
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF) {
        start = 3;
    }
    const size_t brace = out.find('{', start);
    if (brace == std::string::npos) return out;

    const std::string insertion = "\n  \"key\": \"" + std::string(key_b64) + "\",";
    out.insert(brace + 1, insertion);
    return out;
}


uint32_t ParseUpdatedFromPidArg(std::string_view arg) {
    static constexpr std::string_view kPrefix = "--updated-from-pid=";
    if (!arg.starts_with(kPrefix)) return 0;
    const std::string_view num = arg.substr(kPrefix.size());
    if (num.empty() || num.size() > 10) return 0;
    uint64_t val = 0;
    for (char c : num) {
        if (c < '0' || c > '9') return 0;
        val = val * 10 + static_cast<uint64_t>(c - '0');
    }
    return (val > 0 && val <= 0xFFFFFFFFULL) ? static_cast<uint32_t>(val) : 0;
}

bool IsValidPeHeader(const uint8_t* data, size_t size) {
    return data && size >= 64 && data[0] == 'M' && data[1] == 'Z';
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

bool StepNavProgress(NavProgressState& st, bool is_loading, float dt_sec) {
    const float dt = std::clamp(dt_sec, 0.001f, 0.05f);
    if (is_loading) {
        if (st.progress < 0.08f) st.progress = 0.08f;
        // Asymptotic ease-out toward 88% while loading
        const float ease = 1.0f - std::exp(-dt * 3.4f);
        st.progress += (0.88f - st.progress) * ease;
        st.alpha = std::min(1.0f, st.alpha + dt * 12.0f);
        st.shimmer += dt * 1.45f;
        if (st.shimmer > 1.0f) st.shimmer -= 1.0f;
        return true;
    }

    if (st.progress <= 0.0f && st.alpha <= 0.0f) {
        st.progress = 0.0f;
        st.alpha = 0.0f;
        st.shimmer = 0.0f;
        return false;
    }

    if (st.progress < 1.0f) {
        st.progress = std::min(1.0f, st.progress + dt * 6.4f);
        st.alpha = 1.0f;
        return true;
    }

    st.alpha = std::max(0.0f, st.alpha - dt * 5.6f);
    if (st.alpha <= 0.005f) {
        st.progress = 0.0f;
        st.alpha = 0.0f;
        st.shimmer = 0.0f;
        return false;
    }
    return true;
}

float ComputeExpSmoothAlpha(float dt_sec, float rate) {
    const float dt = std::clamp(dt_sec, 0.001f, 0.05f);
    return std::clamp(1.0f - std::exp(-dt * rate), 0.001f, 1.0f);
}


int ComputeNextMruTabId(const std::vector<int>& mru_ids, int active_id, bool reverse) {
    if (mru_ids.size() <= 1) return active_id;
    size_t idx = 0;
    bool found = false;
    for (size_t i = 0; i < mru_ids.size(); ++i) {
        if (mru_ids[i] == active_id) {
            idx = i;
            found = true;
            break;
        }
    }
    if (!found) return mru_ids.front();
    const size_t n = mru_ids.size();
    const size_t next = reverse ? ((idx + n - 1) % n) : ((idx + 1) % n);
    return mru_ids[next];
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



std::string_view GetTimeOfDayGreeting(int hour_24) {
    if (hour_24 >= 5 && hour_24 < 12) return "Good morning, let's explore";
    if (hour_24 >= 12 && hour_24 < 18) return "Good afternoon, let's explore";
    return "Good evening, let's explore";
}

bool ShouldThrottleSnapshotPush(uint64_t now_ms, uint64_t last_push_ms, bool force) {
    if (force || last_push_ms == 0 || now_ms < last_push_ms) return false;
    return (now_ms - last_push_ms) < 120ULL;
}


std::string FormatStartDatePill(int day_of_week, int month, int day, int hour_24, int minute) {
    static constexpr const char* kDays[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };
    static constexpr const char* kMonths[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    const int d_idx = (day_of_week >= 0 && day_of_week < 7) ? day_of_week : 0;
    const int m_idx = (month >= 1 && month <= 12) ? (month - 1) : 0;
    const int h_clamped = std::clamp(hour_24, 0, 23);
    const int min_clamped = std::clamp(minute, 0, 59);
    const bool pm = (h_clamped >= 12);
    int h12 = h_clamped % 12;
    if (h12 == 0) h12 = 12;

    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "%s, %s %d \xC2\xB7 %d:%02d %s",
                  kDays[d_idx], kMonths[m_idx], std::clamp(day, 1, 31),
                  h12, min_clamped, pm ? "PM" : "AM");
    return std::string(buf);
}


std::string NormalizeMemoryMode(std::string_view raw_mode) {
    const std::string m = ToLowerAscii(Trim(raw_mode));
    if (m == "ultralight" || m == "ultra-light" || m == "ultra") return "ultralight";
    return "balanced";
}

bool ShouldEvictHiddenFlyout(uint64_t now_ms, uint64_t hidden_at_ms, bool is_ultralight) {
    if (hidden_at_ms == 0 || now_ms < hidden_at_ms) return false;
    const uint64_t threshold_ms = is_ultralight ? 30000ULL : 90000ULL;
    return (now_ms - hidden_at_ms) >= threshold_ms;
}

bool ShouldRecycleClosedTabController(bool is_private, bool has_pooled, bool is_ultralight) {
    if (is_private || has_pooled || is_ultralight) return false;
    return true;
}


std::string ClassifyAutocompleteKind(bool is_bookmark, std::string_view url) {
    if (is_bookmark) return "bookmark";
    const std::string ul = ToLowerAscii(Trim(url));
    if (ul.starts_with("http://") || ul.starts_with("https://") ||
        ul.starts_with("browsebai://") || ul.starts_with("file://")) {
        return "url";
    }
    return "search";
}

TabHoverStatusInfo DescribeTabHoverStatus(bool is_active, bool is_discarded, bool is_suspended,
                                          bool is_pinned, bool is_private, bool is_playing_audio,
                                          bool is_muted, uint32_t accent_rgb) {
    if (is_discarded) return {"Discarded (0 MB RAM)", 0x94A3B8u};
    if (is_suspended) return {"Sleeping (Low RAM)", 0xF59E0Bu};
    if (is_muted) return {"Audio Muted", 0xF43F5Eu};
    if (is_playing_audio) return {"Playing Audio", 0x10B981u};
    if (is_private) return {"InPrivate Tab", 0xA855F7u};
    if (is_pinned) return {"Pinned Tab", accent_rgb};
    if (is_active) return {"Active Tab", accent_rgb};
    return {"Background Tab", 0x94A3B8u};
}


std::string NormalizeStartBgPreset(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "indigo" || id == "emerald" || id == "crimson" || id == "obsidian") return id;
    return "slate";
}

StartBgPreset GetStartBgPreset(std::string_view id) {
    const std::string norm = NormalizeStartBgPreset(id);
    if (norm == "indigo") return {"indigo", "Midnight Indigo", 0x0F132Au, 0x6366F1u, 0.22f};
    if (norm == "emerald") return {"emerald", "Aurora Emerald", 0x0B1B1Au, 0x10B981u, 0.20f};
    if (norm == "crimson") return {"crimson", "Crimson Dusk", 0x1D1119u, 0xF43F5Eu, 0.19f};
    if (norm == "obsidian") return {"obsidian", "Obsidian OLED", 0x06080Du, 0x000000u, 0.10f};
    return {"slate", "Frosted Slate", 0x111826u, 0x000000u, 0.16f};
}

std::string NormalizeIdmExtensions(std::string_view raw_csv) {
    std::string out;
    std::unordered_set<std::string> seen;
    size_t pos = 0;
    while (pos < raw_csv.size()) {
        const size_t sep = raw_csv.find_first_of(",; ", pos);
        const std::string_view tok = (sep == std::string_view::npos) ? raw_csv.substr(pos) : raw_csv.substr(pos, sep - pos);
        std::string clean = ToLowerAscii(Trim(tok));
        while (!clean.empty() && clean.front() == '.') clean.erase(clean.begin());
        clean.erase(std::remove_if(clean.begin(), clean.end(), [](unsigned char c) {
            return !std::isalnum(c);
        }), clean.end());
        if (!clean.empty() && clean.size() <= 12 && seen.insert(clean).second) {
            if (!out.empty()) out.push_back(',');
            out.append(clean);
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return out;
}

bool ShouldHandoffDownloadToIdm(std::string_view filename, std::string_view url,
                                int64_t total_bytes, int min_size_mb,
                                std::string_view allowed_exts_csv) {
    if (min_size_mb > 0 && total_bytes > 0) {
        const int64_t min_bytes = static_cast<int64_t>(min_size_mb) * 1024LL * 1024LL;
        if (total_bytes < min_bytes) return false;
    }
    const std::string norm_exts = NormalizeIdmExtensions(allowed_exts_csv);
    if (norm_exts.empty()) return true;

    auto extract_ext = [](std::string_view s) -> std::string {
        const size_t q = s.find_first_of("?#");
        if (q != std::string_view::npos) s = s.substr(0, q);
        const size_t slash = s.find_last_of("/\\");
        if (slash != std::string_view::npos) s = s.substr(slash + 1);
        const size_t dot = s.rfind('.');
        if (dot == std::string_view::npos || dot + 1 >= s.size()) return {};
        return ToLowerAscii(Trim(s.substr(dot + 1)));
    };

    std::string ext = extract_ext(filename);
    if (ext.empty()) ext = extract_ext(url);
    if (ext.empty()) return false;

    size_t pos = 0;
    while (pos < norm_exts.size()) {
        const size_t sep = norm_exts.find(',', pos);
        const std::string_view item = (sep == std::string_view::npos)
            ? std::string_view(norm_exts).substr(pos)
            : std::string_view(norm_exts).substr(pos, sep - pos);
        if (item == ext) return true;
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return false;
}


bool MatchesTabFilter(std::string_view title, std::string_view url, std::string_view query) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty()) return true;
    return ContainsLowerNeedle(title, q) || ContainsLowerNeedle(url, q);
}

CoverCropRect ComputeCoverCropRect(float img_w, float img_h, float dest_w, float dest_h) {
    if (img_w <= 0.0f || img_h <= 0.0f || dest_w <= 0.0f || dest_h <= 0.0f) {
        return {0.0f, 0.0f, std::max<float>(1.0f, img_w), std::max<float>(1.0f, img_h)};
    }
    const float img_aspect = img_w / img_h;
    const float dst_aspect = dest_w / dest_h;
    if (img_aspect > dst_aspect) {
        const float crop_w = img_h * dst_aspect;
        return {(img_w - crop_w) * 0.5f, 0.0f, crop_w, img_h};
    }
    const float crop_h = img_w / dst_aspect;
    return {0.0f, (img_h - crop_h) * 0.5f, img_w, crop_h};
}

float StepSidebarAnimWidth(float current_w, float target_w, float dt_sec, bool& moving_out) {
    const float diff = target_w - current_w;
    if (std::abs(diff) <= 0.25f) {
        moving_out = false;
        return target_w;
    }
    const float alpha = ComputeExpSmoothAlpha(dt_sec, 26.0f);
    const float next_w = current_w + diff * alpha;
    if (std::abs(target_w - next_w) <= 0.25f) {
        moving_out = false;
        return target_w;
    }
    moving_out = true;
    return next_w;
}


double ClampDefaultZoom(double factor) {
    return std::clamp(std::round(factor * 100.0) / 100.0, 0.50, 2.00);
}

double ResolveZoomForHost(const std::string& host, double default_zoom,
                          const std::unordered_map<std::string, double>& zoom_by_host) {
    const double def_z = ClampDefaultZoom(default_zoom);
    if (!host.empty()) {
        auto it = zoom_by_host.find(host);
        if (it != zoom_by_host.end()) {
            return ClampZoomFactor(it->second);
        }
    }
    return def_z;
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


std::string FormatDownloadSpeed(double bytes_per_sec) {
    if (!std::isfinite(bytes_per_sec) || bytes_per_sec < 1.0) return {};
    char buf[48]{};
    if (bytes_per_sec >= 1024.0 * 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.1f MB/s", bytes_per_sec / (1024.0 * 1024.0));
    } else if (bytes_per_sec >= 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.0f KB/s", bytes_per_sec / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f B/s", bytes_per_sec);
    }
    return buf;
}

std::string FormatEtaSeconds(int64_t seconds) {
    if (seconds <= 0) return {};
    if (seconds < 60) {
        return std::to_string(seconds) + "s left";
    }
    const int64_t mins = seconds / 60;
    const int64_t secs = seconds % 60;
    if (mins < 60) {
        return std::to_string(mins) + "m " + std::to_string(secs) + "s left";
    }
    const int64_t hrs = mins / 60;
    const int64_t rem_m = mins % 60;
    return std::to_string(hrs) + "h " + std::to_string(rem_m) + "m left";
}

int64_t ComputeDownloadEtaSeconds(int64_t bytes_received, int64_t total_bytes, double bytes_per_sec) {
    if (total_bytes <= 0 || bytes_received >= total_bytes || !std::isfinite(bytes_per_sec) || bytes_per_sec < 1.0) return -1;
    const double rem = static_cast<double>(total_bytes - bytes_received);
    const int64_t eta = static_cast<int64_t>(std::ceil(rem / bytes_per_sec));
    return std::clamp<int64_t>(eta, 1, 86400 * 7);
}


int ComputeActiveIndexAfterClose(int active_index, int closed_index, int new_count) {
    if (new_count <= 0) return -1;
    if (closed_index < active_index) {
        return std::clamp(active_index - 1, 0, new_count - 1);
    }
    return std::clamp(active_index, 0, new_count - 1);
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

float ComputeSplitRatioFromPointer(float pointer_x, float viewport_left, float viewport_width) {
    const float w = std::max<float>(1.0f, viewport_width);
    return ClampSplitRatio((pointer_x - viewport_left) / w);
}

bool ShouldShowZoomPill(double active_zoom, double baseline_zoom) {
    return std::abs(active_zoom - baseline_zoom) > 0.01;
}


bool ShouldPersistZoomEvent(bool is_navigating, bool is_loading, bool is_internal,
                            uint64_t now_ms, uint64_t suppress_until_ms) {
    if (is_navigating || is_loading || is_internal) return false;
    if (suppress_until_ms > 0 && now_ms < suppress_until_ms) return false;
    return true;
}


namespace {

uint16_t ReadZipLe16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadZipLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct ZipEocdInfo {
    uint32_t total_entries = 0;
    uint32_t cd_size = 0;
    uint32_t cd_offset = 0;
    uint64_t eocd_file_offset = 0;
};

bool FindZipEocdInTail(const uint8_t* tail, size_t tail_size, uint64_t tail_file_offset, ZipEocdInfo& out) {
    if (!tail || tail_size < 22) return false;
    for (size_t i = tail_size - 22; ; --i) {
        if (ReadZipLe32(tail + i) == 0x06054b50u) {
            const uint16_t comment_len = ReadZipLe16(tail + i + 20);
            if (i + 22u + comment_len == tail_size) {
                const uint16_t disk_num = ReadZipLe16(tail + i + 4);
                const uint16_t cd_disk = ReadZipLe16(tail + i + 6);
                const uint16_t disk_entries = ReadZipLe16(tail + i + 8);
                const uint16_t total_entries = ReadZipLe16(tail + i + 10);
                const uint32_t cd_size = ReadZipLe32(tail + i + 12);
                const uint32_t cd_offset = ReadZipLe32(tail + i + 16);
                if (disk_num != 0 || cd_disk != 0 || disk_entries != total_entries) return false;
                if (total_entries == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) return false;
                out.total_entries = total_entries;
                out.cd_size = cd_size;
                out.cd_offset = cd_offset;
                out.eocd_file_offset = tail_file_offset + static_cast<uint64_t>(i);
                return true;
            }
        }
        if (i == 0) break;
    }
    return false;
}

} // namespace

bool IsSafeArchiveEntryPath(std::string_view entry_path) {
    if (entry_path.empty()) return false;
    if (entry_path.front() == '/' || entry_path.front() == '\\') return false;
    for (char c : entry_path) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20u || c == ':') return false;
    }
    size_t pos = 0;
    while (pos < entry_path.size()) {
        size_t sep = entry_path.find_first_of("/\\", pos);
        const std::string_view seg = (sep == std::string_view::npos)
                                         ? entry_path.substr(pos)
                                         : entry_path.substr(pos, sep - pos);
        if (seg == "..") return false;
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return true;
}

bool ValidateZipCentralDirectory(const uint8_t* cd_data, size_t cd_size,
                                 uint32_t expected_entries, std::string* bad_entry_out) {
    if (expected_entries == 0) return cd_size == 0;
    if (!cd_data || cd_size < 46) return false;

    size_t pos = 0;
    for (uint32_t idx = 0; idx < expected_entries; ++idx) {
        if (pos + 46 > cd_size) return false;
        if (ReadZipLe32(cd_data + pos) != 0x02014b50u) return false;

        const uint16_t version_made_by = ReadZipLe16(cd_data + pos + 4);
        const uint16_t name_len = ReadZipLe16(cd_data + pos + 28);
        const uint16_t extra_len = ReadZipLe16(cd_data + pos + 30);
        const uint16_t comment_len = ReadZipLe16(cd_data + pos + 32);
        const uint32_t external_attr = ReadZipLe32(cd_data + pos + 38);

        const size_t var_len = static_cast<size_t>(name_len) + extra_len + comment_len;
        if (var_len > cd_size - (pos + 46)) return false;

        const std::string_view name(reinterpret_cast<const char*>(cd_data + pos + 46), name_len);
        const uint8_t host_os = static_cast<uint8_t>(version_made_by >> 8);
        const bool is_unix_symlink = (host_os == 3u) && (((external_attr >> 16) & 0xF000u) == 0xA000u);

        if (is_unix_symlink || !IsSafeArchiveEntryPath(name)) {
            if (bad_entry_out) *bad_entry_out = std::string(name);
            return false;
        }
        pos += 46 + var_len;
    }
    return true;
}

bool ValidateZipArchiveBytes(const uint8_t* data, size_t size, std::string* bad_entry_out) {
    if (!data || size < 22) return false;
    const size_t tail_len = std::min<size_t>(size, 65557u);
    const size_t tail_off = size - tail_len;
    ZipEocdInfo eocd{};
    if (!FindZipEocdInTail(data + tail_off, tail_len, static_cast<uint64_t>(tail_off), eocd)) {
        return false;
    }
    constexpr uint32_t kMaxCdBytes = 16u * 1024u * 1024u;
    if (eocd.cd_size > kMaxCdBytes) return false;
    if (static_cast<uint64_t>(eocd.cd_offset) > eocd.eocd_file_offset) return false;
    if (static_cast<uint64_t>(eocd.cd_size) > eocd.eocd_file_offset - static_cast<uint64_t>(eocd.cd_offset)) return false;
    return ValidateZipCentralDirectory(data + eocd.cd_offset, eocd.cd_size, eocd.total_entries, bad_entry_out);
}

bool ValidateZipFilePaths(const std::filesystem::path& zip_path, std::string* bad_entry_out) {
    std::error_code ec;
    const uintmax_t fsize = std::filesystem::file_size(zip_path, ec);
    if (ec || fsize < 22) return false;

    std::ifstream in(zip_path, std::ios::binary);
    if (!in.is_open()) return false;

    const size_t tail_len = static_cast<size_t>(std::min<uintmax_t>(fsize, 65557u));
    const uint64_t tail_off = static_cast<uint64_t>(fsize) - static_cast<uint64_t>(tail_len);
    std::vector<uint8_t> tail(tail_len);
    in.seekg(static_cast<std::streamoff>(tail_off), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail_len))) {
        return false;
    }

    ZipEocdInfo eocd{};
    if (!FindZipEocdInTail(tail.data(), tail.size(), tail_off, eocd)) {
        return false;
    }
    constexpr uint32_t kMaxCdBytes = 16u * 1024u * 1024u;
    if (eocd.cd_size > kMaxCdBytes) return false;
    if (static_cast<uint64_t>(eocd.cd_offset) > eocd.eocd_file_offset) return false;
    if (static_cast<uint64_t>(eocd.cd_size) > eocd.eocd_file_offset - static_cast<uint64_t>(eocd.cd_offset)) return false;

    if (eocd.cd_size == 0) {
        return eocd.total_entries == 0;
    }
    std::vector<uint8_t> cd(eocd.cd_size);
    in.seekg(static_cast<std::streamoff>(eocd.cd_offset), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(eocd.cd_size))) {
        return false;
    }
    return ValidateZipCentralDirectory(cd.data(), cd.size(), eocd.total_entries, bad_entry_out);
}


float ComputeTabStripScrollStep(float current_scroll, float delta, float max_scroll) {
    if (max_scroll <= 0.0f) return 0.0f;
    return std::clamp(current_scroll + delta, 0.0f, max_scroll);
}

size_t SelectLruEvictionIndex(const std::vector<uint64_t>& last_used_stamps) {
    if (last_used_stamps.empty()) return 0;
    size_t best_idx = 0;
    uint64_t best_stamp = last_used_stamps[0];
    for (size_t i = 1; i < last_used_stamps.size(); ++i) {
        if (last_used_stamps[i] < best_stamp) {
            best_stamp = last_used_stamps[i];
            best_idx = i;
        }
    }
    return best_idx;
}


float ComputeDownloadProgressFraction(int64_t bytes_received, int64_t total_bytes, bool completed) {
    if (completed) return 1.0f;
    if (total_bytes > 0) {
        return std::clamp(static_cast<float>(bytes_received) / static_cast<float>(total_bytes), 0.0f, 1.0f);
    }
    return bytes_received > 0 ? 0.30f : 0.18f;
}


bool ShouldSuppressPopupReopen(uint64_t now_ms, uint64_t last_closed_ms, uint64_t window_ms) {
    return last_closed_ms > 0 && now_ms >= last_closed_ms && (now_ms - last_closed_ms) <= window_ms;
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

std::string NormalizeAddressInputWithCustom(std::string_view raw_input,
                                            std::string_view engine_id,
                                            std::string_view custom_search_url) {
    const std::string bang = ResolveBangSearchUrl(raw_input);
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

bool IsSameOriginHost(std::string_view url_a, std::string_view page_host) {
    if (page_host.empty()) return false;
    const std::string req_host = ExtractHost(url_a);
    return !req_host.empty() && req_host == page_host;
}

int ClampReorderIndex(size_t count, int target_idx) {
    if (count == 0) return -1;
    return std::clamp(target_idx, 0, static_cast<int>(count) - 1);
}

int ClampTabDragTargetIndex(int drag_index, int target_index, int tab_count, int pinned_count, bool dragged_is_pinned) {
    if (tab_count <= 1 || drag_index < 0 || drag_index >= tab_count || target_index < 0) return -1;
    const int clamped_pinned = std::clamp(pinned_count, 0, tab_count);
    const int min_idx = dragged_is_pinned ? 0 : clamped_pinned;
    const int max_idx = dragged_is_pinned ? std::max<int>(0, clamped_pinned - 1) : (tab_count - 1);
    if (min_idx > max_idx) return drag_index;
    return std::clamp(target_index, min_idx, max_idx);
}

float ComputeDraggedTabX(float pointer_x, float grab_offset_x, float min_x, float max_x) {
    if (max_x <= min_x) return min_x;
    return std::clamp(pointer_x - grab_offset_x, min_x, max_x);
}

float StepSmoothPercent(float current, float target, float dt_sec, float rate) {
    const float clamped_target = std::clamp(target, 0.0f, 100.0f);
    const float clamped_cur = std::clamp(current, 0.0f, 100.0f);
    if (std::abs(clamped_target - clamped_cur) <= 0.15f) return clamped_target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = clamped_cur + (clamped_target - clamped_cur) * alpha;
    return (std::abs(clamped_target - next) <= 0.15f) ? clamped_target : std::clamp(next, 0.0f, 100.0f);
}

bool ShouldSkipHoverHitTest(double now_sec, double last_sec, double min_interval_sec) {
    return last_sec > 0.0 && now_sec >= last_sec && (now_sec - last_sec) < min_interval_sec;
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

float ComputeDraggedTabY(float pointer_y, float grab_offset_y, float min_y, float max_y) {
    if (max_y <= min_y) return min_y;
    return std::clamp(pointer_y - grab_offset_y, min_y, max_y);
}

int ComputeActiveIndexAfterCloseWithParent(int active_index, int closed_index, int parent_index_after_erase, int new_count) {
    if (new_count <= 0) return -1;
    if (active_index == closed_index && parent_index_after_erase >= 0 && parent_index_after_erase < new_count) {
        return parent_index_after_erase;
    }
    return ComputeActiveIndexAfterClose(active_index, closed_index, new_count);
}

std::string FormatCollapsedGroupLabel(std::string_view group_name, int hidden_count) {
    std::string out(group_name);
    if (hidden_count > 0) {
        out.push_back(' ');
        out.append(std::to_string(hidden_count));
    }
    return out;
}

int ScoreQuickSwitcherMatch(std::string_view query, std::string_view title, std::string_view subtitle) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty()) return 10;
    const std::string t = ToLowerAscii(title);
    const std::string sub = ToLowerAscii(subtitle);
    if (t == q) return 1000;
    if (t.starts_with(q)) return 800;
    if (sub.starts_with(q)) return 650;
    if (t.find(q) != std::string::npos) return 500;
    if (sub.find(q) != std::string::npos) return 350;
    size_t qi = 0;
    for (size_t i = 0; i < t.size() && qi < q.size(); ++i) {
        if (t[i] == q[qi]) ++qi;
    }
    if (qi == q.size()) return 200;
    qi = 0;
    for (size_t i = 0; i < sub.size() && qi < q.size(); ++i) {
        if (sub[i] == q[qi]) ++qi;
    }
    if (qi == q.size()) return 120;
    return 0;
}

int ApplyDragSwapHysteresis(int current_idx, int candidate_idx, float probe_pos, float boundary_pos, float deadzone_px) {
    if (current_idx < 0 || candidate_idx < 0 || current_idx == candidate_idx) return candidate_idx;
    const float dz = std::max<float>(0.0f, deadzone_px);
    if (candidate_idx > current_idx) {
        return (probe_pos >= boundary_pos + dz) ? candidate_idx : current_idx;
    }
    return (probe_pos <= boundary_pos - dz) ? candidate_idx : current_idx;
}


bool ShouldDetachDraggedTab(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs) {
    if (vertical_tabs || tab_count <= 1) return false;
    const float threshold = 42.0f * std::max<float>(1.0f, scale);
    return pointer_y >= (tab_strip_bottom_y + threshold);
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

std::string NormalizeTabGroupName(std::string_view raw_name) {
    std::string s = Trim(raw_name);
    if (s.size() > 24) s.resize(24);
    return Trim(s);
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

bool ShouldPaintRegion(int reg_left, int reg_top, int reg_right, int reg_bottom, const int dirty_ltrb[4]) {
    if (!dirty_ltrb) return true;
    const int dl = dirty_ltrb[0];
    const int dt = dirty_ltrb[1];
    const int dr = dirty_ltrb[2];
    const int db = dirty_ltrb[3];
    if (dr <= dl || db <= dt) return true;
    return !(reg_right <= dl || reg_left >= dr || reg_bottom <= dt || reg_top >= db);
}

std::string_view FormatProcessKindLabel(int kind_code) {
    switch (kind_code) {
        case 0: return "BrowseBai Engine";
        case 1: return "BrowseBai Tab Renderer";
        case 2: return "BrowseBai Utility";
        case 3: return "BrowseBai Sandbox";
        case 4: return "BrowseBai GPU";
        case 5: return "BrowseBai Plugin";
        case 6: return "BrowseBai Broker";
        default: return "BrowseBai Helper";
    }
}

size_t ClampDroppedUrlFileBytes(size_t file_size) {
    constexpr size_t kMaxUrlShortcutBytes = 16384;
    return std::min<size_t>(file_size, kMaxUrlShortcutBytes);
}

std::string EscapeCommandLineArg(std::string_view arg) {
    std::string out;
    out.reserve(arg.size() + 4);
    out.push_back('"');
    for (char c : arg) {
        if (c == '"' || c == '\r' || c == '\n') continue;
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}


float StepSmoothScroll(float current, float target, float dt_sec, float rate) {
    if (std::abs(target - current) <= 0.45f) return target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = current + (target - current) * alpha;
    return (std::abs(target - next) <= 0.45f) ? target : next;
}

bool ShouldShowDetachCue(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs) {
    if (vertical_tabs || tab_count <= 1) return false;
    const float s = std::max<float>(1.0f, scale);
    const float cue_y = tab_strip_bottom_y + 22.0f * s;
    const float detach_y = tab_strip_bottom_y + 42.0f * s;
    return pointer_y >= cue_y && pointer_y < detach_y;
}


bool ShouldRetryWebViewEnvError(uint32_t hresult_u32, int attempt, int max_retries) {
    if (attempt < 0 || attempt >= max_retries) return false;
    // ERROR_SHARING_VIOLATION (0x80070020), ERROR_LOCK_VIOLATION (0x80070021), ERROR_INVALID_STATE (0x8007139F)
    return hresult_u32 == 0x80070020u || hresult_u32 == 0x80070021u || hresult_u32 == 0x8007139Fu;
}

uint32_t ComputeWebViewEnvRetryDelayMs(int attempt) {
    if (attempt <= 1) return 250u;
    if (attempt == 2) return 350u;
    return 500u;
}


float ComputeStartPageContentHeight(int ql_count, bool show_add_tile, float scale, int cols) {
    const int c = NormalizeStartGridCols(cols);
    const int clamped_ql = std::clamp(ql_count, 0, kMaxStartQuickLinks);
    const int slots = std::max<int>(1, clamped_ql + (show_add_tile ? 1 : 0));
    const int rows = (slots + c - 1) / c;
    const float grid_h = static_cast<float>(rows) * 54.0f + static_cast<float>(std::max<int>(0, rows - 1)) * 14.0f;
    return (260.0f + grid_h) * std::max<float>(1.0f, scale);
}

int ComputeQuickLinkDropIndex(float probe_x, float probe_y, float grid_left, float grid_top,
                              float card_w, float card_h, float gap, int cols, int ql_count) {
    if (ql_count <= 1 || cols <= 0 || card_w <= 0.0f || card_h <= 0.0f) return -1;
    const float step_x = card_w + gap;
    const float step_y = card_h + gap;
    const int rows = (ql_count + cols - 1) / cols;
    const int col = std::clamp<int>(static_cast<int>(std::floor((probe_x - grid_left) / step_x)), 0, cols - 1);
    const int row = std::clamp<int>(static_cast<int>(std::floor((probe_y - grid_top) / step_y)), 0, std::max<int>(0, rows - 1));
    return std::clamp<int>(row * cols + col, 0, ql_count - 1);
}

float StepQuickLinkAnimPos(float current, float target, float dt_sec, float rate) {
    if (std::abs(target - current) <= 0.35f) return target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = current + (target - current) * alpha;
    return (std::abs(target - next) <= 0.35f) ? target : next;
}


uint8_t ComputePopupFadeAlpha(uint64_t elapsed_ms, uint64_t duration_ms) {
    if (duration_ms == 0 || elapsed_ms >= duration_ms) return 255u;
    const float t = static_cast<float>(elapsed_ms) / static_cast<float>(duration_ms);
    const float inv = 1.0f - t;
    const float eased = 1.0f - inv * inv * inv;
    const int a = static_cast<int>(std::lround(48.0f + eased * 207.0f));
    return static_cast<uint8_t>(std::clamp<int>(a, 48, 255));
}

int NormalizeStartGridCols(int cols) {
    return (cols == 5) ? 5 : 4;
}

std::string NormalizeWallpaperDim(std::string_view raw) {
    const std::string low = ToLowerAscii(Trim(raw));
    if (low == "light" || low == "deep") return low;
    return "medium";
}

float ResolveWallpaperDimAlpha(std::string_view dim) {
    const std::string norm = NormalizeWallpaperDim(dim);
    if (norm == "light") return 0.34f;
    if (norm == "deep") return 0.74f;
    return 0.56f;
}

bool SerializeFaviconBbic(uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra, std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    if (w == 0 || h == 0 || w > 64 || h > 64) return false;
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (bgra.size() != expected) return false;
    out_bytes.resize(12u + expected);
    out_bytes[0] = 'B'; out_bytes[1] = 'B'; out_bytes[2] = 'I'; out_bytes[3] = 'C';
    auto put_u32 = [&](size_t off, uint32_t v) {
        out_bytes[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        out_bytes[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        out_bytes[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        out_bytes[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };
    put_u32(4, w);
    put_u32(8, h);
    std::copy(bgra.begin(), bgra.end(), out_bytes.begin() + 12);
    return true;
}

bool DeserializeFaviconBbic(const std::vector<uint8_t>& bytes, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    if (bytes.size() < 16u) return false;
    if (bytes[0] != 'B' || bytes[1] != 'B' || bytes[2] != 'I' || bytes[3] != 'C') return false;
    auto get_u32 = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(bytes[off]) |
               (static_cast<uint32_t>(bytes[off + 1]) << 8) |
               (static_cast<uint32_t>(bytes[off + 2]) << 16) |
               (static_cast<uint32_t>(bytes[off + 3]) << 24);
    };
    const uint32_t w = get_u32(4);
    const uint32_t h = get_u32(8);
    if (w == 0 || h == 0 || w > 64 || h > 64) return false;
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (bytes.size() != 12u + expected) return false;
    out_w = w;
    out_h = h;
    out_bgra.assign(bytes.begin() + 12, bytes.end());
    return true;
}


bool ShouldPruneFaviconCache(size_t current_files, size_t max_files) {
    return max_files > 0 && current_files > max_files;
}


uint32_t ComputeAnimTimerIntervalMs(int monitor_hz, bool high_precision_drag) {
    if (high_precision_drag) return 10u;
    if (monitor_hz >= 75) return 10u;
    return 12u;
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

} // namespace browsebai
