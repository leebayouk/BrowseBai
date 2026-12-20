#include "tab_manager.hpp"
#include "bg_worker.hpp"
#include <psapi.h>
#include "core_logic.hpp"
#include "extension_store.hpp"

#include <WebView2EnvironmentOptions.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <fstream>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {


void CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty()) return;
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

std::wstring FindIdmExePath() {
    std::error_code ec;
    auto try_reg = [&](HKEY root, const wchar_t* subkey, const wchar_t* val_name) -> std::wstring {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS || !hk) return {};
        wchar_t buf[MAX_PATH]{};
        DWORD cb = sizeof(buf);
        DWORD type = 0;
        std::wstring out;
        if (RegQueryValueExW(hk, val_name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
            buf[MAX_PATH - 1] = L'\0';
            out = buf;
        }
        RegCloseKey(hk);
        if (!out.empty() && std::filesystem::exists(out, ec)) return out;
        return {};
    };
    if (auto p = try_reg(HKEY_CURRENT_USER, L"Software\\DownloadManager", L"ExePath"); !p.empty()) return p;
    if (auto p = try_reg(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Internet Download Manager", L"ExePath"); !p.empty()) return p;
    if (auto p = try_reg(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Internet Download Manager", L"ExePath"); !p.empty()) return p;
    static constexpr const wchar_t* kIdmPaths[] = {
        L"C:\\Program Files (x86)\\Internet Download Manager\\IDMan.exe",
        L"C:\\Program Files\\Internet Download Manager\\IDMan.exe",
    };
    for (const wchar_t* exe : kIdmPaths) {
        if (std::filesystem::exists(exe, ec)) return exe;
    }
    return {};
}

bool TryHandoffToExternalDownloader(const std::wstring& url) {
    if (!IsSafeExternalDownloaderUrl(WideToUtf8(url))) return false;
    const std::wstring exe = FindIdmExePath();
    if (exe.empty()) return false;
    std::wstring args = L"/d \"" + url + L"\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}



std::string MapWebErrorStatus(COREWEBVIEW2_WEB_ERROR_STATUS st) {
    switch (st) {
        case COREWEBVIEW2_WEB_ERROR_STATUS_HOST_NAME_NOT_RESOLVED: return "ERR_NAME_NOT_RESOLVED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT: return "ERR_CONNECTION_REFUSED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_RESET: return "ERR_CONNECTION_RESET";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED: return "ERR_CONNECTION_ABORTED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_DISCONNECTED: return "ERR_INTERNET_DISCONNECTED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT: return "ERR_TIMED_OUT";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED: return "ERR_CERT_DATE_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT: return "ERR_CERT_COMMON_NAME_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CLIENT_CERTIFICATE_CONTAINS_ERRORS: return "ERR_BAD_SSL_CLIENT_AUTH_CERT";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED: return "ERR_CERT_REVOKED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID: return "ERR_CERT_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE: return "ERR_ADDRESS_UNREACHABLE";
        case COREWEBVIEW2_WEB_ERROR_STATUS_ERROR_HTTP_INVALID_SERVER_RESPONSE: return "ERR_INVALID_HTTP_RESPONSE";
        case COREWEBVIEW2_WEB_ERROR_STATUS_REDIRECT_FAILED: return "ERR_TOO_MANY_REDIRECTS";
        case COREWEBVIEW2_WEB_ERROR_STATUS_VALID_AUTHENTICATION_CREDENTIALS_REQUIRED: return "HTTP_401_AUTH_REQUIRED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_VALID_PROXY_AUTHENTICATION_REQUIRED: return "HTTP_407_PROXY_AUTH_REQUIRED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_UNEXPECTED_ERROR: return "ERR_UNEXPECTED";
        default: return "ERR_CONNECTION_FAILED";
    }
}

std::string MapPermissionKind(COREWEBVIEW2_PERMISSION_KIND kind) {
    switch (kind) {
        case COREWEBVIEW2_PERMISSION_KIND_CAMERA: return "camera";
        case COREWEBVIEW2_PERMISSION_KIND_MICROPHONE: return "microphone";
        case COREWEBVIEW2_PERMISSION_KIND_GEOLOCATION: return "geolocation";
        case COREWEBVIEW2_PERMISSION_KIND_NOTIFICATIONS: return "notifications";
        case COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ: return "clipboard";
        default: return {};
    }
}

std::wstring InternalTitleForUrl(const std::wstring& url) {
    if (url == kSettingsUrlW) return L"Settings";
    if (url == kBookmarksUrlW) return L"Bookmarks";
    if (url == kHistoryUrlW) return L"History";
    if (url == kExtensionsUrlW) return L"Extensions";
    if (url == kDownloadsUrlW) return L"Downloads";
    if (url == kTasksUrlW) return L"Task Manager";
    return L"New Tab";
}

IWICImagingFactory* GetSharedWicFactory() {
    static thread_local ComPtr<IWICImagingFactory> s_wic;
    if (!s_wic) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s_wic));
    }
    return s_wic.Get();
}

bool DecodePngStreamToPbgra(IStream* stream, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    if (!stream) return false;

    IWICImagingFactory* wic = GetSharedWicFactory();
    if (!wic) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 512 || h > 512) return false;

    const auto scaled = ComputeScaledIconSize(w, h, 32);
    ComPtr<IWICBitmapSource> src_bmp = frame;
    if (scaled.width != w || scaled.height != h) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), scaled.width, scaled.height, WICBitmapInterpolationModeFant))) {
            src_bmp = scaler;
            w = scaled.width;
            h = scaled.height;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src_bmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = w * 4;
    out_bgra.resize(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out_bgra.size()), out_bgra.data()))) {
        out_bgra.clear();
        return false;
    }
    out_w = w;
    out_h = h;
    return true;
}

bool ReadStreamBytes(IStream* stream, std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    if (!stream) return false;
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    uint8_t chunk[4096];
    ULONG read = 0;
    constexpr size_t kMaxFaviconBytes = 512 * 1024;
    while (SUCCEEDED(stream->Read(chunk, sizeof(chunk), &read)) && read > 0) {
        if (out_bytes.size() + read > kMaxFaviconBytes) return false;
        out_bytes.insert(out_bytes.end(), chunk, chunk + read);
    }
    return !out_bytes.empty();
}

bool DecodePngBytesToPbgra(const std::vector<uint8_t>& bytes, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    if (bytes.empty()) return false;
    IWICImagingFactory* wic = GetSharedWicFactory();
    if (!wic) return false;
    ComPtr<IWICStream> wstream;
    if (FAILED(wic->CreateStream(&wstream)) || !wstream) return false;
    if (FAILED(wstream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size())))) {
        return false;
    }
    return DecodePngStreamToPbgra(wstream.Get(), out_w, out_h, out_bgra);
}

struct SharedWebViewEnvState {
    ComPtr<ICoreWebView2Environment> env;
    bool initializing = false;
    int retry_attempt = 0;
    UINT_PTR retry_timer_id = 0;
    std::vector<std::function<void(ICoreWebView2Environment*, HRESULT)>> waiters;
};

SharedWebViewEnvState& GetSharedWebViewEnv() {
    static SharedWebViewEnvState s_state;
    return s_state;
}

void StartSharedWebViewEnvAttempt();

void CALLBACK SharedEnvRetryTimerProc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    auto& sh = GetSharedWebViewEnv();
    if (sh.retry_timer_id == id) {
        sh.retry_timer_id = 0;
    }
    if (!sh.initializing || sh.env) return;
    StartSharedWebViewEnvAttempt();
}

void CompleteSharedWebViewEnvAttempt(HRESULT result, ICoreWebView2Environment* env) {
    auto& sh = GetSharedWebViewEnv();
    if (SUCCEEDED(result) && env) {
        sh.env = env;
        sh.initializing = false;
        sh.retry_attempt = 0;
        auto callbacks = std::move(sh.waiters);
        sh.waiters.clear();
        for (auto& cb : callbacks) {
            if (cb) cb(sh.env.Get(), S_OK);
        }
        return;
    }

    if (ShouldRetryWebViewEnvError(static_cast<uint32_t>(result), sh.retry_attempt, 4)) {
        const uint32_t delay_ms = ComputeWebViewEnvRetryDelayMs(sh.retry_attempt);
        ++sh.retry_attempt;
        if (sh.retry_timer_id != 0) {
            KillTimer(nullptr, sh.retry_timer_id);
            sh.retry_timer_id = 0;
        }
        sh.retry_timer_id = SetTimer(nullptr, 0, delay_ms, SharedEnvRetryTimerProc);
        if (sh.retry_timer_id != 0) {
            return;
        }
    }

    sh.initializing = false;
    sh.retry_attempt = 0;
    auto callbacks = std::move(sh.waiters);
    sh.waiters.clear();
    for (auto& cb : callbacks) {
        if (cb) cb(nullptr, result);
    }
}

void StartSharedWebViewEnvAttempt() {
    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(
        L"--disable-background-networking --disable-sync --disable-breakpad "
        L"--disable-component-update --disable-domain-reliability --metrics-recording-only "
        L"--no-first-run --disable-speech-api --disk-cache-size=104857600 --enable-smooth-scrolling --enable-features=BackForwardCache "
        L"--disable-features=msEdgeSidebarV2,msEdgeCollections,msEdgeShoppingAssistant,msEdgeReadAloud,msEdgeDiscover,Translate,OptimizationHints,AutofillServerCommunication,InterestFeedContentSuggestions,MediaEngagementBypassAutoplayPolicies");

    ComPtr<ICoreWebView2EnvironmentOptions2> options2;
    if (SUCCEEDED(options.As(&options2)) && options2) {
        options2->put_ExclusiveUserDataFolderAccess(TRUE);
    }
    ComPtr<ICoreWebView2EnvironmentOptions3> options3;
    if (SUCCEEDED(options.As(&options3)) && options3) {
        options3->put_IsCustomCrashReportingEnabled(TRUE);
    }
    ComPtr<ICoreWebView2EnvironmentOptions6> options6;
    if (SUCCEEDED(options.As(&options6)) && options6) {
        options6->put_AreBrowserExtensionsEnabled(TRUE);
    }

    const auto profile_dir = GetAppDataDir() / L"Profile";
    const HRESULT create_hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        profile_dir.c_str(),
        options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                CompleteSharedWebViewEnvAttempt(result, env);
                return S_OK;
            }).Get());
    if (FAILED(create_hr)) {
        CompleteSharedWebViewEnvAttempt(create_hr, nullptr);
    }
}

} // namespace

TabManager::TabManager(HWND parent_hwnd, AppConfig& config)
    : m_hwnd(parent_hwnd),
      m_config(config),
      m_alive(std::make_shared<std::atomic<bool>>(true)) {}

