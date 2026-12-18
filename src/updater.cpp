#include "updater.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "version.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <fstream>
#include <vector>

namespace browsebai {

namespace {

struct ParsedUrl {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool valid = false;
};

ParsedUrl CrackHttpsUrl(const std::wstring& url) {
    ParsedUrl out;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 2048;

    if (WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
        out.path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
        out.port = uc.nPort;
        out.valid = true;
    }
    return out;
}

bool HttpGetUrl(const std::wstring& full_url, std::string& body_out) {
    body_out.clear();
    const auto parsed = CrackHttpsUrl(full_url);
    if (!parsed.valid) return false;

    HINTERNET hSession = WinHttpOpen(L"BrowseBai-Updater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    HINTERNET hConnect = WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", parsed.path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    bool ok = false;
    if (hRequest) {
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
        WinHttpAddRequestHeaders(hRequest, L"Accept: application/vnd.github+json\r\n", -1L, WINHTTP_ADDREQ_FLAG_ADD);

        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD status = 0;
            DWORD sz = sizeof(status);
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                    const size_t prev = body_out.size();
                    body_out.resize(prev + avail);
                    DWORD read = 0;
                    if (!WinHttpReadData(hRequest, body_out.data() + prev, avail, &read)) {
                        body_out.resize(prev);
                        break;
                    }
                    body_out.resize(prev + read);
                }
                ok = !body_out.empty();
            }
        }
        WinHttpCloseHandle(hRequest);
    }

    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

std::string ExtractJsonStringField(const std::string& json, const std::string& key, size_t start_pos = 0) {
    const std::string needle = "\"" + key + "\"";
    const size_t k = json.find(needle, start_pos);
    if (k == std::string::npos) return {};
    const size_t colon = json.find(':', k + needle.size());
    if (colon == std::string::npos) return {};
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    const size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return json.substr(q1 + 1, q2 - q1 - 1);
}


std::string EscapePsSingleQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    return out;
}

} // namespace

bool ComputeFileSha256Hex(const std::filesystem::path& file_path, std::string& hex_out) {
    hex_out.clear();
    std::ifstream in(file_path, std::ios::binary);
    if (!in.is_open()) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return false;
    }

    DWORD hash_obj_size = 0, data_len = 0, hash_len = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hash_obj_size), sizeof(DWORD), &data_len, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_len), sizeof(DWORD), &data_len, 0);

    std::vector<UCHAR> hash_obj(hash_obj_size);
    std::vector<UCHAR> hash_val(hash_len);

    bool ok = false;
    if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, hash_obj.data(), hash_obj_size, nullptr, 0, 0))) {
        std::vector<char> buf(65536);
        bool stream_ok = true;
        while (in.good()) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const auto got = in.gcount();
            if (got > 0) {
                if (!BCRYPT_SUCCESS(BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()),
                                                   static_cast<ULONG>(got), 0))) {
                    stream_ok = false;
                    break;
                }
            }
        }
        if (stream_ok && BCRYPT_SUCCESS(BCryptFinishHash(hHash, hash_val.data(), hash_len, 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            hex_out.reserve(hash_len * 2);
            for (UCHAR b : hash_val) {
                hex_out.push_back(kHex[(b >> 4) & 0xF]);
                hex_out.push_back(kHex[b & 0xF]);
            }
            ok = true;
        }
        BCryptDestroyHash(hHash);
    }

    BCryptCloseAlgorithmProvider(hAlg, 0);
    return ok;
}

