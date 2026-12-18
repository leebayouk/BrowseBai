#include "updater.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "version.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <fstream>
#include <vector>

namespace browsebai {

namespace {

struct ParsedUrl {
    std::wstring host;
    std::wstring path_and_query;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    bool valid = false;
};

ParsedUrl CrackUrl(const std::wstring& url) {
    ParsedUrl out;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[4096]{};
    wchar_t extra_buf[4096]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = extra_buf;
    uc.dwExtraInfoLength = 4096;

    if (WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
        out.path_and_query.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
        if (uc.dwExtraInfoLength > 0) {
            out.path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        }
        if (out.path_and_query.empty()) {
            out.path_and_query = L"/";
        }
        out.port = uc.nPort;
        out.is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
        out.valid = true;
    }
    return out;
}

bool HttpGetUrl(const std::wstring& full_url,
                bool is_github_api,
                std::string& body_out,
                DWORD& http_status_out,
                DWORD& win_err_out,
                const std::function<void(int64_t received, int64_t total)>& on_chunk = nullptr) {
    body_out.clear();
    http_status_out = 0;
    win_err_out = 0;

    const auto parsed = CrackUrl(full_url);
    if (!parsed.valid) {
        win_err_out = ERROR_WINHTTP_INVALID_URL;
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"BrowseBai-Updater/1.6", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        hSession = WinHttpOpen(L"BrowseBai-Updater/1.6", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) {
        win_err_out = GetLastError();
        return false;
    }

    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);

    HINTERNET hConnect = WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0);
    if (!hConnect) {
        win_err_out = GetLastError();
        WinHttpCloseHandle(hSession);
        return false;
    }

    const DWORD flags = parsed.is_https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", parsed.path_and_query.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    bool ok = false;
    if (hRequest) {
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));