TabManager::~TabManager() {
    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }
    DestroyPooledFlyout();
    EvictStalePooledController(true);
    for (auto& dl : m_downloads) {
        if (dl) UnregisterDownloadTokens(*dl);
    }
    for (auto& p : m_permQueue) {
        if (p.args) p.args->put_State(COREWEBVIEW2_PERMISSION_STATE_DEFAULT);
        if (p.deferral) p.deferral->Complete();
    }
    m_permQueue.clear();
    m_downloads.clear();
    for (auto& tab : m_tabs) {
        if (tab) {
            UnregisterTabTokens(*tab);
            if (tab->controller) {
                tab->controller->Close();
            }
        }
    }
    m_tabs.clear();
    m_env.Reset();

    // Give WebView2's browser process up to 1.5s to flush Preferences & installed extensions to disk
    // before wWinMain closes the Job Object handle.
    if (m_browserPid != 0) {
        HANDLE hBrowser = OpenProcess(SYNCHRONIZE, FALSE, m_browserPid);
        if (hBrowser) {
            WaitForSingleObject(hBrowser, 1500);
            CloseHandle(hBrowser);
        }
    }
}

void TabManager::UnregisterDownloadTokens(DownloadItem& item) {
    if (item.op) {
        if (item.bytes_token.value) item.op->remove_BytesReceivedChanged(item.bytes_token);
        if (item.state_token.value) item.op->remove_StateChanged(item.state_token);
    }
    item.bytes_token = {};
    item.state_token = {};
}

void TabManager::UnregisterTabTokens(BrowserTab& tab) {
    if (tab.controller) {
        if (tab.tokens.accel.value) tab.controller->remove_AcceleratorKeyPressed(tab.tokens.accel);
        if (tab.tokens.zoom.value) tab.controller->remove_ZoomFactorChanged(tab.tokens.zoom);
    }
    if (tab.webview) {
        if (tab.tokens.web_msg.value) tab.webview->remove_WebMessageReceived(tab.tokens.web_msg);
        if (tab.tokens.fullscreen.value) tab.webview->remove_ContainsFullScreenElementChanged(tab.tokens.fullscreen);
        if (tab.tokens.nav_start.value) tab.webview->remove_NavigationStarting(tab.tokens.nav_start);
        if (tab.tokens.nav_done.value) tab.webview->remove_NavigationCompleted(tab.tokens.nav_done);
        if (tab.tokens.source_changed.value) tab.webview->remove_SourceChanged(tab.tokens.source_changed);
        if (tab.tokens.history_changed.value) tab.webview->remove_HistoryChanged(tab.tokens.history_changed);
        if (tab.tokens.title.value) tab.webview->remove_DocumentTitleChanged(tab.tokens.title);
        if (tab.tokens.new_win.value) tab.webview->remove_NewWindowRequested(tab.tokens.new_win);
        if (tab.tokens.win_close.value) tab.webview->remove_WindowCloseRequested(tab.tokens.win_close);
        if (tab.tokens.proc_failed.value) tab.webview->remove_ProcessFailed(tab.tokens.proc_failed);
        if (tab.tokens.permission.value) tab.webview->remove_PermissionRequested(tab.tokens.permission);
        if (tab.tokens.web_res.value) tab.webview->remove_WebResourceRequested(tab.tokens.web_res);
        ComPtr<ICoreWebView2_11> wv11;
        if (SUCCEEDED(tab.webview.As(&wv11)) && wv11) {
            if (tab.tokens.ctx_menu.value) wv11->remove_ContextMenuRequested(tab.tokens.ctx_menu);
        }

        ComPtr<ICoreWebView2_8> wv8;
        if (SUCCEEDED(tab.webview.As(&wv8)) && wv8) {
            if (tab.tokens.audio.value) wv8->remove_IsDocumentPlayingAudioChanged(tab.tokens.audio);
            if (tab.tokens.muted.value) wv8->remove_IsMutedChanged(tab.tokens.muted);
        }
        ComPtr<ICoreWebView2_4> wv4;
        if (SUCCEEDED(tab.webview.As(&wv4)) && wv4) {
            if (tab.tokens.download.value) wv4->remove_DownloadStarting(tab.tokens.download);
        }
        ComPtr<ICoreWebView2_9> wv9;
        if (SUCCEEDED(tab.webview.As(&wv9)) && wv9) {
            if (tab.tokens.dl_dialog.value) wv9->remove_IsDefaultDownloadDialogOpenChanged(tab.tokens.dl_dialog);
        }
        ComPtr<ICoreWebView2_15> wv15;
        if (SUCCEEDED(tab.webview.As(&wv15)) && wv15) {
            if (tab.tokens.favicon.value) wv15->remove_FaviconChanged(tab.tokens.favicon);
        }
        ComPtr<ICoreWebView2_12> wv12;
        if (SUCCEEDED(tab.webview.As(&wv12)) && wv12) {
            if (tab.tokens.status_bar.value) wv12->remove_StatusBarTextChanged(tab.tokens.status_bar);
        }
    }
    tab.tokens = {};
}

void TabManager::Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                            std::function<void(bool is_fullscreen)> on_fullscreen_changed,
                            std::function<bool(UINT vk, bool ctrl, bool shift)> on_accelerator,
                            std::function<void(const std::string& action, const std::string& value)> on_internal_action,
                            std::function<UiPageSnapshot()> snapshot_provider,
                            std::function<void()> on_profile_ready,
                            std::function<void(const std::wstring& status_url)> on_hover_url,
                            std::function<void(int tab_id)> on_tab_closed,
                            std::function<void()> on_config_dirty,
                            std::function<void(const std::string& ext_id, ExtensionStoreKind store)> on_crx_download,
                            const std::wstring& startup_url,
                            bool initial_private,
                            std::unique_ptr<BrowserTab> adopted_tab,
                            std::function<void(int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra)> on_favicon_ready) {
    m_startupUrl = startup_url;
    m_onCrxDownload = std::move(on_crx_download);
    m_onFaviconReady = std::move(on_favicon_ready);
    m_onStateChanged = std::move(on_state_changed);
    m_onFullscreenChanged = std::move(on_fullscreen_changed);
    m_onAccelerator = std::move(on_accelerator);
    m_onInternalAction = std::move(on_internal_action);
    m_snapshotProvider = std::move(snapshot_provider);
    m_onProfileReady = std::move(on_profile_ready);
    m_onHoverUrl = std::move(on_hover_url);
    m_onTabClosed = std::move(on_tab_closed);
    m_onConfigDirty = std::move(on_config_dirty);

    // Restore persistent download history
    for (const auto& sd : m_config.saved_downloads) {
        auto item = std::make_unique<DownloadItem>();
        item->id = m_nextDownloadId++;
        item->filename = sd.filename;
        item->url = sd.url;
        item->save_path = sd.save_path;
        item->bytes_received = sd.total_bytes;
        item->total_bytes = sd.total_bytes;
        item->status = DownloadStatus::Completed;
        m_downloads.push_back(std::move(item));
    }

    // Cold-launch optimization: if opening the default start page, render natively in Direct2D
    // and defer WebView2 environment creation until the user navigates to a real web or HTML internal page.
    if (adopted_tab) {
        if (auto& shared = GetSharedWebViewEnv(); shared.env) {
            m_env = shared.env;
            m_envReady = true;
        }
        AdoptTab(std::move(adopted_tab));
        if (!m_envReady) EnsureEnvironmentInitialized();
    } else if (!m_startupUrl.empty()) {
        CreateTab(m_startupUrl, true, initial_private);
        EnsureEnvironmentInitialized();
    } else if (initial_private) {
        CreateTab(m_config.home_url, true, true);
        EnsureEnvironmentInitialized();
    } else if (m_config.restore_session && !m_config.session_tabs.empty()) {
        for (size_t i = 0; i < m_config.session_tabs.size(); ++i) {
            const auto rec = ParseSessionTabRecord(WideToUtf8(m_config.session_tabs[i]));
            if (rec.url.empty()) continue;
            const bool is_last = (i + 1 == m_config.session_tabs.size());
            const int idx = CreateTab(Utf8ToWide(rec.url), is_last, false, !is_last);
            if (idx >= 0 && idx < static_cast<int>(m_tabs.size()) && m_tabs[static_cast<size_t>(idx)]) {
                auto& t = m_tabs[static_cast<size_t>(idx)];
                t->is_pinned = rec.pinned;
                if (!rec.group_name.empty()) {
                    t->group_name = Utf8ToWide(rec.group_name);
                    t->group_color = rec.group_color_rgb ? rec.group_color_rgb : 0x38BDF8u;
                    if (rec.group_collapsed) {
                        m_collapsedGroups.insert(t->group_name);
                    }
                }
            }
        }
        if (m_tabs.empty()) {
            CreateTab(m_config.home_url, true, false);
        }
        EnsureEnvironmentInitialized();
    } else {
        CreateTab(m_config.home_url, true, false);
    }
}

void TabManager::ReleaseSharedEnvironment() {
    auto& shared = GetSharedWebViewEnv();
    if (shared.retry_timer_id != 0) {
        KillTimer(nullptr, shared.retry_timer_id);
        shared.retry_timer_id = 0;
    }
    shared.retry_attempt = 0;
    shared.waiters.clear();
    shared.initializing = false;
    shared.env.Reset();
}

void TabManager::EnsureEnvironmentInitialized() {
    if (m_envReady || m_envInitializing) return;

    auto on_ready = [this, alive = m_alive](ICoreWebView2Environment* env, HRESULT hr) {
        if (!alive->load(std::memory_order_acquire)) return;
        m_envInitializing = false;
        if (!env) {
            const bool is_lock_err = ShouldRetryWebViewEnvError(static_cast<uint32_t>(hr), 0, 1);
            MessageBoxW(m_hwnd,
                        is_lock_err
                            ? L"BrowseBai's profile folder is currently in use by another process. Close any other BrowseBai instance and try again."
                            : L"Microsoft Edge WebView2 Runtime was not found. Please install the Evergreen WebView2 Runtime.",
                        L"BrowseBai", MB_ICONERROR | MB_OK);
            return;
        }
        m_env = env;
        m_envReady = true;

        for (auto& tab : m_tabs) {
            if (tab && !tab->controller && !tab->is_suspended && !tab->is_native_start) {
                AttachWebViewToTab(tab->id);
            }
        }
        if (m_pendingExtPopup.active) {
            auto p = std::move(m_pendingExtPopup);
            m_pendingExtPopup = {};
            if (!p.flyout_kind.empty()) {
                OpenToolbarFlyout(p.hInst, p.anchor_x, p.anchor_y, p.flyout_kind, p.dpi_scale);
            } else {
                OpenExtensionPopup(p.hInst, p.anchor_x, p.anchor_y, p.ext_id, p.ext_name, p.ext_enabled, p.url, p.dpi_scale);
            }
        }
    };

    auto& shared = GetSharedWebViewEnv();
    if (shared.env) {
        on_ready(shared.env.Get(), S_OK);
        return;
    }

    m_envInitializing = true;
    shared.waiters.push_back(std::move(on_ready));
    if (shared.initializing) return;
    shared.initializing = true;
    shared.retry_attempt = 0;
    StartSharedWebViewEnvAttempt();
}

bool TabManager::IsActiveTabNativeStart() const {
    const auto* tab = ActiveTab();
    return tab && tab->is_native_start;
}

