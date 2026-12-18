#include "core_logic.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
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

std::string NormalizeAddressInput(std::string_view raw_input, std::string_view search_template) {
    const std::string trimmed = Trim(raw_input);
    if (trimmed.empty()) {
        return "https://duckduckgo.com/";
    }
    const std::string lower = ToLowerAscii(trimmed);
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
    if (state.is_active || state.is_pinned || state.is_audible || state.is_suspended) {
        return false;
    }
    if (now_ms < state.last_active_ms) {
        return false;
    }
    return (now_ms - state.last_active_ms) >= idle_threshold_ms;
}

} // namespace browsebai