        if (is_github_api) {
            WinHttpAddRequestHeaders(
                hRequest,
                L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
                -1L, WINHTTP_ADDREQ_FLAG_ADD);
        } else {
            WinHttpAddRequestHeaders(hRequest, L"Accept: */*\r\n", -1L, WINHTTP_ADDREQ_FLAG_ADD);
        }

        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD sz = sizeof(http_status_out);
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &http_status_out, &sz, WINHTTP_NO_HEADER_INDEX);

            int64_t total_len = 0;
            wchar_t cl_buf[64]{};
            DWORD cl_sz = sizeof(cl_buf);
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                                    WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
                try { total_len = std::stoll(cl_buf); } catch (...) {}
            }

            if (http_status_out == 200) {
                if (total_len > 0 && total_len < 200LL * 1024LL * 1024LL) {
                    body_out.reserve(static_cast<size_t>(total_len));
                }
                DWORD avail = 0;
                int64_t last_reported = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                    const size_t prev = body_out.size();
                    body_out.resize(prev + avail);
                    DWORD read = 0;
                    if (!WinHttpReadData(hRequest, body_out.data() + prev, avail, &read)) {
                        win_err_out = GetLastError();
                        body_out.resize(prev);
                        break;
                    }
                    body_out.resize(prev + read);
                    const int64_t rec = static_cast<int64_t>(body_out.size());
                    if (on_chunk && (rec - last_reported >= 32768 || (total_len > 0 && rec >= total_len))) {
                        last_reported = rec;
                        on_chunk(rec, total_len);
                    }
                }
                if (on_chunk) {
                    on_chunk(static_cast<int64_t>(body_out.size()), total_len);
                }
                ok = !body_out.empty();
            }
        } else {
            win_err_out = GetLastError();
        }
        WinHttpCloseHandle(hRequest);
    } else {
        win_err_out = GetLastError();
    }

    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool HttpGetRedirectLocation(const std::wstring& full_url,
                             std::wstring& location_out,
                             DWORD& http_status_out,
                             DWORD& win_err_out) {
    location_out.clear();
    http_status_out = 0;
    win_err_out = 0;

    const auto parsed = CrackUrl(full_url);
    if (!parsed.valid) {
        win_err_out = ERROR_WINHTTP_INVALID_URL;
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"BrowseBai-Updater/1.6", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        hSession = WinHttpOpen(L"BrowseBai-Updater/1.6", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) {
        win_err_out = GetLastError();
        return false;
    }

    WinHttpSetTimeouts(hSession, 8000, 8000, 12000, 15000);

    HINTERNET hConnect = WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0);
    if (!hConnect) {
        win_err_out = GetLastError();
        WinHttpCloseHandle(hSession);
        return false;
    }

    const DWORD flags = parsed.is_https ? WINHTTP_FLAG_SECURE : 0;
    bool ok = false;
    for (const wchar_t* verb : {L"HEAD", L"GET"}) {
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, verb, parsed.path_and_query.c_str(), nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hRequest) {
            win_err_out = GetLastError();
            continue;
        }
        DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &no_redirect, sizeof(no_redirect));

        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD sz = sizeof(http_status_out);
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &http_status_out, &sz, WINHTTP_NO_HEADER_INDEX);
            if (http_status_out >= 300 && http_status_out < 400) {
                DWORD loc_bytes = 0;
                WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                    WINHTTP_NO_OUTPUT_BUFFER, &loc_bytes, WINHTTP_NO_HEADER_INDEX);
                if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && loc_bytes >= sizeof(wchar_t)) {
                    std::wstring buf(loc_bytes / sizeof(wchar_t), L'\0');
                    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                            buf.data(), &loc_bytes, WINHTTP_NO_HEADER_INDEX)) {
                        while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
                        location_out = std::move(buf);
                        ok = !location_out.empty();
                    }
                }
            }
        } else {
            win_err_out = GetLastError();
        }
        WinHttpCloseHandle(hRequest);
        if (ok) break;
    }

    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool IsDirectoryWritable(const std::filesystem::path& dir) {
    const auto probe = dir / (L".bb_write_test_" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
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

std::wstring ConsumeLastUpdateErrorLog() {
    const auto log_path = GetAppDataDir() / L"update_stage" / L"update.log";
    std::error_code ec;
    if (!std::filesystem::exists(log_path, ec)) return {};
    std::string raw;
    {
        std::ifstream in(log_path, std::ios::binary);
        if (in.is_open()) {
            raw.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    std::filesystem::remove(log_path, ec);
    const std::string summary = FormatUpdateErrorSummary(raw);
    return summary.empty() ? std::wstring{} : Utf8ToWide(summary);
}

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
    const std::string owner_u8 = WideToUtf8(kGitHubOwner);
    const std::string repo_u8 = WideToUtf8(kGitHubRepo);

    // 1. Primary path: GitHub releases/latest redirect (zero REST API rate limit!)
    {
        const std::wstring web_latest =
            std::wstring(L"https://github.com/") + kGitHubOwner + L"/" + kGitHubRepo + L"/releases/latest";
        std::wstring location;
        DWORD r_status = 0, r_err = 0;
        if (HttpGetRedirectLocation(web_latest, location, r_status, r_err)) {
            const std::string tag = ExtractReleaseTagFromRedirectUrl(WideToUtf8(location));
            if (!tag.empty()) {
                res.checked = true;
                res.http_status = static_cast<int>(r_status);
                res.latest_tag = tag;
                res.zip_asset_name = "BrowseBai-" + tag + "-win64.zip";
                const std::string dl_base =
                    "https://github.com/" + owner_u8 + "/" + repo_u8 + "/releases/download/" + tag + "/";
                res.zip_download_url = dl_base + res.zip_asset_name;
                res.sums_download_url = dl_base + "SHA256SUMS.txt";
                res.update_available = IsNewerVersion(kAppVersionUtf8, res.latest_tag);
                if (res.update_available) {
                    res.message = L"Update available: " + Utf8ToWide(res.latest_tag) + L" (installed: v" + kAppVersion + L").";
                } else {
                    res.message = L"BrowseBai v" + std::wstring(kAppVersion) + L" is up to date (latest: " +
                                  Utf8ToWide(res.latest_tag) + L").";
                }
                return res;
            }
        }
    }

    // 2. Fallback path: GitHub REST API (handles pre-releases or custom asset names)
    const std::wstring base = std::wstring(L"https://api.github.com/repos/") + kGitHubOwner + L"/" + kGitHubRepo;
    std::string json;
    DWORD status = 0;
    DWORD win_err = 0;

    bool fetched = HttpGetUrl(base + L"/releases/latest", true, json, status, win_err);
    if (!fetched && status == 404) {
        fetched = HttpGetUrl(base + L"/releases?per_page=1", true, json, status, win_err);
    }

    res.http_status = static_cast<int>(status);
    if (!fetched) {
        if (status == 403 || status == 429) {
            res.message = L"GitHub API rate limit reached (HTTP " + std::to_wstring(status) + L"). Try again in a few minutes.";
        } else if (status == 404) {
            res.message = L"No published GitHub releases found yet (HTTP 404).";
        } else if (status != 0) {
            res.message = L"GitHub returned HTTP " + std::to_wstring(status) + L".";
        } else {
            res.message = L"Could not reach GitHub Releases (WinHTTP error " + std::to_wstring(win_err) + L").";
        }
        return res;
    }

    res.checked = true;
    const auto parsed = ParseGitHubReleaseJson(json);
    if (!parsed.valid) {
        res.message = L"No published release tag found on GitHub yet.";
        return res;
    }

    res.latest_tag = parsed.tag_name;
    res.zip_asset_name = parsed.zip_asset_name;
    res.zip_download_url = parsed.zip_download_url;
    res.sums_download_url = parsed.sums_download_url;
    res.update_available = IsNewerVersion(kAppVersionUtf8, res.latest_tag);

    if (res.update_available) {
        res.message = L"Update available: " + Utf8ToWide(res.latest_tag) + L" (installed: v" + kAppVersion + L").";
    } else {
        res.message = L"BrowseBai v" + std::wstring(kAppVersion) + L" is up to date (latest: " +
                      Utf8ToWide(res.latest_tag) + L").";
    }
    return res;
}

bool DownloadAndApplyUpdate(const UpdateCheckResult& info,
                            std::wstring& status_out,
                            const UpdateProgressCallback& on_progress) {
    auto report = [&](int pct, int64_t rec, int64_t tot, const std::wstring& stage, bool fin = false, bool ok = false) {
        if (on_progress) {
            on_progress({pct, rec, tot, stage, fin, ok});
        }
    };

    if (info.zip_download_url.empty() || info.sums_download_url.empty()) {
        status_out = L"Release " + Utf8ToWide(info.latest_tag) + L" is missing the win64 .zip or SHA256SUMS.txt asset.";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const std::wstring tag_w = Utf8ToWide(info.latest_tag);
    report(2, 0, 0, L"Fetching SHA256SUMS.txt for " + tag_w + L"...");

    DWORD status = 0, win_err = 0;
    std::string sums_text;
    if (!HttpGetUrl(Utf8ToWide(info.sums_download_url), false, sums_text, status, win_err)) {
        status_out = L"Failed to download SHA256SUMS.txt (HTTP " + std::to_wstring(status) +
                     L", err " + std::to_wstring(win_err) + L").";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto expected_hash = ParseSha256SumsForFile(sums_text, info.zip_asset_name);
    if (!expected_hash) {
        status_out = L"SHA256SUMS.txt does not contain an entry for " + Utf8ToWide(info.zip_asset_name) + L".";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    report(5, 0, 0, L"Downloading BrowseBai " + tag_w + L"...");

    std::string zip_bytes;
    auto chunk_cb = [&](int64_t rec, int64_t tot) {
        const int dl_pct = (tot > 0) ? (5 + (ComputeProgressPercent(rec, tot) * 85) / 100) : 45;
        std::wstring msg = L"Downloading BrowseBai " + tag_w + L"  (" + Utf8ToWide(FormatBytes(rec));
        if (tot > 0) {
            msg += L" / " + Utf8ToWide(FormatBytes(tot)) + L" - " + std::to_wstring(ComputeProgressPercent(rec, tot)) + L"%";
        }
        msg += L")";
        report(dl_pct, rec, tot, msg);
    };

    if (!HttpGetUrl(Utf8ToWide(info.zip_download_url), false, zip_bytes, status, win_err, chunk_cb)) {
        status_out = L"Failed to download update package (HTTP " + std::to_wstring(status) +
                     L", err " + std::to_wstring(win_err) + L").";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto stage_dir = GetAppDataDir() / L"update_stage";
    std::error_code ec;
    std::filesystem::create_directories(stage_dir, ec);
    const auto zip_path = stage_dir / Utf8ToWide(info.zip_asset_name);

    {
        std::ofstream out(zip_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            status_out = L"Failed to write downloaded update zip to staging folder.";
            report(0, 0, 0, status_out, true, false);
            return false;
        }
        out.write(zip_bytes.data(), static_cast<std::streamsize>(zip_bytes.size()));
    }

    report(93, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           L"Verifying SHA-256 checksum for " + tag_w + L"...");

    std::string actual_hash;
    if (!ComputeFileSha256Hex(zip_path, actual_hash) || actual_hash != *expected_hash) {
        std::filesystem::remove(zip_path, ec);
        status_out = L"SHA-256 verification failed! Update aborted for safety.";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto exe_dir = GetExeDir();
    wchar_t cur_exe_buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, cur_exe_buf, MAX_PATH);
    const std::filesystem::path exe_path = cur_exe_buf[0] ? std::filesystem::path(cur_exe_buf) : (exe_dir / L"BrowseBai.exe");
    const auto extract_dir = stage_dir / L"extracted";
    const auto log_path = stage_dir / L"update.log";
    const auto ps_path = stage_dir / L"apply_update.ps1";
    std::filesystem::remove(log_path, ec);

    {
        std::ofstream ps(ps_path, std::ios::binary | std::ios::trunc);
        if (!ps.is_open()) {
            status_out = L"Failed to create updater helper script.";
            report(0, 0, 0, status_out, true, false);
            return false;
        }
        // UTF-8 BOM ensures Windows PowerShell 5.1 parses Unicode user/folder paths accurately
        ps.write("\xEF\xBB\xBF", 3);
        ps << "$ErrorActionPreference = 'Stop'\n"
           << "$pidToWait = " << GetCurrentProcessId() << "\n"
           << "$zip = '" << EscapePsSingleQuote(WideToUtf8(zip_path.wstring())) << "'\n"
           << "$ext = '" << EscapePsSingleQuote(WideToUtf8(extract_dir.wstring())) << "'\n"
           << "$dst = '" << EscapePsSingleQuote(WideToUtf8(exe_dir.wstring())) << "'\n"
           << "$exe = '" << EscapePsSingleQuote(WideToUtf8(exe_path.wstring())) << "'\n"
           << "$log = '" << EscapePsSingleQuote(WideToUtf8(log_path.wstring())) << "'\n"
           << "$applied = $false\n"
           << "$lastErr = ''\n"
           << "try {\n"
           << "  try { Wait-Process -Id $pidToWait -Timeout 20 -ErrorAction SilentlyContinue } catch {}\n"
           << "  # Wait for any other BrowseBai.exe instances running from the same folder to exit\n"
           << "  $normDst = $dst.TrimEnd('\\').ToLowerInvariant()\n"
           << "  for ($w = 0; $w -lt 15; $w++) {\n"
           << "    $others = @(Get-Process -Name 'BrowseBai' -ErrorAction SilentlyContinue | Where-Object {\n"
           << "      try { $_.MainModule.FileName.ToLowerInvariant().StartsWith($normDst + '\\') } catch { $false }\n"
           << "    })\n"
           << "    if ($others.Count -eq 0) { break }\n"
           << "    Start-Sleep -Milliseconds 300\n"
           << "  }\n"
           << "  Start-Sleep -Milliseconds 700\n"
           << "  if (Test-Path -LiteralPath $ext) { Remove-Item -LiteralPath $ext -Recurse -Force -ErrorAction SilentlyContinue }\n"
           << "  New-Item -ItemType Directory -Path $ext -Force | Out-Null\n"
           << "  $extractedOk = $false\n"
           << "  for ($e = 0; $e -lt 6; $e++) {\n"
           << "    try {\n"
           << "      Add-Type -AssemblyName System.IO.Compression.FileSystem\n"
           << "      $arch = [System.IO.Compression.ZipFile]::OpenRead($zip)\n"
           << "      try {\n"
           << "        foreach ($entry in $arch.Entries) {\n"
           << "          if ([string]::IsNullOrEmpty($entry.Name)) { continue }\n"
           << "          $outPath = Join-Path -Path $ext -ChildPath $entry.FullName\n"
           << "          $outDir = Split-Path -Path $outPath -Parent\n"
           << "          if (-not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }\n"
           << "          [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $outPath, $true)\n"
           << "        }\n"
           << "      } finally { $arch.Dispose() }\n"
           << "      $extractedOk = $true\n"
           << "      break\n"
           << "    } catch {\n"
           << "      $lastErr = 'Extract failed: ' + $_.Exception.Message\n"
           << "      Start-Sleep -Milliseconds 350\n"
           << "    }\n"
           << "  }\n"
           << "  if (-not $extractedOk) {\n"
           << "    Expand-Archive -LiteralPath $zip -DestinationPath $ext -Force\n"
           << "  }\n"
           << "  # Locate payload directory (supports flat ZIP or single subfolder ZIP)\n"
           << "  $srcDir = $ext\n"
           << "  if (-not (Test-Path -LiteralPath (Join-Path $srcDir 'BrowseBai.exe'))) {\n"
           << "    $foundExe = Get-ChildItem -LiteralPath $ext -Filter 'BrowseBai.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1\n"
           << "    if ($foundExe) { $srcDir = $foundExe.DirectoryName }\n"
           << "  }\n"
           << "  $newExeSrc = Join-Path -Path $srcDir -ChildPath 'BrowseBai.exe'\n"
           << "  if (-not (Test-Path -LiteralPath $newExeSrc)) {\n"
           << "    throw 'Update archive is missing BrowseBai.exe'\n"
           << "  }\n"
           << "  for ($i = 0; $i -lt 25; $i++) {\n"
           << "    try {\n"
           << "      $items = Get-ChildItem -LiteralPath $srcDir -Force\n"
           << "      foreach ($it in $items) {\n"
           << "        $target = Join-Path -Path $dst -ChildPath $it.Name\n"
           << "        if (-not $it.PSIsContainer -and (Test-Path -LiteralPath $target)) {\n"
           << "          $bak = $target + '.old'\n"
           << "          if (Test-Path -LiteralPath $bak) { Remove-Item -LiteralPath $bak -Force -ErrorAction SilentlyContinue }\n"
           << "          try { Move-Item -LiteralPath $target -Destination $bak -Force -ErrorAction Stop } catch {}\n"
           << "        }\n"
           << "        if ($it.PSIsContainer) {\n"
           << "          Copy-Item -LiteralPath $it.FullName -Destination $dst -Recurse -Force -ErrorAction Stop\n"
           << "        } else {\n"
           << "          Copy-Item -LiteralPath $it.FullName -Destination $target -Force -ErrorAction Stop\n"
           << "        }\n"
           << "      }\n"
           << "      $expectedLen = (Get-Item -LiteralPath $newExeSrc).Length\n"
           << "      $actualLen = (Get-Item -LiteralPath $exe).Length\n"
           << "      if ($actualLen -ne $expectedLen) {\n"
           << "        throw 'BrowseBai.exe size mismatch after copy'\n"
           << "      }\n"
           << "      $applied = $true\n"
           << "      break\n"
           << "    } catch {\n"
           << "      $lastErr = $_.Exception.Message\n"
           << "      Start-Sleep -Milliseconds 400\n"
           << "    }\n"
           << "  }\n"
           << "} catch {\n"
           << "  $lastErr = $_.Exception.Message\n"
           << "}\n"
           << "if (-not $applied) {\n"
           << "  if ([string]::IsNullOrWhiteSpace($lastErr)) { $lastErr = 'Could not replace BrowseBai.exe (file locked or access denied).' }\n"
           << "  Set-Content -LiteralPath $log -Value $lastErr -Encoding UTF8 -ErrorAction SilentlyContinue\n"
           << "}\n"
           << "Remove-Item -LiteralPath $ext -Recurse -Force -ErrorAction SilentlyContinue\n"
           << "Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue\n"
           << "if ($applied) {\n"
           << "  Start-Process -FilePath $exe -WorkingDirectory $dst\n"
           << "} else {\n"
           << "  Start-Process -FilePath $exe -ArgumentList '--skip-auto-update' -WorkingDirectory $dst\n"
           << "}\n";
    }

    const std::wstring ps_args = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
                                 ps_path.wstring() + L"\"";
    const bool need_elevation = !IsDirectoryWritable(exe_dir);
    BOOL launched = FALSE;

    if (need_elevation) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = L"powershell.exe";
        sei.lpParameters = ps_args.c_str();
        sei.nShow = SW_HIDE;
        launched = ShellExecuteExW(&sei);
        if (launched && sei.hProcess) {
            CloseHandle(sei.hProcess);
        }
    } else {
        std::wstring cmd = L"powershell.exe " + ps_args;
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const DWORD breakaway_flags = CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS;
        launched = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, breakaway_flags, nullptr, nullptr, &si, &pi);
        if (!launched) {
            std::wstring cmd_retry = L"powershell.exe " + ps_args;
            launched = CreateProcessW(nullptr, cmd_retry.data(), nullptr, nullptr, FALSE,
                                      CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi);
        }
        if (launched) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    if (!launched) {
        status_out = need_elevation
            ? L"Update canceled or requires Administrator permission for this install folder."
            : L"Verified SHA-256, but failed to launch updater helper.";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    status_out = L"SHA-256 verified. Restarting to install " + tag_w + L"...";
    report(100, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           status_out, true, true);
    return true;
}

} // namespace browsebai