int TabManager::CreateTab(const std::wstring& initial_url, bool activate, bool is_private, bool lazy) {
    auto tab = std::make_unique<BrowserTab>();
    tab->id = m_nextTabId++;
    tab->is_private = is_private;
    tab->url = initial_url.empty() ? m_config.home_url : initial_url;
    if (IsInternalPageUrl(WideToUtf8(tab->url))) {
        tab->is_internal_page = true;
        tab->is_native_start = (!is_private && tab->url == kNewTabUrlW);
        tab->title = is_private ? L"InPrivate" : InternalTitleForUrl(tab->url);
    } else if (is_private) {
        tab->title = L"InPrivate";
    } else if (lazy) {
        tab->cached_page_host = ExtractHost(WideToUtf8(tab->url));
        tab->title = tab->cached_page_host.empty() ? tab->url : Utf8ToWide(tab->cached_page_host);
    }
    if (!tab->is_internal_page && !tab->is_native_start && !tab->url.empty()) {
        if (tab->cached_page_host.empty()) {
            tab->cached_page_host = ExtractHost(WideToUtf8(tab->url));
        }
        if (!tab->cached_page_host.empty()) {
            if (m_onFaviconReady) {
                const int tid_fav = tab->id;
                std::string host_fav = tab->cached_page_host;
                auto alive = m_alive;
                auto cb = m_onFaviconReady;
                GlobalBgWorker().Enqueue([alive, tid_fav, host_fav = std::move(host_fav), cb = std::move(cb)]() {
                    if (!alive->load(std::memory_order_acquire)) return;
                    uint32_t fw = 0, fh = 0;
                    std::vector<uint8_t> fpx;
                    if (LoadCachedFaviconPbgra(host_fav, fw, fh, fpx) && alive->load(std::memory_order_acquire)) {
                        cb(tid_fav, fw, fh, std::move(fpx));
                    }
                });
            } else {
                uint32_t fw = 0, fh = 0;
                std::vector<uint8_t> fpx;
                if (LoadCachedFaviconPbgra(tab->cached_page_host, fw, fh, fpx)) {
                    tab->favicon.width = fw;
                    tab->favicon.height = fh;
                    tab->favicon.bgra = std::move(fpx);
                    tab->favicon.generation = ++m_faviconGen;
                }
            }
        }
    }
    tab->is_suspended = (lazy && !activate && !tab->is_native_start);
    tab->last_active_ms = GetTickCount64();
    const bool needs_webview = !tab->is_native_start && !(lazy && !activate);
    const int tab_id = tab->id;
    m_tabs.push_back(std::move(tab));
    const int idx = static_cast<int>(m_tabs.size()) - 1;

    if (activate) {
        ActivateTab(idx);
    }
    if (needs_webview) {
        EnsureEnvironmentInitialized();
        if (m_envReady) {
            AttachWebViewToTab(tab_id);
        }
    }
    NotifyChanged(true);
    return idx;
}

int TabManager::OpenOrFocusInternalTab(const std::wstring& internal_url) {
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->url == internal_url && !m_tabs[i]->is_private) {
            ActivateTab(i);
            PushSnapshotToInternalTabs();
            return i;
        }
    }
    return CreateTab(internal_url, true, false);
}

void TabManager::CloseTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const bool was_fs = m_tabs[index]->contains_fullscreen;
    const int closed_id = m_tabs[index]->id;
    const int parent_id = m_tabs[index]->parent_tab_id;
    if (closed_id == m_splitTabId) m_splitTabId = -1;
    if (!m_tabs[index]->is_private && IsRestorableTabUrl(WideToUtf8(m_tabs[index]->url))) {
        m_closedTabs.push_back(m_tabs[index]->url);
        if (m_closedTabs.size() > 30) {
            m_closedTabs.erase(m_closedTabs.begin());
        }
    }
    RecycleOrCloseController(*m_tabs[index]);
    std::erase(m_mruTabIds, closed_id);
    m_tabs.erase(m_tabs.begin() + index);
    if (m_onTabClosed) m_onTabClosed(closed_id);
    if (was_fs && m_onFullscreenChanged) {
        m_onFullscreenChanged(false);
    }
    if (m_tabs.empty()) {
        m_activeIndex = -1;
        CreateTab(m_config.home_url, true, false);
        return;
    }
    int parent_idx_after = -1;
    if (parent_id >= 0) {
        for (int pi = 0; pi < static_cast<int>(m_tabs.size()); ++pi) {
            if (m_tabs[static_cast<size_t>(pi)] && m_tabs[static_cast<size_t>(pi)]->id == parent_id) {
                parent_idx_after = pi;
                break;
            }
        }
    }
    m_activeIndex = ComputeActiveIndexAfterCloseWithParent(m_activeIndex, index, parent_idx_after, static_cast<int>(m_tabs.size()));
    ActivateTab(m_activeIndex);
}

bool TabManager::ReopenClosedTab() {
    if (m_closedTabs.empty()) return false;
    std::wstring url = std::move(m_closedTabs.back());
    m_closedTabs.pop_back();
    CreateTab(url, true, false);
    return true;
}

void TabManager::MoveTab(int from_index, int to_index, bool notify) {
    const int n = static_cast<int>(m_tabs.size());
    if (from_index < 0 || from_index >= n || to_index < 0 || to_index >= n || from_index == to_index) {
        return;
    }
    const int active_id = (m_activeIndex >= 0 && m_activeIndex < n) ? m_tabs[m_activeIndex]->id : -1;
    auto moved = std::move(m_tabs[from_index]);
    m_tabs.erase(m_tabs.begin() + from_index);
    m_tabs.insert(m_tabs.begin() + to_index, std::move(moved));
    if (active_id != -1) {
        for (int i = 0; i < n; ++i) {
            if (m_tabs[i]->id == active_id) {
                m_activeIndex = i;
                break;
            }
        }
    }
    if (notify) NotifyChanged(false);
}

bool TabManager::CycleMruTab(bool reverse) {
    if (m_tabs.size() <= 1) return false;
    std::vector<int> valid_mru;
    valid_mru.reserve(m_tabs.size());
    for (int id : m_mruTabIds) {
        if (FindTabById(id)) valid_mru.push_back(id);
    }
    for (const auto& t : m_tabs) {
        if (std::find(valid_mru.begin(), valid_mru.end(), t->id) == valid_mru.end()) {
            valid_mru.push_back(t->id);
        }
    }
    m_mruTabIds = valid_mru;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    const int target_id = ComputeNextMruTabId(m_mruTabIds, active_id, reverse);
    if (target_id == active_id) return false;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->id == target_id) {
            ActivateTab(i);
            return true;
        }
    }
    return false;
}

void TabManager::ActivateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_activeIndex = index;
    const int active_tab_id = m_tabs[m_activeIndex]->id;
    std::erase(m_mruTabIds, active_tab_id);
    m_mruTabIds.insert(m_mruTabIds.begin(), active_tab_id);
    const uint64_t now = GetTickCount64();

    if (!m_tabs[m_activeIndex]->group_name.empty()) {
        m_collapsedGroups.erase(m_tabs[m_activeIndex]->group_name);
    }
    if (m_tabs[m_activeIndex]->id == m_splitTabId) {
        m_splitTabId = -1;
    }

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        const bool active = (i == m_activeIndex);
        const bool is_split = (m_splitTabId != -1 && tab->id == m_splitTabId);
        if (active || is_split) {
            tab->last_active_ms = now;
            if (tab->is_suspended || tab->is_discarded) {
                tab->is_suspended = false;
                tab->is_discarded = false;
                if (tab->webview) {
                    ComPtr<ICoreWebView2_3> wv3;
                    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
                        wv3->Resume();
                    }
                } else if (!tab->is_native_start) {
                    EnsureEnvironmentInitialized();
                    if (m_envReady) {
                        AttachWebViewToTab(tab->id);
                    }
                }
            }
            if (tab->favicon_pending && tab->webview && !tab->is_internal_page) {
                tab->favicon_pending = false;
                FetchFaviconForTab(tab->id);
            }
            if (tab->webview) {
                ComPtr<ICoreWebView2_19> wv19;
                if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                    wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
                }
            }
        } else if (tab->webview && !tab->is_suspended && !IsTabProtectedFromSleep(tab.get())) {
            // Instant RAM Guard: immediately drop background tabs to LOW memory target
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
            }
        }
    }
    LayoutVisibleControllers();
    if (auto* act = ActiveTab(); act && act->controller && !act->is_native_start && !act->is_internal_page) {
        act->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
    if (m_onHoverUrl) m_onHoverUrl(L"");
    if (m_onFullscreenChanged) {
        const auto* active = ActiveTab();
        m_onFullscreenChanged(active && active->contains_fullscreen);
    }
    NotifyChanged(true);
}

void TabManager::ApplyProfileSettingsToTab(ICoreWebView2* webview) {
    if (!webview) return;
    ComPtr<ICoreWebView2_13> wv13;
    if (FAILED(webview->QueryInterface(IID_PPV_ARGS(&wv13))) || !wv13) return;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(wv13->get_Profile(&profile)) || !profile) return;

    profile->put_PreferredColorScheme(
        m_config.prefer_dark_web ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK
                                 : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_AUTO);

    ComPtr<ICoreWebView2Profile3> profile3;
    if (SUCCEEDED(profile.As(&profile3)) && profile3) {
        COREWEBVIEW2_TRACKING_PREVENTION_LEVEL lvl = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BALANCED;
        switch (NormalizeTrackingLevel(m_config.tracking_prevention_level)) {
            case 0: lvl = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_NONE; break;
            case 1: lvl = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BASIC; break;
            case 2: lvl = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_BALANCED; break;
            case 3: lvl = COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_STRICT; break;
        }
        profile3->put_PreferredTrackingPreventionLevel(lvl);
    }
}

void TabManager::ApplyProfilePreferences() {
    for (auto& tab : m_tabs) {
        if (tab && tab->webview) {
            ApplyProfileSettingsToTab(tab->webview.Get());
        }
    }
}

void TabManager::FetchFaviconForTab(int tab_id) {
    BrowserTab* tab = FindTabById(tab_id);
    if (!tab || !tab->webview || tab->is_internal_page) return;
    const BrowserTab* act = ActiveTab();
    if (act && act->id != tab->id && tab->id != m_splitTabId) {
        tab->favicon_pending = true;
        return;
    }
    tab->favicon_pending = false;
    ComPtr<ICoreWebView2_15> wv15;
    if (FAILED(tab->webview.As(&wv15)) || !wv15) return;

    auto alive = m_alive;
    wv15->GetFavicon(
        COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
        Callback<ICoreWebView2GetFaviconCompletedHandler>(
            [this, alive, tab_id](HRESULT err, IStream* stream) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(err) || !stream) return S_OK;
                if (m_onFaviconReady) {
                    std::vector<uint8_t> png_bytes;
                    if (!ReadStreamBytes(stream, png_bytes)) return S_OK;
                    auto cb = m_onFaviconReady;
                    GlobalBgWorker().Enqueue([alive, tab_id, bytes = std::move(png_bytes), cb = std::move(cb)]() {
                        if (!alive->load(std::memory_order_acquire)) return;
                        uint32_t w = 0, h = 0;
                        std::vector<uint8_t> pixels;
                        if (DecodePngBytesToPbgra(bytes, w, h, pixels) && alive->load(std::memory_order_acquire)) {
                            cb(tab_id, w, h, std::move(pixels));
                        }
                    });
                } else {
                    BrowserTab* t = FindTabById(tab_id);
                    if (!t) return S_OK;
                    uint32_t w = 0, h = 0;
                    std::vector<uint8_t> pixels;
                    if (DecodePngStreamToPbgra(stream, w, h, pixels)) {
                        ApplyDecodedFavicon(tab_id, w, h, std::move(pixels));
                    }
                }
                return S_OK;
            }).Get());
}

