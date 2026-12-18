#include "core_logic.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace browsebai {

namespace {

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

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::vector<uint8_t> DecodeBase64(std::string_view input) {
    static constexpr int8_t kTable[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };

    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (c == '=') break;
        const int8_t d = kTable[c];
        if (d == -1) continue;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

bool HasScheme(std::string_view s) {
    const size_t pos = s.find("://");
    if (pos == std::string_view::npos || pos == 0) {
        return false;
    }
    for (size_t i = 0; i < pos; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') {
            return false;
        }
    }
    return true;
}

bool LooksLikeHostOrIp(std::string_view s) {
    if (s.empty() || s.find(' ') != std::string_view::npos) {
        return false;
    }
    const std::string lower = ToLowerAscii(s);
    if (lower == "localhost" || lower.starts_with("localhost:") || lower.starts_with("localhost/")) {
        return true;
    }
    const size_t slash = s.find('/');
    const std::string_view authority = (slash == std::string_view::npos) ? s : s.substr(0, slash);
    const size_t dot = authority.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= authority.size()) {
        return false;
    }
    return true;
}

} // namespace

std::string_view GetSearchEngineTemplate(std::string_view engine_id) {
    if (engine_id == "google") return "https://www.google.com/search?q=";
    if (engine_id == "brave") return "https://search.brave.com/search?q=";
    if (engine_id == "bing") return "https://www.bing.com/search?q=";
    if (engine_id == "startpage") return "https://www.startpage.com/sp/search?query=";
    return "https://duckduckgo.com/?q=";
}

std::string_view GetSearchEngineHomeUrl(std::string_view engine_id) {
    if (engine_id == "google") return "https://www.google.com/";
    if (engine_id == "brave") return "https://search.brave.com/";
    if (engine_id == "bing") return "https://www.bing.com/";
    if (engine_id == "startpage") return "https://www.startpage.com/";
    return "https://duckduckgo.com/";
}

std::string_view GetSearchEngineName(std::string_view engine_id) {
    if (engine_id == "google") return "Google";
    if (engine_id == "brave") return "Brave Search";
    if (engine_id == "bing") return "Bing";
    if (engine_id == "startpage") return "Startpage";
    return "DuckDuckGo";
}

std::string NormalizeAddressInput(std::string_view raw_input, std::string_view search_template) {
    const std::string trimmed = Trim(raw_input);
    if (trimmed.empty()) {
        return std::string(kNewTabUrl);
    }
    const std::string lower = ToLowerAscii(trimmed);
    if (lower == kNewTabUrl || lower.starts_with("about:") || lower.starts_with("edge:") || HasScheme(trimmed)) {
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
    if (start >= url.size()) {
        return {};
    }
    size_t end = url.find_first_of("/?#", start);
    std::string_view authority = (end == std::string_view::npos)
                                     ? url.substr(start)
                                     : url.substr(start, end - start);
    const size_t at = authority.rfind('@');
    if (at != std::string_view::npos) {
        authority = authority.substr(at + 1);
    }
    const size_t colon = authority.find(':');
    if (colon != std::string_view::npos) {
        authority = authority.substr(0, colon);
    }
    std::string host = ToLowerAscii(authority);
    if (host.starts_with("www.")) {
        host.erase(0, 4);
    }
    return host;
}

std::optional<SemVer> ParseSemVer(std::string_view text) {
    std::string s = Trim(text);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) {
        s.erase(0, 1);
    }
    const size_t dash = s.find('-');
    if (dash != std::string::npos) {
        s.resize(dash);
    }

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
        if (ec != std::errc{} || ptr != token.data() + token.size() || val < 0) {
            return false;
        }
        out = val;
        pos = (dot == std::string::npos) ? s.size() + 1 : dot + 1;
        return true;
    };

    if (!parse_part(v.major)) return std::nullopt;
    if (!parse_part(v.minor)) return std::nullopt;
    if (pos <= s.size()) {
        if (!parse_part(v.patch)) return std::nullopt;
    }
    return v;
}

bool IsNewerVersion(std::string_view current_ver, std::string_view candidate_ver) {
    const auto cur = ParseSemVer(current_ver);
    const auto cand = ParseSemVer(candidate_ver);
    if (!cur || !cand) return false;
    return *cand > *cur;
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
        if (!fname.empty() && fname[0] == '*') {
            fname.erase(0, 1);
        }
        const size_t slash = fname.find_last_of("/\\");
        if (slash != std::string::npos) {
            fname = fname.substr(slash + 1);
        }
        if (ToLowerAscii(fname) == target_lower) {
            return hash;
        }
    }
    return std::nullopt;
}

bool ShouldSuspendTab(const TabSuspendState& state, uint64_t now_ms, uint64_t idle_threshold_ms) {
    if (idle_threshold_ms == 0 || state.is_active || state.is_pinned || state.is_audible || state.is_suspended) {
        return false;
    }
    if (now_ms < state.last_active_ms) {
        return false;
    }
    return (now_ms - state.last_active_ms) >= idle_threshold_ms;
}