UpdateCheckResult CheckForGitHubUpdate() {
    UpdateCheckResult res;
    const std::wstring api_url = std::wstring(L"https://api.github.com/repos/") +
                                 kGitHubOwner + L"/" + kGitHubRepo + L"/releases/latest";
    std::string json;
    if (!HttpGetUrl(api_url, json)) {
        res.message = L"Could not reach GitHub Releases.";
        return res;
    }

    res.checked = true;
    res.latest_tag = ExtractJsonStringField(json, "tag_name");
    if (res.latest_tag.empty()) {
        res.message = L"No published release found yet.";
        return res;
    }

    size_t pos = 0;
    while (true) {
        const size_t idx = json.find("\"browser_download_url\"", pos);
        if (idx == std::string::npos) break;
        const std::string url = ExtractJsonStringField(json, "browser_download_url", idx);
        if (url.ends_with(".zip") && url.find("win64") != std::string::npos) {
            res.zip_download_url = url;
            const size_t slash = url.find_last_of('/');
            res.zip_asset_name = (slash != std::string::npos) ? url.substr(slash + 1) : "BrowseBai-win64.zip";
        } else if (url.ends_with("SHA256SUMS.txt")) {
            res.sums_download_url = url;
        }
        pos = idx + 22;
    }

    res.update_available = IsNewerVersion(kAppVersionUtf8, res.latest_tag);
    if (res.update_available) {
        res.message = L"Update available: " + Utf8ToWide(res.latest_tag) + L" (current v" + kAppVersion + L").";
    } else {
        res.message = L"BrowseBai v" + std::wstring(kAppVersion) + L" is up to date.";
    }
    return res;
}

bool DownloadAndApplyUpdate(const UpdateCheckResult& info, std::wstring& status_out) {
    if (info.zip_download_url.empty() || info.sums_download_url.empty()) {
        status_out = L"Release is missing win64 zip or SHA256SUMS.txt.";
        return false;
    }

    std::string sums_text;
    if (!HttpGetUrl(Utf8ToWide(info.sums_download_url), sums_text)) {
        status_out = L"Failed to download SHA256SUMS.txt.";
        return false;
    }

    const auto expected_hash = ParseSha256SumsForFile(sums_text, info.zip_asset_name);
    if (!expected_hash) {
        status_out = L"SHA256SUMS.txt does not contain an entry for this package.";
        return false;
    }

    std::string zip_bytes;
    if (!HttpGetUrl(Utf8ToWide(info.zip_download_url), zip_bytes)) {
        status_out = L"Failed to download update package.";
        return false;
    }

    const auto stage_dir = GetAppDataDir() / L"update_stage";
    std::error_code ec;
    std::filesystem::create_directories(stage_dir, ec);
    const auto zip_path = stage_dir / Utf8ToWide(info.zip_asset_name);

    {
        std::ofstream out(zip_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            status_out = L"Failed to write downloaded update zip.";
            return false;
        }
        out.write(zip_bytes.data(), static_cast<std::streamsize>(zip_bytes.size()));
    }

    std::string actual_hash;
    if (!ComputeFileSha256Hex(zip_path, actual_hash) || actual_hash != *expected_hash) {
        std::filesystem::remove(zip_path, ec);
        status_out = L"SHA-256 verification failed! Update aborted for safety.";
        return false;
    }

    const auto exe_dir = GetExeDir();
    const auto exe_path = exe_dir / L"BrowseBai.exe";
    const auto ps_path = stage_dir / L"apply_update.ps1";
    {
        std::ofstream ps(ps_path, std::ios::trunc);
        ps << "$pidToWait = " << GetCurrentProcessId() << "\n"
           << "Wait-Process -Id $pidToWait -ErrorAction SilentlyContinue\n"
           << "Start-Sleep -Milliseconds 400\n"
           << "Expand-Archive -Path '" << EscapePsSingleQuote(WideToUtf8(zip_path.wstring())) << "' -DestinationPath '"
           << EscapePsSingleQuote(WideToUtf8(exe_dir.wstring())) << "' -Force\n"
           << "Start-Process -FilePath '" << EscapePsSingleQuote(WideToUtf8(exe_path.wstring())) << "'\n";
    }

    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
                       ps_path.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        status_out = L"Verified SHA-256, but failed to launch updater helper.";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    status_out = L"SHA-256 verified. Restarting to apply update...";
    return true;
}

} // namespace browsebai