void TabManager::PushSnapshotToInternalTabs(bool force) {
    if (!m_snapshotProvider) return;
    const bool flyout_live = (m_extPopupIsFlyout && !m_flyoutHidden && m_extPopupWebView != nullptr);
    bool has_internal = flyout_live;
    if (!has_internal) {
        for (const auto& tab : m_tabs) {
            if (tab && tab->webview && tab->is_internal_page) {
                has_internal = true;
                break;
            }
        }
    }
    if (!has_internal) return;

    const uint64_t now = GetTickCount64();
    if (ShouldThrottleSnapshotPush(now, m_lastSnapshotPushMs, force)) {
        return;
    }
    m_lastSnapshotPushMs = now;

    const std::wstring script = L"if(window.__bbUpdate){window.__bbUpdate(" +
                                Utf8ToWide(SerializeSnapshotJson(m_snapshotProvider())) + L");}";
    for (auto& tab : m_tabs) {
        if (tab && tab->webview && tab->is_internal_page) {
            tab->webview->ExecuteScript(script.c_str(), nullptr);
        }
    }
    if (flyout_live) {
        m_extPopupWebView->ExecuteScript(script.c_str(), nullptr);
    }
}

void TabManager::NavigateTabToCurrentUrl(BrowserTab* tab) {
    if (!tab || !tab->webview) return;
    const std::string url_utf8 = WideToUtf8(tab->url);
    if (IsInternalPageUrl(url_utf8)) {
        tab->is_internal_page = true;
        tab->favicon = {};
        UiPageSnapshot snap = m_snapshotProvider ? m_snapshotProvider() : UiPageSnapshot{};
        tab->title = tab->is_private ? L"InPrivate" : InternalTitleForUrl(tab->url);
        tab->webview->NavigateToString(Utf8ToWide(BuildInternalPageHtml(url_utf8, snap)).c_str());
    } else {
        tab->is_internal_page = false;
        if (ShouldDeferExtensionNavigation(url_utf8, IsExtensionsWaking())) {
            const int tid = tab->id;
            auto alive = m_alive;
            WhenExtensionsReady([this, alive, tid]() {
                if (!alive->load(std::memory_order_acquire)) return;
                if (BrowserTab* t = FindTabById(tid); t && t->webview && !t->url.empty()) {
                    t->webview->Navigate(t->url.c_str());
                }
            });
            return;
        }
        tab->webview->Navigate(tab->url.c_str());
    }
}

void TabManager::ApplyAdShieldFilters(BrowserTab& tab, bool enable) {
    if (!tab.webview) return;
    static constexpr COREWEBVIEW2_WEB_RESOURCE_CONTEXT kAdContexts[] = {
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_XML_HTTP_REQUEST,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FETCH,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_PING,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_OTHER,
    };
    ComPtr<ICoreWebView2_22> wv22;
    const bool has_wv22 = SUCCEEDED(tab.webview.As(&wv22)) && wv22;
    if (enable && !tab.ad_filter_attached) {
        for (auto ctx : kAdContexts) {
            if (has_wv22) {
                wv22->AddWebResourceRequestedFilterWithRequestSourceKinds(
                    L"*", ctx, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT);
            } else {
                tab.webview->AddWebResourceRequestedFilter(L"*", ctx);
            }
        }
        tab.ad_filter_attached = true;
    } else if (!enable && tab.ad_filter_attached) {
        for (auto ctx : kAdContexts) {
            if (has_wv22) {
                wv22->RemoveWebResourceRequestedFilterWithRequestSourceKinds(
                    L"*", ctx, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT);
            } else {
                tab.webview->RemoveWebResourceRequestedFilter(L"*", ctx);
            }
        }
        tab.ad_filter_attached = false;
    }
}

void TabManager::SyncAdShieldFilters() {
    for (auto& tab : m_tabs) {
        if (tab && tab->webview) {
            SyncAdShieldForTab(*tab);
        }
    }
}

void TabManager::RecycleOrCloseController(BrowserTab& tab) {
    ApplyAdShieldFilters(tab, false);
    UnregisterTabTokens(tab);
    if (!tab.controller) {
        tab.webview.Reset();
        return;
    }
    const bool is_ultralight = (NormalizeMemoryMode(m_config.memory_mode) == "ultralight");
    if (ShouldRecycleClosedTabController(tab.is_private, m_pooledCtrl != nullptr, is_ultralight) && tab.webview) {
        tab.controller->put_IsVisible(FALSE);
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab.webview.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
        }
        tab.webview->Navigate(L"about:blank");
        m_pooledCtrl = std::move(tab.controller);
        m_pooledWebView = std::move(tab.webview);
        m_pooledAtMs = GetTickCount64();
    } else {
        tab.controller->Close();
        tab.controller.Reset();
        tab.webview.Reset();
    }
}

void TabManager::EvictStalePooledController(bool force) {
    if (!m_pooledCtrl) return;
    const uint64_t now = GetTickCount64();
    if (force || (m_pooledAtMs > 0 && now >= m_pooledAtMs && (now - m_pooledAtMs) >= 60000ULL)) {
        m_pooledCtrl->Close();
        m_pooledCtrl.Reset();
        m_pooledWebView.Reset();
        m_pooledAtMs = 0;
    }
}

void TabManager::AttachWebViewToTab(int tab_id) {
    if (!m_env) return;
    BrowserTab* tab_init = FindTabById(tab_id);
    if (!tab_init || tab_init->is_native_start) return;
    const bool is_private = tab_init->is_private;

    // Fast path: reuse warm pooled WebView2 controller (0ms startup overhead)
    if (!is_private && m_pooledCtrl && m_pooledWebView) {
        ComPtr<ICoreWebView2Controller> reused = std::move(m_pooledCtrl);
        m_pooledWebView.Reset();
        m_pooledAtMs = 0;
        ConfigureAttachedController(tab_id, reused.Get());
        return;
    }

    auto alive = m_alive;
    auto on_controller = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [this, alive, tab_id](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
            if (!alive->load(std::memory_order_acquire)) {
                if (controller) controller->Close();
                return S_OK;
            }
            if (FAILED(result) || !controller) return result;
            ConfigureAttachedController(tab_id, controller);
            return S_OK;
        });

    if (is_private) {
        ComPtr<ICoreWebView2Environment10> env10;
        if (SUCCEEDED(m_env.As(&env10)) && env10) {
            ComPtr<ICoreWebView2ControllerOptions> ctrl_opts;
            if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&ctrl_opts)) && ctrl_opts) {
                ctrl_opts->put_IsInPrivateModeEnabled(TRUE);
                env10->CreateCoreWebView2ControllerWithOptions(m_hwnd, ctrl_opts.Get(), on_controller.Get());
                return;
            }
        }
    }
    m_env->CreateCoreWebView2Controller(m_hwnd, on_controller.Get());
}