std::optional<DecodedDataUri> DecodeDataUri(std::string_view uri) {
    if (!uri.starts_with("data:")) return std::nullopt;
    const size_t comma = uri.find(',');
    if (comma == std::string_view::npos) return std::nullopt;

    const std::string_view meta = uri.substr(5, comma - 5);
    const std::string_view payload = uri.substr(comma + 1);

    bool is_base64 = false;
    std::string mime = "text/plain";
    if (!meta.empty()) {
        std::string meta_str(meta);
        const std::string lower_meta = ToLowerAscii(meta);
        const size_t b64_pos = lower_meta.rfind(";base64");
        if (b64_pos != std::string::npos && b64_pos + 7 == lower_meta.size()) {
            is_base64 = true;
            meta_str.resize(b64_pos);
        }
        const size_t semi = meta_str.find(';');
        if (semi != std::string::npos) {
            meta_str.resize(semi);
        }
        if (!meta_str.empty()) {
            mime = meta_str;
        }
    }

    DecodedDataUri out;
    out.mime_type = std::move(mime);
    if (is_base64) {
        out.bytes = DecodeBase64(payload);
    } else {
        out.bytes.reserve(payload.size());
        for (size_t i = 0; i < payload.size(); ++i) {
            if (payload[i] == '%' && i + 2 < payload.size()) {
                const int hi = HexVal(payload[i + 1]);
                const int lo = HexVal(payload[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    out.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
                    i += 2;
                    continue;
                }
            }
            out.bytes.push_back(static_cast<uint8_t>(payload[i]));
        }
    }
    return out;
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
    if (unit == 0) {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f %s", val, kUnits[unit]);
    }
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
    if (lower == "about:blank" || lower == kNewTabUrl) return false;
    return lower.starts_with("http://") || lower.starts_with("https://");
}

std::string BuildStartPageHtml(const StartPageStats& stats) {
    const std::string eng_name(GetSearchEngineName(stats.search_engine_id));
    const std::string eng_tpl(GetSearchEngineTemplate(stats.search_engine_id));

    std::ostringstream html;
    html << "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
         << "<title>New Tab - BrowseBai</title>"
         << "<style>"
         << "*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,sans-serif}"
         << "body{background:#0e121a;color:#e2e8f0;min-height:100vh;display:flex;flex-direction:column;align-items:center;justify-content:center;padding:32px}"
         << ".brand{font-size:34px;font-weight:700;letter-spacing:.5px;margin-bottom:6px;color:#f8fafc}"
         << ".brand span{color:#38bdf8}"
         << ".sub{color:#94a3b8;font-size:13px;margin-bottom:28px}"
         << ".search-wrap{width:100%;max-width:580px;display:flex;background:#182030;border:1px solid #2b3548;border-radius:16px;padding:6px 10px;margin-bottom:28px}"
         << ".search-wrap:focus-within{border-color:#38bdf8}"
         << "input{flex:1;background:transparent;border:none;outline:none;color:#f8fafc;font-size:15px;padding:8px 10px}"
         << "button{background:#38bdf8;color:#0e121a;border:none;border-radius:10px;padding:8px 18px;font-weight:600;cursor:pointer}"
         << "button:hover{background:#7dd3fc}"
         << ".stats{display:flex;gap:16px;flex-wrap:wrap;justify-content:center;margin-bottom:32px}"
         << ".card{background:#141a24;border:1px solid #232d3f;border-radius:12px;padding:12px 20px;min-width:140px;text-align:center}"
         << ".num{font-size:20px;font-weight:700;color:#38bdf8}"
         << ".lbl{font-size:11px;color:#94a3b8;margin-top:4px;text-transform:uppercase;letter-spacing:.6px}"
         << ".dials{display:grid;grid-template-columns:repeat(auto-fit,minmax(110px,1fr));gap:12px;width:100%;max-width:580px}"
         << ".dial{background:#141a24;border:1px solid #232d3f;border-radius:12px;padding:14px 10px;text-align:center;color:#e2e8f0;text-decoration:none;font-size:13px;font-weight:500;transition:border-color .15s,background .15s}"
         << ".dial:hover{border-color:#38bdf8;background:#1c2433}"
         << "</style></head><body>"
         << "<div class='brand'>Browse<span>Bai</span></div>"
         << "<div class='sub'>Ultra-light &bull; Shield Active &bull; " << eng_name << "</div>"
         << "<form class='search-wrap' id='sf'>"
         << "<input id='q' type='text' placeholder='Search with " << eng_name << " or enter URL...' autofocus>"
         << "<button type='submit'>Go</button>"
         << "</form>"
         << "<div class='stats'>"
         << "<div class='card'><div class='num'>" << stats.total_ads_blocked << "</div><div class='lbl'>Ads Blocked</div></div>"
         << "<div class='card'><div class='num'>" << stats.active_filter_rules << "</div><div class='lbl'>Shield Rules</div></div>"
         << "<div class='card'><div class='num'>" << stats.suspended_tabs << "</div><div class='lbl'>Sleeping Tabs</div></div>"
         << "</div>"
         << "<div class='dials'>"
         << "<a class='dial' href='https://www.youtube.com/'>YouTube</a>"
         << "<a class='dial' href='https://github.com/leebayouk'>GitHub</a>"
         << "<a class='dial' href='https://www.reddit.com/'>Reddit</a>"
         << "<a class='dial' href='https://www.twitch.tv/'>Twitch</a>"
         << "<a class='dial' href='https://en.wikipedia.org/'>Wikipedia</a>"
         << "</div>"
         << "<script>"
         << "const tpl='" << eng_tpl << "';"
         << "document.getElementById('sf').addEventListener('submit',e=>{"
         << "e.preventDefault();const v=document.getElementById('q').value.trim();if(!v)return;"
         << "if(/^https?:\\/\\//i.test(v))location.href=v;"
         << "else if(/^[^\\s]+\\.[^\\s]+$/.test(v))location.href='https://'+v;"
         << "else location.href=tpl+encodeURIComponent(v);"
         << "});"
         << "</script></body></html>";
    return html.str();
}

} // namespace browsebai