void TabManager::ConfigureAttachedController(int tab_id, ICoreWebView2Controller* controller, bool skip_initial_navigate) {
    if (!controller) return;
    BrowserTab* tab = FindTabById(tab_id);
    if (!tab || tab->is_native_start) {
        controller->Close();
        return;
    }
    auto alive = m_alive;

    tab->controller = controller;
    controller->get_CoreWebView2(&tab->webview);
    if (!tab->webview) return;
    if (m_browserPid == 0) {
        UINT32 bpid = 0;
        if (SUCCEEDED(tab->webview->get_BrowserProcessId(&bpid)) && bpid != 0) {
            m_browserPid = bpid;
        }
    }

            ApplyProfileSettingsToTab(tab->webview.Get());
    if (ActiveTab() == tab) {
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
        }
    }

            // Eliminate white flash while new pages initialize
            ComPtr<ICoreWebView2Controller2> ctrl2;
            if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                COREWEBVIEW2_COLOR dark_bg{255, 15, 23, 42};
                ctrl2->put_DefaultBackgroundColor(dark_bg);
            }
            LayoutVisibleControllers();
            {
                const std::string init_host = tab->is_internal_page ? std::string{} : ExtractHost(WideToUtf8(tab->url));
                tab->zoom_factor = tab->is_internal_page ? 1.0 : ResolveZoomForHost(init_host, m_config.default_zoom, m_config.zoom_by_host);
                m_applyingZoom = true;
                tab->suppress_zoom_until_ms = GetTickCount64() + 350;
                controller->put_ZoomFactor(tab->zoom_factor);
                m_applyingZoom = false;
            }

            controller->add_AcceleratorKeyPressed(
                Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                    [this, alive](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || !m_onAccelerator) return S_OK;
                        COREWEBVIEW2_KEY_EVENT_KIND kind{};
                        args->get_KeyEventKind(&kind);
                        if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
                            kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
                            UINT vk = 0;
                            args->get_VirtualKey(&vk);
                            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                            if (m_onAccelerator(vk, ctrl, shift)) {
                                args->put_Handled(TRUE);
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.accel);

            controller->add_ZoomFactorChanged(
                Callback<ICoreWebView2ZoomFactorChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2Controller* sender, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        if (BrowserTab* t = FindTabById(tab_id)) {
                            double z = 1.0;
                            if (SUCCEEDED(sender->get_ZoomFactor(&z))) {
                                const double rounded = ClampZoomFactor(std::round(z * 100.0) / 100.0);
                                const uint64_t now_ms = GetTickCount64();
                                const bool is_int = t->is_internal_page || t->is_native_start;
                                if (m_applyingZoom || !ShouldPersistZoomEvent(t->is_navigating, t->is_loading, is_int, now_ms, t->suppress_zoom_until_ms)) {
                                    // WebView2 resets ZoomFactor to 1.0 during reloads/navigations; immediately restore saved host zoom
                                    if (!m_applyingZoom && !is_int && (t->is_navigating || t->is_loading)) {
                                        const std::string host = ExtractHost(WideToUtf8(t->url));
                                        const double target_z = ResolveZoomForHost(host, m_config.default_zoom, m_config.zoom_by_host);
                                        if (std::abs(rounded - target_z) > 0.005) {
                                            t->zoom_factor = target_z;
                                            t->suppress_zoom_until_ms = now_ms + 350;
                                            m_applyingZoom = true;
                                            sender->put_ZoomFactor(target_z);
                                            m_applyingZoom = false;
                                            NotifyChanged(false);
                                            return S_OK;
                                        }
                                    }
                                    t->zoom_factor = rounded;
                                    NotifyChanged(false);
                                    return S_OK;
                                }
                                t->zoom_factor = rounded;
                                const std::string host = ExtractHost(WideToUtf8(t->url));
                                if (!host.empty()) {
                                    const double def_z = ClampDefaultZoom(m_config.default_zoom);
                                    if (std::abs(rounded - def_z) <= 0.005) {
                                        m_config.zoom_by_host.erase(host);
                                    } else {
                                        m_config.zoom_by_host[host] = rounded;
                                    }
                                    if (m_onConfigDirty) m_onConfigDirty();
                                }
                                NotifyChanged(false);
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.zoom);

            ComPtr<ICoreWebView2Settings> settings;
            if (SUCCEEDED(tab->webview->get_Settings(&settings)) && settings) {
                settings->put_AreDefaultContextMenusEnabled(TRUE);
                settings->put_IsStatusBarEnabled(FALSE);
                settings->put_AreDevToolsEnabled(TRUE);
                settings->put_IsWebMessageEnabled(TRUE);
            }

            // Native Network-Level Ad & Tracker Shield (WebResourceRequested)
            ApplyAdShieldFilters(*tab, m_config.ad_shield_enabled);
            tab->webview->add_WebResourceRequested(
                Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || !args || !m_env) return S_OK;
                        if (!m_config.ad_shield_enabled) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t || t->is_internal_page) return S_OK;

                        if (t->cached_page_host.empty() && !t->url.empty()) {
                            t->cached_page_host = ExtractHost(WideToUtf8(t->url));
                            t->last_stripped_url.clear();
                        }
                        const std::string& page_host = t->cached_page_host;
                        if (!page_host.empty() && m_config.shield_whitelist.contains(page_host)) {
                            return S_OK;
                        }

                        ComPtr<ICoreWebView2WebResourceRequest> req;
                        if (FAILED(args->get_Request(&req)) || !req) return S_OK;
                        LPWSTR uri_raw = nullptr;
                        if (FAILED(req->get_Uri(&uri_raw)) || !uri_raw) return S_OK;
                        const std::wstring_view wsv(uri_raw);
                        if (wsv.starts_with(L"data:") || wsv.starts_with(L"blob:") ||
                            wsv.starts_with(L"browsebai://") || wsv.starts_with(L"chrome-extension://")) {
                            CoTaskMemFree(uri_raw);
                            return S_OK;
                        }
                        const std::string req_url = WideToUtf8(uri_raw);
                        CoTaskMemFree(uri_raw);

                        const std::string req_host = ExtractHost(req_url);
                        if (req_host.empty()) return S_OK;
                        if (m_config.custom_ad_domains.empty() && !page_host.empty() && req_host == page_host) {
                            return S_OK;
                        }

                        if (IsBlockedAdOrTrackerHost(req_host, page_host) || IsCustomBlockedHost(req_host, page_host, m_config.custom_ad_domains)) {
                            ComPtr<ICoreWebView2WebResourceResponse> empty_resp;
                            if (SUCCEEDED(m_env->CreateWebResourceResponse(
                                    nullptr, 204, L"Blocked", L"Content-Type: text/plain", &empty_resp)) && empty_resp) {
                                args->put_Response(empty_resp.Get());
                                ++t->blocked_count;
                                const std::string& blk_host = req_host;
                                if (!blk_host.empty() && t->blocked_domains.size() < 20 &&
                                    std::find(t->blocked_domains.begin(), t->blocked_domains.end(), blk_host) == t->blocked_domains.end()) {
                                    t->blocked_domains.push_back(blk_host);
                                }
                                const uint64_t now = GetTickCount64();
                                if (!ShouldThrottleEvent(now, t->last_block_ui_ms, 200)) {
                                    t->last_block_ui_ms = now;
                                    if (ActiveTab() == t) NotifyChanged(false);
                                }
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.web_res);

            // Smarter Context Menu: Open link in InPrivate, Copy clean link, Search selection
            ComPtr<ICoreWebView2_11> wv11;
            if (SUCCEEDED(tab->webview.As(&wv11)) && wv11) {
                wv11->add_ContextMenuRequested(
                    Callback<ICoreWebView2ContextMenuRequestedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2ContextMenuRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !args || !m_env) return S_OK;
                            ComPtr<ICoreWebView2ContextMenuTarget> target;
                            ComPtr<ICoreWebView2ContextMenuItemCollection> items;
                            if (FAILED(args->get_ContextMenuTarget(&target)) || !target ||
                                FAILED(args->get_MenuItems(&items)) || !items) {
                                return S_OK;
                            }

                            std::wstring link_url;
                            BOOL has_link = FALSE;
                            target->get_HasLinkUri(&has_link);
                            if (has_link) {
                                LPWSTR link_raw = nullptr;
                                if (SUCCEEDED(target->get_LinkUri(&link_raw)) && link_raw) {
                                    link_url = link_raw;
                                    CoTaskMemFree(link_raw);
                                }
                            }

                            std::wstring sel_text;
                            BOOL has_sel = FALSE;
                            target->get_HasSelection(&has_sel);
                            if (has_sel) {
                                LPWSTR sel_raw = nullptr;
                                if (SUCCEEDED(target->get_SelectionText(&sel_raw)) && sel_raw) {
                                    sel_text = sel_raw;
                                    CoTaskMemFree(sel_raw);
                                }
                            }

                            if (m_onWebContextMenu) {
                                ComPtr<ICoreWebView2Deferral> deferral;
                                if (SUCCEEDED(args->GetDeferral(&deferral)) && deferral) {
                                    args->put_Handled(TRUE);

                                    std::vector<DarkContextMenuItem> menu_items;
                                    constexpr int kCmdOpenBgTab = -101;
                                    constexpr int kCmdOpenInPrivate = -102;
                                    constexpr int kCmdCopyClean = -103;
                                    constexpr int kCmdSearchBg = -104;

                                    if (!link_url.empty()) {
                                        DarkContextMenuItem bg;
                                        bg.id = kCmdOpenBgTab;
                                        bg.label = L"Open link in new tab";
                                        bg.shortcut = L"Bg";
                                        menu_items.push_back(std::move(bg));

                                        DarkContextMenuItem priv;
                                        priv.id = kCmdOpenInPrivate;
                                        priv.label = L"Open link in InPrivate tab";
                                        menu_items.push_back(std::move(priv));

                                        DarkContextMenuItem clean;
                                        clean.id = kCmdCopyClean;
                                        clean.label = L"Copy clean link (strip trackers)";
                                        menu_items.push_back(std::move(clean));
                                    }

                                    if (!sel_text.empty()) {
                                        DarkContextMenuItem srch;
                                        srch.id = kCmdSearchBg;
                                        srch.label = L"Search \"" +
                                            (sel_text.size() > 24 ? sel_text.substr(0, 24) + L"..." : sel_text) +
                                            L"\" in new tab";
                                        menu_items.push_back(std::move(srch));
                                    }

                                    auto collect_items = [&](auto&& self_collect,
                                                             ICoreWebView2ContextMenuItemCollection* col,
                                                             std::vector<DarkContextMenuItem>& out,
                                                             int depth) -> void {
                                        if (!col || depth > 3) return;
                                        UINT32 cnt = 0;
                                        if (FAILED(col->get_Count(&cnt))) return;
                                        for (UINT32 i = 0; i < cnt; ++i) {
                                            ComPtr<ICoreWebView2ContextMenuItem> it;
                                            if (FAILED(col->GetValueAtIndex(i, &it)) || !it) continue;
                                            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND kind{};
                                            it->get_Kind(&kind);
                                            if (kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SEPARATOR) {
                                                if (!out.empty() && !out.back().is_separator) {
                                                    DarkContextMenuItem sep;
                                                    sep.is_separator = true;
                                                    out.push_back(std::move(sep));
                                                }
                                                continue;
                                            }
                                            LPWSTR name_raw = nullptr;
                                            std::string name_u8;
                                            if (SUCCEEDED(it->get_Name(&name_raw)) && name_raw) {
                                                name_u8 = WideToUtf8(name_raw);
                                                CoTaskMemFree(name_raw);
                                            }
                                            if (!link_url.empty() && ShouldHideBuiltinContextMenuName(name_u8)) {
                                                continue;
                                            }
                                            LPWSTR lbl_raw = nullptr;
                                            std::wstring lbl_w;
                                            if (SUCCEEDED(it->get_Label(&lbl_raw)) && lbl_raw) {
                                                lbl_w = Utf8ToWide(CleanContextMenuLabel(WideToUtf8(lbl_raw)));
                                                CoTaskMemFree(lbl_raw);
                                            }
                                            if (lbl_w.empty()) continue;

                                            DarkContextMenuItem row;
                                            INT32 cmd_id = 0;
                                            it->get_CommandId(&cmd_id);
                                            row.id = static_cast<int>(cmd_id);
                                            row.label = std::move(lbl_w);

                                            BOOL enabled = TRUE;
                                            it->get_IsEnabled(&enabled);
                                            row.is_disabled = !enabled;

                                            if (kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_CHECK_BOX ||
                                                kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_RADIO) {
                                                BOOL chk = FALSE;
                                                it->get_IsChecked(&chk);
                                                row.is_checked = (chk != FALSE);
                                            }
                                            if (kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SUBMENU) {
                                                ComPtr<ICoreWebView2ContextMenuItemCollection> ch;
                                                if (SUCCEEDED(it->get_Children(&ch)) && ch) {
                                                    self_collect(self_collect, ch.Get(), row.children, depth + 1);
                                                }
                                                if (row.children.empty()) continue;
                                                row.id = -500;
                                            }
                                            out.push_back(std::move(row));
                                        }
                                        while (!out.empty() && out.back().is_separator) {
                                            out.pop_back();
                                        }
                                    };

                                    std::vector<DarkContextMenuItem> builtin_items;
                                    collect_items(collect_items, items.Get(), builtin_items, 0);
                                    if (!menu_items.empty() && !builtin_items.empty()) {
                                        DarkContextMenuItem sep;
                                        sep.is_separator = true;
                                        menu_items.push_back(std::move(sep));
                                    }
                                    for (auto& bi : builtin_items) {
                                        menu_items.push_back(std::move(bi));
                                    }

                                    ComPtr<ICoreWebView2ContextMenuRequestedEventArgs> args_ref = args;
                                    auto completed = std::make_shared<bool>(false);
                                    auto finish_deferral = [deferral, completed]() {
                                        if (!*completed) {
                                            *completed = true;
                                            deferral->Complete();
                                        }
                                    };

                                    m_onWebContextMenu(
                                        std::move(menu_items),
                                        [this, alive, args_ref, finish_deferral, link_url, sel_text](int cmd) {
                                            if (alive->load(std::memory_order_acquire)) {
                                                if (cmd == kCmdOpenBgTab) {
                                                    CreateTab(link_url, false, false);
                                                } else if (cmd == kCmdOpenInPrivate) {
                                                    CreateTab(link_url, true, true);
                                                } else if (cmd == kCmdCopyClean) {
                                                    const std::string cleaned = StripTrackingParams(WideToUtf8(link_url));
                                                    CopyTextToClipboard(m_hwnd, Utf8ToWide(cleaned));
                                                } else if (cmd == kCmdSearchBg) {
                                                    const std::string qurl = NormalizeAddressInputWithCustom(
                                                        WideToUtf8(sel_text), m_config.search_engine, m_config.custom_search_url);
                                                    CreateTab(Utf8ToWide(qurl), false, false);
                                                } else if (cmd > 0) {
                                                    args_ref->put_SelectedCommandId(static_cast<INT32>(cmd));
                                                }
                                            }
                                            finish_deferral();
                                        },
                                        finish_deferral);
                                    return S_OK;
                                }
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.ctx_menu);
            }

            // Site Permissions Manager (Camera, Microphone, Notifications, Geolocation, Clipboard)
            tab->webview->add_PermissionRequested(
                Callback<ICoreWebView2PermissionRequestedEventHandler>(
                    [this, alive](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || !args) return S_OK;
                        COREWEBVIEW2_PERMISSION_KIND kind{};
                        args->get_PermissionKind(&kind);
                        const std::string kind_str = MapPermissionKind(kind);
                        if (kind_str.empty()) return S_OK; // Let WebView2 handle unknown kinds

                        LPWSTR uri_raw = nullptr;
                        args->get_Uri(&uri_raw);
                        std::string host = uri_raw ? ExtractHost(WideToUtf8(uri_raw)) : "";
                        if (uri_raw) CoTaskMemFree(uri_raw);
                        if (host.empty()) return S_OK;

                        const std::string key = MakePermissionKey(host, kind_str);
                        auto it = m_config.site_permissions.find(key);
                        if (it != m_config.site_permissions.end()) {
                            args->put_State(it->second ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                                       : COREWEBVIEW2_PERMISSION_STATE_DENY);
                            return S_OK;
                        }

                        ComPtr<ICoreWebView2Deferral> deferral;
                        if (SUCCEEDED(args->GetDeferral(&deferral)) && deferral) {
                            PendingPermissionPrompt prompt;
                            prompt.host = host;
                            prompt.kind = kind_str;
                            prompt.display_label = Utf8ToWide(host + " wants to use " +
                                                              std::string(PermissionKindDisplayName(kind_str)));
                            prompt.args = args;
                            prompt.deferral = deferral;
                            m_permQueue.push_back(std::move(prompt));
                            NotifyChanged(false);
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.permission);

            // Crash recovery
            tab->webview->add_ProcessFailed(
                Callback<ICoreWebView2ProcessFailedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                        args->get_ProcessFailedKind(&kind);
                        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                            HandleBrowserProcessCrash();
                            return S_OK;
                        }
                        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                            kind == COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED ||
                            kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
                            if (BrowserTab* t = FindTabById(tab_id); t && t->webview) {
                                const std::string_view acc_hex = GetAccentPalette(m_config.accent_color).hex;
                                const std::string html = BuildCrashRecoveryHtml(WideToUtf8(t->title), WideToUtf8(t->url), acc_hex);
                                t->webview->NavigateToString(Utf8ToWide(html).c_str());
                                NotifyChanged(false);
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.proc_failed);

            // Secure WebMessage bridge gated strictly to internal browsebai:// pages
            tab->webview->add_WebMessageReceived(
                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || !m_onInternalAction) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t || (!t->is_internal_page && !IsInternalPageUrl(WideToUtf8(t->url)))) return S_OK;

                        LPWSTR msg_raw = nullptr;
                        if (FAILED(args->TryGetWebMessageAsString(&msg_raw)) || !msg_raw) return S_OK;
                        std::string msg = WideToUtf8(msg_raw);
                        CoTaskMemFree(msg_raw);

                        const size_t sep = msg.find('|');
                        const std::string action = (sep == std::string::npos) ? msg : msg.substr(0, sep);
                        const std::string value = (sep == std::string::npos) ? "" : msg.substr(sep + 1);
                        m_onInternalAction(action, value);
                        return S_OK;
                    }).Get(), &tab->tokens.web_msg);

            // Favicons (ICoreWebView2_15)
            ComPtr<ICoreWebView2_15> wv15;
            if (SUCCEEDED(tab->webview.As(&wv15)) && wv15) {
                wv15->add_FaviconChanged(
                    Callback<ICoreWebView2FaviconChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2*, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            FetchFaviconForTab(tab_id);
                            return S_OK;
                        }).Get(), &tab->tokens.favicon);
            }

            // Bottom-left hover link preview (ICoreWebView2_12)
            ComPtr<ICoreWebView2_12> wv12;
            if (SUCCEEDED(tab->webview.As(&wv12)) && wv12) {
                wv12->add_StatusBarTextChanged(
                    Callback<ICoreWebView2StatusBarTextChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !m_onHoverUrl) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t || ActiveTab() != t) return S_OK;
                            ComPtr<ICoreWebView2_12> s12;
                            if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&s12))) && s12) {
                                LPWSTR text_raw = nullptr;
                                if (SUCCEEDED(s12->get_StatusBarText(&text_raw)) && text_raw) {
                                    std::wstring txt(text_raw);
                                    CoTaskMemFree(text_raw);
                                    m_onHoverUrl(txt);
                                }
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.status_bar);
            }

            // Audio & Mute (ICoreWebView2_8)
            ComPtr<ICoreWebView2_8> wv8;
            if (SUCCEEDED(tab->webview.As(&wv8)) && wv8) {
                wv8->add_IsDocumentPlayingAudioChanged(
                    Callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t) return S_OK;
                            ComPtr<ICoreWebView2_8> s8;
                            if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&s8))) && s8) {
                                BOOL playing = FALSE;
                                s8->get_IsDocumentPlayingAudio(&playing);
                                t->is_playing_audio = (playing == TRUE);
                                NotifyChanged(false);
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.audio);

                wv8->add_IsMutedChanged(
                    Callback<ICoreWebView2IsMutedChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t) return S_OK;
                            ComPtr<ICoreWebView2_8> s8;
                            if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&s8))) && s8) {
                                BOOL muted = FALSE;
                                s8->get_IsMuted(&muted);
                                t->is_muted = (muted == TRUE);
                                NotifyChanged(false);
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.muted);
            }

            // Downloads (ICoreWebView2_4) with proper token tracking
            ComPtr<ICoreWebView2_4> wv4;
            if (SUCCEEDED(tab->webview.As(&wv4)) && wv4) {
                wv4->add_DownloadStarting(
                    Callback<ICoreWebView2DownloadStartingEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            ComPtr<ICoreWebView2DownloadOperation> op;
                            if (FAILED(args->get_DownloadOperation(&op)) || !op) return S_OK;

                            LPWSTR uri_raw = nullptr;
                            LPWSTR path_raw = nullptr;
                            op->get_Uri(&uri_raw);
                            args->get_ResultFilePath(&path_raw);
                            std::wstring url = uri_raw ? uri_raw : L"";
                            std::wstring save_path = path_raw ? path_raw : L"";
                            if (uri_raw) CoTaskMemFree(uri_raw);
                            if (path_raw) CoTaskMemFree(path_raw);

                            std::wstring fname = std::filesystem::path(save_path).filename().wstring();
                            if (fname.empty()) fname = L"download";

                            args->put_Handled(TRUE);

                            // Intercept Chrome Web Store / Edge Add-ons .crx downloads so WebView2 never fails with "Download interrupted"
                            {
                                const std::string active_url = ActiveTab() ? WideToUtf8(ActiveTab()->url) : "";
                                const auto crx = DetectCrxExtensionDownload(WideToUtf8(url), WideToUtf8(fname), active_url);
                                if (crx.is_crx && !crx.extension_id.empty()) {
                                    args->put_Cancel(TRUE);
                                    if (m_onCrxDownload) {
                                        m_onCrxDownload(crx.extension_id, crx.store);
                                    }
                                    return S_OK;
                                }
                            }

                            INT64 total_bytes_dl = 0;
                            op->get_TotalBytesToReceive(&total_bytes_dl);
                            if (m_config.external_downloader_handoff && !url.empty() &&
                                ShouldHandoffDownloadToIdm(WideToUtf8(fname), WideToUtf8(url),
                                                           static_cast<int64_t>(total_bytes_dl),
                                                           m_config.idm_min_size_mb,
                                                           m_config.idm_extensions) &&
                                TryHandoffToExternalDownloader(url)) {
                                args->put_Cancel(TRUE);
                                auto item = std::make_unique<DownloadItem>();
                                item->id = m_nextDownloadId++;
                                item->filename = fname;
                                item->url = url;
                                item->status = DownloadStatus::HandedOff;
                                m_downloads.push_back(std::move(item));
                                NotifyChanged(false);
                                PushSnapshotToInternalTabs();
                                return S_OK;
                            }

                            if (!m_config.custom_download_dir.empty()) {
                                std::error_code dir_ec;
                                std::filesystem::path custom_dir(m_config.custom_download_dir);
                                std::filesystem::create_directories(custom_dir, dir_ec);
                                if (std::filesystem::exists(custom_dir, dir_ec) && std::filesystem::is_directory(custom_dir, dir_ec)) {
                                    std::filesystem::path candidate = custom_dir / fname;
                                    const std::wstring stem = candidate.stem().wstring();
                                    const std::wstring ext = candidate.extension().wstring();
                                    for (int suffix = 1; suffix < 100 && std::filesystem::exists(candidate, dir_ec); ++suffix) {
                                        candidate = custom_dir / (stem + L" (" + std::to_wstring(suffix) + L")" + ext);
                                    }
                                    save_path = candidate.wstring();
                                    fname = candidate.filename().wstring();
                                    args->put_ResultFilePath(save_path.c_str());
                                }
                            }

                            auto item = std::make_unique<DownloadItem>();
                            const int dl_id = m_nextDownloadId++;
                            item->id = dl_id;
                            item->filename = fname;
                            item->url = url;
                            item->save_path = save_path;
                            item->op = op;
                            item->speed_sample_ms = GetTickCount64();
                            INT64 total = 0;
                            op->get_TotalBytesToReceive(&total);
                            item->total_bytes = total;

                            op->add_BytesReceivedChanged(
                                Callback<ICoreWebView2BytesReceivedChangedEventHandler>(
                                    [this, alive, dl_id](ICoreWebView2DownloadOperation* dop, IUnknown*) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (auto* d = FindDownloadById(dl_id)) {
                                            INT64 rec = 0, tot = 0;
                                            dop->get_BytesReceived(&rec);
                                            dop->get_TotalBytesToReceive(&tot);
                                            d->bytes_received = rec;
                                            if (tot > 0) d->total_bytes = tot;
                                            const uint64_t now = GetTickCount64();
                                            if (d->speed_sample_ms == 0) {
                                                d->speed_sample_ms = now;
                                                d->speed_sample_bytes = rec;
                                            } else if (now > d->speed_sample_ms + 250) {
                                                const double dt_s = static_cast<double>(now - d->speed_sample_ms) / 1000.0;
                                                const int64_t delta_b = std::max<int64_t>(0, rec - d->speed_sample_bytes);
                                                const double inst_bps = (dt_s > 0.0) ? (static_cast<double>(delta_b) / dt_s) : 0.0;
                                                d->speed_bps = (d->speed_bps > 0.0) ? (d->speed_bps * 0.65 + inst_bps * 0.35) : inst_bps;
                                                d->eta_seconds = ComputeDownloadEtaSeconds(rec, d->total_bytes, d->speed_bps);
                                                d->speed_sample_ms = now;
                                                d->speed_sample_bytes = rec;
                                            }
                                            if (!ShouldThrottleEvent(now, d->last_ui_update_ms, 150) || (tot > 0 && rec >= tot)) {
                                                d->last_ui_update_ms = now;
                                                NotifyChanged(false);
                                                PushSnapshotToInternalTabs();
                                            }
                                        }
                                        return S_OK;
                                    }).Get(), &item->bytes_token);

                            op->add_StateChanged(
                                Callback<ICoreWebView2StateChangedEventHandler>(
                                    [this, alive, dl_id](ICoreWebView2DownloadOperation* dop, IUnknown*) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (auto* d = FindDownloadById(dl_id)) {
                                            COREWEBVIEW2_DOWNLOAD_STATE st{};
                                            dop->get_State(&st);
                                            if (st == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
                                                d->status = DownloadStatus::Completed;
                                                d->speed_bps = 0.0;
                                                d->eta_seconds = -1;
                                                INT64 rec = 0;
                                                dop->get_BytesReceived(&rec);
                                                d->bytes_received = rec;
                                                if (d->total_bytes <= 0) d->total_bytes = rec;
                                            } else if (st == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) {
                                                BOOL can_resume = FALSE;
                                                dop->get_CanResume(&can_resume);
                                                d->status = can_resume ? DownloadStatus::Paused : DownloadStatus::Interrupted;
                                                d->speed_bps = 0.0;
                                                d->eta_seconds = -1;
                                            } else {
                                                d->status = DownloadStatus::InProgress;
                                            }
                                            NotifyChanged(false);
                                            PushSnapshotToInternalTabs();
                                        }
                                        return S_OK;
                                    }).Get(), &item->state_token);

                            m_downloads.push_back(std::move(item));
                            NotifyChanged(false);
                            PushSnapshotToInternalTabs();
                            return S_OK;
                        }).Get(), &tab->tokens.download);
            }

            // Permanently suppress Microsoft Edge / WebView2's built-in default Downloads popup
            ComPtr<ICoreWebView2_9> wv9;
            if (SUCCEEDED(tab->webview.As(&wv9)) && wv9) {
                wv9->add_IsDefaultDownloadDialogOpenChanged(
                    Callback<ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler>(
                        [alive](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !sender) return S_OK;
                            ComPtr<ICoreWebView2_9> s9;
                            if (SUCCEEDED(sender->QueryInterface(IID_PPV_ARGS(&s9))) && s9) {
                                BOOL is_open = FALSE;
                                if (SUCCEEDED(s9->get_IsDefaultDownloadDialogOpen(&is_open)) && is_open) {
                                    s9->CloseDefaultDownloadDialog();
                                }
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.dl_dialog);
            }

            tab->webview->add_ContainsFullScreenElementChanged(
                Callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        BOOL is_fs = FALSE;
                        sender->get_ContainsFullScreenElement(&is_fs);
                        t->contains_fullscreen = (is_fs == TRUE);
                        if (ActiveTab() == t && m_onFullscreenChanged) {
                            m_onFullscreenChanged(t->contains_fullscreen);
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.fullscreen);

            // v2.7.0: Pre-paint cosmetic ad hiding + 80ms hover link preconnect
            {
                static constexpr const wchar_t* kPrePaintScript =
                    L"(() => {"
                    L"  if (location.protocol !== 'http:' && location.protocol !== 'https:') return;"
                    L"  if (!document.getElementById('bb-cosmetic-hide')) {"
                    L"    const s = document.createElement('style');"
                    L"    s.id = 'bb-cosmetic-hide';"
                    L"    s.textContent = 'ins.adsbygoogle,[id^=\"google_ads_iframe\"],[data-ad-slot],iframe[src*=\"doubleclick.net\"],iframe[src*=\"googlesyndication.com\"],.adsbygoogle{display:none!important;visibility:hidden!important;height:0!important;min-height:0!important}';"
                    L"    (document.head || document.documentElement).appendChild(s);"
                    L"  }"
                    L"  if (window.__bbPreconnectInstalled) return;"
                    L"  window.__bbPreconnectInstalled = true;"
                    L"  const seen = new Set(); let timer = 0;"
                    L"  document.addEventListener('pointerover', e => {"
                    L"    const a = e.target && e.target.closest ? e.target.closest('a[href]') : null;"
                    L"    if (!a || !a.href || seen.size >= 16) return;"
                    L"    clearTimeout(timer);"
                    L"    timer = setTimeout(() => {"
                    L"      try {"
                    L"        const u = new URL(a.href, location.href);"
                    L"        if ((u.protocol !== 'http:' && u.protocol !== 'https:') || u.origin === location.origin || seen.has(u.origin)) return;"
                    L"        seen.add(u.origin);"
                    L"        const l = document.createElement('link');"
                    L"        l.rel = 'preconnect'; l.href = u.origin; l.crossOrigin = '';"
                    L"        (document.head || document.documentElement).appendChild(l);"
                    L"      } catch {}"
                    L"    }, 80);"
                    L"  }, {passive: true});"
                    L"})();";
                tab->webview->AddScriptToExecuteOnDocumentCreated(kPrePaintScript, nullptr);
            }

            tab->webview->add_NavigationStarting(
                Callback<ICoreWebView2NavigationStartingEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                            std::wstring u(uri_raw);
                            CoTaskMemFree(uri_raw);
                            const std::string u8 = WideToUtf8(u);
                            const bool is_synthetic = (u == L"about:blank" || u.starts_with(L"data:"));
                            if (IsInternalPageUrl(u8)) {
                                args->put_Cancel(TRUE);
                                t->url = u;
                                t->cached_page_host.clear();
                                SyncAdShieldForTab(*t);
                                NavigateTabToCurrentUrl(t);
                                NotifyChanged(true);
                                return S_OK;
                            }
                            BOOL is_redirected = FALSE;
                            args->get_IsRedirected(&is_redirected);
                            if (!is_synthetic && !is_redirected && m_config.strip_tracking_params && sender &&
                                (u8.starts_with("http://") || u8.starts_with("https://"))) {
                                const std::string host = ExtractHost(u8);
                                if (!m_config.shield_whitelist.contains(host)) {
                                    const std::string cleaned = StripTrackingParams(u8);
                                    if (!cleaned.empty() && cleaned != u8 && cleaned != t->last_stripped_url) {
                                        t->last_stripped_url = cleaned;
                                        args->put_Cancel(TRUE);
                                        const std::wstring cw = Utf8ToWide(cleaned);
                                        sender->Navigate(cw.c_str());
                                        return S_OK;
                                    }
                                }
                            }
                            if (!(is_synthetic && t->is_internal_page)) {
                                t->url = u;
                                t->is_internal_page = false;
                                t->cached_page_host = ExtractHost(u8);
                                SyncAdShieldForTab(*t);
                            }
                        }
                        t->is_navigating = true;
                        t->is_loading = true;
                        t->blocked_count = 0; t->blocked_domains.clear();
                        NotifyChanged(true);
                        return S_OK;
                    }).Get(), &tab->tokens.nav_start);

            tab->webview->add_NavigationCompleted(
                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        t->is_loading = false;

                        if (args && !t->is_internal_page) {
                            BOOL ok = TRUE;
                            args->get_IsSuccess(&ok);
                            if (!ok) {
                                COREWEBVIEW2_WEB_ERROR_STATUS err_st{};
                                args->get_WebErrorStatus(&err_st);
                                int http_status = 0;
                                ComPtr<ICoreWebView2NavigationCompletedEventArgs2> args2;
                                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
                                    args2->get_HttpStatusCode(&http_status);
                                }
                                const bool skip_err =
                                    err_st == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED ||
                                    err_st == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED ||
                                    err_st == COREWEBVIEW2_WEB_ERROR_STATUS_VALID_AUTHENTICATION_CREDENTIALS_REQUIRED ||
                                    err_st == COREWEBVIEW2_WEB_ERROR_STATUS_VALID_PROXY_AUTHENTICATION_REQUIRED;
                                if (ShouldShowCustomErrorPage(http_status, skip_err)) {
                                    const std::string failed_url = WideToUtf8(t->url);
                                    if (failed_url.starts_with("http://") || failed_url.starts_with("https://")) {
                                        t->is_internal_page = true;
                                        sender->NavigateToString(
                                            Utf8ToWide(BuildErrorPageHtml(failed_url, MapWebErrorStatus(err_st))).c_str());
                                        NotifyChanged(true);
                                        return S_OK;
                                    }
                                }
                            }
                        }

                        BOOL back = FALSE, fwd = FALSE;
                        sender->get_CanGoBack(&back);
                        sender->get_CanGoForward(&fwd);
                        t->can_go_back = (back == TRUE);
                        t->can_go_forward = (fwd == TRUE);

                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(sender->get_Source(&uri_raw)) && uri_raw) {
                            std::wstring src(uri_raw);
                            CoTaskMemFree(uri_raw);
                            const bool is_synthetic = (src == L"about:blank" || src.starts_with(L"data:"));
                            if (!(is_synthetic && t->is_internal_page)) {
                                t->url = src;
                                t->is_internal_page = IsInternalPageUrl(WideToUtf8(src));
                            }
                        }

                        if (!t->is_private) {
                            const std::string page_utf8 = WideToUtf8(t->url);
                            if (IsRestorableTabUrl(page_utf8)) {
                                if (m_config.history.empty() || m_config.history.back().url != t->url) {
                                    m_config.history.push_back({t->title, t->url});
                                    m_historyDirty = true; // debounced flush on timer / exit
                                }
                            }
                        }

                        if (!t->is_internal_page && sender) {
                            t->cached_page_host = ExtractHost(WideToUtf8(t->url));
                            const bool hide_cosmetic = m_config.ad_shield_enabled && m_config.cosmetic_hiding_enabled &&
                                                       !t->cached_page_host.empty() && !m_config.shield_whitelist.contains(t->cached_page_host);
                            if (!hide_cosmetic) {
                                sender->ExecuteScript(L"(() => { const el = document.getElementById('bb-cosmetic-hide'); if (el) el.remove(); })();", nullptr);
                            }
                        }
                        if (!t->is_internal_page) {
                            ApplySiteDarkMode(*t);
                        }

                        if (!t->is_internal_page && t->controller) {
                            const std::string host = ExtractHost(WideToUtf8(t->url));
                            const double target_z = ResolveZoomForHost(host, m_config.default_zoom, m_config.zoom_by_host);
                            double actual_z = t->zoom_factor;
                            t->controller->get_ZoomFactor(&actual_z);
                            if (std::abs(actual_z - target_z) > 0.005 || std::abs(t->zoom_factor - target_z) > 0.005) {
                                t->zoom_factor = target_z;
                                t->suppress_zoom_until_ms = GetTickCount64() + 350;
                                m_applyingZoom = true;
                                t->controller->put_ZoomFactor(target_z);
                                m_applyingZoom = false;
                            }
                        }
                        t->is_navigating = false;
                        FetchFaviconForTab(tab_id);
                        NotifyChanged(true);
                        return S_OK;
                    }).Get(), &tab->tokens.nav_done);

            // SPA navigation sync (YouTube, GitHub, Gemini, Reddit history.pushState)
            tab->webview->add_SourceChanged(
                Callback<ICoreWebView2SourceChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t || t->is_internal_page) return S_OK;
                        LPWSTR src_raw = nullptr;
                        if (SUCCEEDED(sender->get_Source(&src_raw)) && src_raw) {
                            std::wstring next_url(src_raw);
                            CoTaskMemFree(src_raw);
                            if (!next_url.empty() && next_url != L"about:blank" && next_url != t->url) {
                                t->url = std::move(next_url);
                                BOOL cb = FALSE, cf = FALSE;
                                sender->get_CanGoBack(&cb);
                                sender->get_CanGoForward(&cf);
                                t->can_go_back = (cb == TRUE);
                                t->can_go_forward = (cf == TRUE);
                                if (ActiveTab() == t) {
                                    NotifyChanged(true);
                                }
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.source_changed);

            tab->webview->add_HistoryChanged(
                Callback<ICoreWebView2HistoryChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        BOOL cb = FALSE, cf = FALSE;
                        sender->get_CanGoBack(&cb);
                        sender->get_CanGoForward(&cf);
                        const bool changed = (t->can_go_back != (cb == TRUE)) || (t->can_go_forward != (cf == TRUE));
                        t->can_go_back = (cb == TRUE);
                        t->can_go_forward = (cf == TRUE);
                        if (changed && ActiveTab() == t) {
                            NotifyChanged(false);
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.history_changed);

            tab->webview->add_DocumentTitleChanged(
                Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        LPWSTR title_raw = nullptr;
                        if (SUCCEEDED(sender->get_DocumentTitle(&title_raw)) && title_raw) {
                            if (!t->is_internal_page && !IsInternalPageUrl(WideToUtf8(t->url))) {
                                t->title = title_raw[0] ? title_raw : L"New Tab";
                            }
                            CoTaskMemFree(title_raw);
                            if (!t->is_private && !m_config.history.empty() && m_config.history.back().url == t->url) {
                                m_config.history.back().title = t->title;
                                m_historyDirty = true;
                            }
                            NotifyChanged(false);
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.title);

            tab->webview->add_NewWindowRequested(
                Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || !args) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        const bool priv = t ? t->is_private : false;
                        std::wstring target;
                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                            target = uri_raw;
                            CoTaskMemFree(uri_raw);
                        }
                        OpenTabForNewWindowRequest(args, priv, target, tab_id);
                        return S_OK;
                    }).Get(), &tab->tokens.new_win);

            tab->webview->add_WindowCloseRequested(
                Callback<ICoreWebView2WindowCloseRequestedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        if (m_tabs.size() <= 1) return S_OK;
                        for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
                            if (m_tabs[i] && m_tabs[i]->id == tab_id) {
                                CloseTab(i);
                                break;
                            }
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.win_close);

            if (!skip_initial_navigate) {
                NavigateTabToCurrentUrl(tab);
            }

    if (!m_profileNotified) {
        m_profileNotified = true;
        if (m_onProfileReady) m_onProfileReady();
    }
}

void TabManager::OpenTabForNewWindowRequest(ICoreWebView2NewWindowRequestedEventArgs* args,
                                            bool is_private, const std::wstring& target_url, int parent_tab_id) {
    if (!args || !m_env) {
        if (args && !target_url.empty()) {
            args->put_Handled(TRUE);
            CreateTab(target_url, true, is_private);
        }
        return;
    }

    // Internal browsebai:// links don't need a WindowProxy deferral
    if (!target_url.empty() && IsInternalPageUrl(WideToUtf8(target_url))) {
        args->put_Handled(TRUE);
        CreateTab(target_url, true, is_private);
        return;
    }

    // Defer the NewWindowRequested event and attach a fresh, un-navigated WebView2 via put_NewWindow()
    // so window.open(), POST form targets, Referer-checked download mirrors, and JS second-link redirects all work.
    ComPtr<ICoreWebView2Deferral> deferral;
    if (FAILED(args->GetDeferral(&deferral)) || !deferral) {
        if (!target_url.empty()) {
            args->put_Handled(TRUE);
            CreateTab(target_url, true, is_private);
        }
        return;
    }

    ComPtr<ICoreWebView2NewWindowRequestedEventArgs> args_ref(args);

    auto tab = std::make_unique<BrowserTab>();
    tab->id = m_nextTabId++;
    tab->parent_tab_id = parent_tab_id;
    tab->is_private = is_private;
    tab->url = target_url.empty() ? L"about:blank" : target_url;
    tab->title = is_private ? L"InPrivate" : L"Loading...";
    tab->is_loading = true;
    tab->last_active_ms = GetTickCount64();
    const int new_tab_id = tab->id;
    m_tabs.push_back(std::move(tab));
    const int new_idx = static_cast<int>(m_tabs.size()) - 1;
    ActivateTab(new_idx);
    NotifyChanged(true);

    auto alive = m_alive;
    auto on_controller = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [this, alive, new_tab_id, args_ref, deferral](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
            if (!alive->load(std::memory_order_acquire)) {
                if (controller) controller->Close();
                deferral->Complete();
                return S_OK;
            }
            if (FAILED(result) || !controller) {
                for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
                    if (m_tabs[i] && m_tabs[i]->id == new_tab_id) {
                        CloseTab(i);
                        break;
                    }
                }
                deferral->Complete();
                return S_OK;
            }
            if (!FindTabById(new_tab_id)) {
                controller->Close();
                deferral->Complete();
                return S_OK;
            }
            ConfigureAttachedController(new_tab_id, controller, true /*skip_initial_navigate*/);
            if (BrowserTab* nt = FindTabById(new_tab_id); nt && nt->webview) {
                args_ref->put_NewWindow(nt->webview.Get());
                args_ref->put_Handled(TRUE);
                LayoutVisibleControllers();
                NotifyChanged(true);
            }
            deferral->Complete();
            return S_OK;
        });

    if (is_private) {
        ComPtr<ICoreWebView2Environment10> env10;
        if (SUCCEEDED(m_env.As(&env10)) && env10) {
            ComPtr<ICoreWebView2ControllerOptions> ctrl_opts;
            if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&ctrl_opts)) && ctrl_opts) {
                ctrl_opts->put_IsInPrivateModeEnabled(TRUE);
                if (SUCCEEDED(env10->CreateCoreWebView2ControllerWithOptions(m_hwnd, ctrl_opts.Get(), on_controller.Get()))) {
                    return;
                }
            }
        }
    }
    if (FAILED(m_env->CreateCoreWebView2Controller(m_hwnd, on_controller.Get()))) {
        deferral->Complete();
    }
}

void TabManager::NavigateActive(const std::wstring& raw_input) {
    BrowserTab* tab = ActiveTab();
    if (!tab) return;
    const std::string normalized = NormalizeAddressInputWithCustom(WideToUtf8(raw_input), m_config.search_engine, m_config.custom_search_url);
    tab->url = Utf8ToWide(normalized);

    if (!tab->is_private && tab->url == kNewTabUrlW) {
        tab->is_internal_page = true;
        tab->is_native_start = true;
        tab->title = L"New Tab";
        tab->is_loading = false;
        tab->blocked_count = 0; tab->blocked_domains.clear();
        tab->favicon = {};
        if (tab->controller) {
            RecycleOrCloseController(*tab);
        }
        LayoutVisibleControllers();
        NotifyChanged(true);
        return;
    }

    tab->is_native_start = false;
    tab->is_suspended = false;
    tab->is_discarded = false;
    if (!tab->webview) {
        EnsureEnvironmentInitialized();
        if (m_envReady) {
            AttachWebViewToTab(tab->id);
        }
    } else {
        NavigateTabToCurrentUrl(tab);
    }
    LayoutVisibleControllers();
    NotifyChanged(true);
}

void TabManager::GoBack() {
    if (auto* tab = ActiveTab(); tab && tab->webview && tab->can_go_back) {
        tab->webview->GoBack();
    }
}

void TabManager::GoForward() {
    if (auto* tab = ActiveTab(); tab && tab->webview && tab->can_go_forward) {
        tab->webview->GoForward();
    }
}

void TabManager::ReloadOrStop() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_native_start) return;
    if (!tab->webview) {
        tab->is_suspended = false;
        tab->is_discarded = false;
        EnsureEnvironmentInitialized();
        if (m_envReady) AttachWebViewToTab(tab->id);
        NotifyChanged(false);
        return;
    }
    if (tab->is_internal_page || IsInternalPageUrl(WideToUtf8(tab->url))) {
        NavigateTabToCurrentUrl(tab);
    } else if (tab->is_loading) {
        tab->webview->Stop();
    } else {
        tab->is_navigating = true;
        tab->webview->Reload();
    }
}

void TabManager::ForceReloadWebTabs() {
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || tab->is_native_start || tab->is_internal_page || tab->is_suspended || tab->is_discarded) {
            continue;
        }
        if (IsInternalPageUrl(WideToUtf8(tab->url))) continue;
        tab->webview->Reload();
    }
}

void TabManager::LayoutVisibleControllers() {
    const int active_id = (ActiveTab()) ? ActiveTab()->id : -1;
    const bool has_split = HasSplitView();
    const int div_x = SplitDividerX();
    constexpr int kDividerHalf = 3;
    RECT left_rc = m_viewport;
    RECT right_rc = m_viewport;
    if (has_split) {
        left_rc.right = std::max<LONG>(left_rc.left + 80, div_x - kDividerHalf);
        right_rc.left = std::min<LONG>(right_rc.right - 80, div_x + kDividerHalf);
    }
    for (auto& tab : m_tabs) {
        if (!tab || !tab->controller) continue;
        if (tab->id == active_id) {
            tab->controller->put_Bounds(has_split ? left_rc : m_viewport);
            if (!tab->is_internal_page) {
                const double tz = ResolveZoomForHost(ExtractHost(WideToUtf8(tab->url)), m_config.default_zoom, m_config.zoom_by_host);
                if (std::abs(tab->zoom_factor - tz) > 0.005) {
                    tab->zoom_factor = tz;
                    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
                    m_applyingZoom = true;
                    tab->controller->put_ZoomFactor(tz);
                    m_applyingZoom = false;
                }
            }
            tab->controller->put_IsVisible(TRUE);
        } else if (has_split && tab->id == m_splitTabId) {
            tab->controller->put_Bounds(right_rc);
            tab->controller->put_IsVisible(TRUE);
        } else {
            tab->controller->put_IsVisible(FALSE);
        }
    }
}

void TabManager::ResizeViewport(const RECT& bounds) {
    m_viewport = bounds;
    LayoutVisibleControllers();
}

void TabManager::FlushDirtyConfig() {
    if (m_historyDirty) {
        m_historyDirty = false;
        SaveConfig(m_config);
    }
}

} // namespace browsebai
