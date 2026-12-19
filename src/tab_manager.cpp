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

std::wstring JsEscapeW(const std::wstring& w) {
    std::wstring out;
    out.reserve(w.size() + 16);
    for (wchar_t ch : w) {
        if (ch == L'\\') out += L"\\\\";
        else if (ch == L'\'') out += L"\\'";
        else if (ch == L'\n') out += L"\\n";
        else if (ch == L'\r') continue;
        else out.push_back(ch);
    }
    return out;
}

bool TryHandoffToExternalDownloader(const std::wstring& url) {
    static constexpr const wchar_t* kIdmPaths[] = {
        L"C:\\Program Files (x86)\\Internet Download Manager\\IDMan.exe",
        L"C:\\Program Files\\Internet Download Manager\\IDMan.exe",
    };
    std::error_code ec;
    for (const wchar_t* exe : kIdmPaths) {
        if (std::filesystem::exists(exe, ec)) {
            std::wstring args = L"/d \"" + url + L"\"";
            HINSTANCE res = ShellExecuteW(nullptr, L"open", exe, args.c_str(), nullptr, SW_SHOWNORMAL);
            return reinterpret_cast<INT_PTR>(res) > 32;
        }
    }
    return false;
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
    std::vector<std::function<void(ICoreWebView2Environment*)>> waiters;
};

SharedWebViewEnvState& GetSharedWebViewEnv() {
    static SharedWebViewEnvState s_state;
    return s_state;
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
            const bool is_last = (i + 1 == m_config.session_tabs.size());
            CreateTab(m_config.session_tabs[i], is_last, false, !is_last);
        }
        EnsureEnvironmentInitialized();
    } else {
        CreateTab(m_config.home_url, true, false);
    }
}

void TabManager::ReleaseSharedEnvironment() {
    auto& shared = GetSharedWebViewEnv();
    shared.waiters.clear();
    shared.initializing = false;
    shared.env.Reset();
}

void TabManager::EnsureEnvironmentInitialized() {
    if (m_envReady || m_envInitializing) return;

    auto on_ready = [this, alive = m_alive](ICoreWebView2Environment* env) {
        if (!alive->load(std::memory_order_acquire)) return;
        m_envInitializing = false;
        if (!env) {
            MessageBoxW(m_hwnd,
                        L"Microsoft Edge WebView2 Runtime was not found. Please install the Evergreen WebView2 Runtime.",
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
        on_ready(shared.env.Get());
        return;
    }

    m_envInitializing = true;
    shared.waiters.push_back(std::move(on_ready));
    if (shared.initializing) return;
    shared.initializing = true;

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(
        L"--disable-background-networking --disable-sync --disable-breakpad "
        L"--disable-component-update --disable-domain-reliability --metrics-recording-only "
        L"--no-first-run --disable-speech-api --disk-cache-size=104857600 --enable-smooth-scrolling --enable-features=BackForwardCache "
        L"--disable-features=msEdgeSidebarV2,msEdgeCollections,msEdgeShoppingAssistant,msEdgeReadAloud,msEdgeDiscover,Translate,OptimizationHints,AutofillServerCommunication,InterestFeedContentSuggestions,MediaEngagementBypassAutoplayPolicies");

    ComPtr<ICoreWebView2EnvironmentOptions2> options2;
    if (SUCCEEDED(options.As(&options2)) && options2) {
        options2->put_ExclusiveUserDataFolderAccess(FALSE);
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
    CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        profile_dir.c_str(),
        options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                auto& sh = GetSharedWebViewEnv();
                sh.initializing = false;
                if (SUCCEEDED(result) && env) {
                    sh.env = env;
                }
                auto callbacks = std::move(sh.waiters);
                sh.waiters.clear();
                for (auto& cb : callbacks) {
                    if (cb) cb(sh.env.Get());
                }
                return S_OK;
            }).Get());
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
        const std::string host = ExtractHost(WideToUtf8(tab->url));
        tab->title = host.empty() ? tab->url : Utf8ToWide(host);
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
                            ComPtr<ICoreWebView2Environment9> env9;
                            if (FAILED(m_env.As(&env9)) || !env9) return S_OK;

                            ComPtr<ICoreWebView2ContextMenuTarget> target;
                            ComPtr<ICoreWebView2ContextMenuItemCollection> items;
                            if (FAILED(args->get_ContextMenuTarget(&target)) || !target ||
                                FAILED(args->get_MenuItems(&items)) || !items) {
                                return S_OK;
                            }

                            BOOL has_link = FALSE;
                            target->get_HasLinkUri(&has_link);
                            if (has_link) {
                                LPWSTR link_raw = nullptr;
                                if (SUCCEEDED(target->get_LinkUri(&link_raw)) && link_raw && link_raw[0]) {
                                    std::wstring link_url(link_raw);
                                    CoTaskMemFree(link_raw);

                                    ComPtr<ICoreWebView2ContextMenuItem> priv_item;
                                    if (SUCCEEDED(env9->CreateContextMenuItem(
                                            L"Open link in InPrivate tab", nullptr,
                                            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND, &priv_item)) && priv_item) {
                                        priv_item->add_CustomItemSelected(
                                            Callback<ICoreWebView2CustomItemSelectedEventHandler>(
                                                [this, alive, link_url](ICoreWebView2ContextMenuItem*, IUnknown*) -> HRESULT {
                                                    if (alive->load(std::memory_order_acquire)) {
                                                        CreateTab(link_url, true, true);
                                                    }
                                                    return S_OK;
                                                }).Get(), nullptr);
                                        items->InsertValueAtIndex(0, priv_item.Get());
                                    }

                                    ComPtr<ICoreWebView2ContextMenuItem> clean_item;
                                    if (SUCCEEDED(env9->CreateContextMenuItem(
                                            L"Copy clean link (strip trackers)", nullptr,
                                            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND, &clean_item)) && clean_item) {
                                        clean_item->add_CustomItemSelected(
                                            Callback<ICoreWebView2CustomItemSelectedEventHandler>(
                                                [this, alive, link_url](ICoreWebView2ContextMenuItem*, IUnknown*) -> HRESULT {
                                                    if (alive->load(std::memory_order_acquire)) {
                                                        const std::string cleaned = StripTrackingParams(WideToUtf8(link_url));
                                                        CopyTextToClipboard(m_hwnd, Utf8ToWide(cleaned));
                                                    }
                                                    return S_OK;
                                                }).Get(), nullptr);
                                        items->InsertValueAtIndex(1, clean_item.Get());
                                    }
                                } else if (link_raw) {
                                    CoTaskMemFree(link_raw);
                                }
                            }

                            BOOL has_sel = FALSE;
                            target->get_HasSelection(&has_sel);
                            if (has_sel) {
                                LPWSTR sel_raw = nullptr;
                                if (SUCCEEDED(target->get_SelectionText(&sel_raw)) && sel_raw && sel_raw[0]) {
                                    std::wstring sel_text(sel_raw);
                                    CoTaskMemFree(sel_raw);
                                    std::wstring label = L"Search \"" +
                                        (sel_text.size() > 26 ? sel_text.substr(0, 26) + L"..." : sel_text) +
                                        L"\" in new tab";
                                    ComPtr<ICoreWebView2ContextMenuItem> search_item;
                                    if (SUCCEEDED(env9->CreateContextMenuItem(
                                            label.c_str(), nullptr,
                                            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND, &search_item)) && search_item) {
                                        search_item->add_CustomItemSelected(
                                            Callback<ICoreWebView2CustomItemSelectedEventHandler>(
                                                [this, alive, sel_text](ICoreWebView2ContextMenuItem*, IUnknown*) -> HRESULT {
                                                    if (alive->load(std::memory_order_acquire)) {
                                                        const std::string qurl = NormalizeAddressInput(
                                                            WideToUtf8(sel_text),
                                                            GetSearchEngineTemplate(m_config.search_engine));
                                                        CreateTab(Utf8ToWide(qurl), true, false);
                                                    }
                                                    return S_OK;
                                                }).Get(), nullptr);
                                        items->InsertValueAtIndex(0, search_item.Get());
                                    }
                                } else if (sel_raw) {
                                    CoTaskMemFree(sel_raw);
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

void TabManager::CheckIdleSuspension() {
    FlushDirtyConfig();
    const bool is_ultralight = (NormalizeMemoryMode(m_config.memory_mode) == "ultralight");
    EvictStalePooledController(is_ultralight);
    const uint64_t now = GetTickCount64();
    if (m_extPopupIsFlyout && m_flyoutHidden && ShouldEvictHiddenFlyout(now, m_flyoutHiddenAtMs, is_ultralight)) {
        DestroyPooledFlyout();
    }
    const uint64_t suspend_ms = m_config.idle_suspend_minutes * 60ULL * 1000ULL;
    const uint64_t discard_ms = m_config.hard_discard_minutes * 60ULL * 1000ULL;
    auto alive = m_alive;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || tab->is_native_start) continue;

        TabSuspendState st{};
        st.is_active = (i == m_activeIndex) || (m_splitTabId != -1 && tab->id == m_splitTabId);
        if (IsTabProtectedFromSleep(tab.get())) continue;
        st.is_pinned = tab->is_pinned;
        st.is_audible = tab->is_playing_audio;
        st.is_suspended = tab->is_suspended;
        st.last_active_ms = tab->last_active_ms;

        // Stage 2: Hard Discard long-sleeping background tabs to reclaim 100% renderer RAM
        if (tab->controller && ShouldHardDiscardTab(st, now, discard_ms)) {
            ApplyAdShieldFilters(*tab, false);
            UnregisterTabTokens(*tab);
            tab->controller->Close();
            tab->controller.Reset();
            tab->webview.Reset();
            tab->is_discarded = true;
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
            continue;
        }

        // Stage 1: Soft Suspend via WebView2 TrySuspend() (automatically drops MemoryUsageTargetLevel to LOW)
        if (!ShouldSuspendTab(st, now, suspend_ms) || !tab->webview) continue;

        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
            const int tid = tab->id;
            wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [this, alive, tid](HRESULT err, BOOL is_successful) -> HRESULT {
                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                    if (SUCCEEDED(err) && is_successful) {
                        if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t) {
                            t->is_suspended = true;
                            NotifyChanged(false);
                            PushSnapshotToInternalTabs();
                        }
                    }
                    return S_OK;
                }).Get());
        }
    }
}

void TabManager::ApplyBackgroundEcoQoS(bool enable_eco) {
#ifdef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
    if (!m_env) return;
    if (enable_eco && HasProtectedOrAudibleLiveTab()) return;
    ComPtr<ICoreWebView2Environment8> env8;
    if (FAILED(m_env.As(&env8)) || !env8) return;
    ComPtr<ICoreWebView2ProcessInfoCollection> infos;
    if (FAILED(env8->GetProcessInfos(&infos)) || !infos) return;
    UINT32 count = 0;
    if (FAILED(infos->get_Count(&count))) return;
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pts.StateMask = enable_eco ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<ICoreWebView2ProcessInfo> info;
        if (FAILED(infos->GetValueAtIndex(i, &info)) || !info) continue;
        COREWEBVIEW2_PROCESS_KIND kind{};
        INT32 pid = 0;
        if (SUCCEEDED(info->get_Kind(&kind)) && kind == COREWEBVIEW2_PROCESS_KIND_RENDERER &&
            SUCCEEDED(info->get_ProcessId(&pid)) && pid > 0) {
            HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION, FALSE, static_cast<DWORD>(pid));
            if (hp) {
                SetProcessInformation(hp, ProcessPowerThrottling, &pts, sizeof(pts));
                CloseHandle(hp);
            }
        }
    }
#else
    (void)enable_eco;
#endif
}

void TabManager::SetWindowMinimized(bool minimized) {
    ApplyBackgroundEcoQoS(minimized);
    if (minimized) {
        DestroyPooledFlyout();
        EvictStalePooledController(true);
    }
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_suspended) return;
    ComPtr<ICoreWebView2_19> wv19;
    if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
        const bool keep_normal = !minimized || IsTabProtectedFromSleep(tab);
        wv19->put_MemoryUsageTargetLevel(
            keep_normal ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL
                        : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
    }
}

size_t TabManager::DiscardAllBackgroundTabs() {
    size_t count = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || !tab->controller || tab->is_native_start) continue;
        if (i == m_activeIndex || tab->is_pinned || tab->is_playing_audio || tab->id == m_splitTabId || IsTabProtectedFromSleep(tab.get())) continue;

        ApplyAdShieldFilters(*tab, false);
        UnregisterTabTokens(*tab);
        tab->controller->Close();
        tab->controller.Reset();
        tab->webview.Reset();
        tab->is_suspended = true;
        tab->is_discarded = true;
        if (m_onTabClosed) m_onTabClosed(tab->id);
        ++count;
    }
    EvictStalePooledController(true);
    if (m_extPopupIsFlyout && m_flyoutHidden) {
        DestroyPooledFlyout();
    }
    if (count > 0) {
        NotifyChanged(false);
        PushSnapshotToInternalTabs();
    }
    return count;
}

void TabManager::ApplySiteDarkMode(BrowserTab& tab) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    const std::string host = ExtractHost(WideToUtf8(tab.url));
    const bool want_dark = !host.empty() && m_config.dark_mode_sites.contains(host);
    if (want_dark) {
        static constexpr const wchar_t* kDarkCssJs =
            L"(() => {"
            L"  if (document.getElementById('bb-site-dark')) return;"
            L"  const s = document.createElement('style');"
            L"  s.id = 'bb-site-dark';"
            L"  s.textContent = 'html{filter:invert(0.92) hue-rotate(180deg)!important;background:#111!important;color-scheme:dark!important}"
            L"img,video,picture,canvas,svg,iframe,[style*=\"background-image\"]{filter:invert(1) hue-rotate(180deg)!important}';"
            L"  (document.head || document.documentElement).appendChild(s);"
            L"})();";
        tab.webview->ExecuteScript(kDarkCssJs, nullptr);
    } else {
        static constexpr const wchar_t* kRemoveDarkJs =
            L"(() => { const el = document.getElementById('bb-site-dark'); if (el) el.remove(); })();";
        tab.webview->ExecuteScript(kRemoveDarkJs, nullptr);
    }
}

bool TabManager::IsActiveSiteDarkModeEnabled() const {
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    return !host.empty() && m_config.dark_mode_sites.contains(host);
}

void TabManager::ToggleActiveSiteDarkMode() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    if (host.empty()) return;
    if (m_config.dark_mode_sites.contains(host)) {
        m_config.dark_mode_sites.erase(host);
    } else {
        m_config.dark_mode_sites.insert(host);
    }
    if (m_onConfigDirty) m_onConfigDirty();
    ApplySiteDarkMode(*tab);
}

bool TabManager::IsActiveSiteShieldEnabled() const {
    if (!m_config.ad_shield_enabled) return false;
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page) return true;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    return host.empty() || !m_config.shield_whitelist.contains(host);
}

std::vector<std::string> TabManager::ActiveTabBlockedDomains() const {
    const auto* tab = ActiveTab();
    return tab ? tab->blocked_domains : std::vector<std::string>{};
}

void TabManager::ClearActiveSiteData(std::function<void(bool ok)> on_done) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) {
        if (on_done) on_done(false);
        return;
    }
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    if (host.empty()) {
        if (on_done) on_done(false);
        return;
    }
    const int tid = tab->id;
    const std::wstring target_uri = tab->url;
    auto finish_clear = [this, tid, on_done]() {
        if (BrowserTab* t = FindTabById(tid); t && t->webview && !t->is_internal_page && !t->is_native_start) {
            static constexpr const wchar_t* kClearStorageJs =
                L"(() => { try { localStorage.clear(); sessionStorage.clear(); if (window.caches) caches.keys().then(ks => ks.forEach(k => caches.delete(k))); } catch(e) {} })();";
            t->webview->ExecuteScript(kClearStorageJs, nullptr);
            t->webview->Reload();
        }
        if (on_done) on_done(true);
    };

    ComPtr<ICoreWebView2_2> wv2;
    if (SUCCEEDED(tab->webview.As(&wv2)) && wv2) {
        ComPtr<ICoreWebView2CookieManager> cm;
        if (SUCCEEDED(wv2->get_CookieManager(&cm)) && cm) {
            auto alive = m_alive;
            const HRESULT hr = cm->GetCookies(
                target_uri.c_str(),
                Callback<ICoreWebView2GetCookiesCompletedHandler>(
                    [alive, cm, finish_clear](HRESULT err, ICoreWebView2CookieList* list) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        if (SUCCEEDED(err) && list) {
                            UINT count = 0;
                            list->get_Count(&count);
                            for (UINT i = 0; i < count; ++i) {
                                ComPtr<ICoreWebView2Cookie> cookie;
                                if (SUCCEEDED(list->GetValueAtIndex(i, &cookie)) && cookie) {
                                    cm->DeleteCookie(cookie.Get());
                                }
                            }
                        }
                        finish_clear();
                        return S_OK;
                    }).Get());
            if (SUCCEEDED(hr)) return;
        }
    }
    finish_clear();
}

void TabManager::SetTabAutoRefresh(int index, int seconds) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    auto& tab = m_tabs[static_cast<size_t>(index)];
    tab->auto_refresh_sec = std::max(0, seconds);
    tab->next_refresh_ms = (tab->auto_refresh_sec > 0)
        ? (GetTickCount64() + static_cast<uint64_t>(tab->auto_refresh_sec) * 1000ULL)
        : 0;
}

bool TabManager::HasAutoRefreshTabs() const {
    for (const auto& tab : m_tabs) {
        if (tab && tab->auto_refresh_sec > 0) return true;
    }
    return false;
}

void TabManager::TickAutoRefresh() {
    const uint64_t now = GetTickCount64();
    for (auto& tab : m_tabs) {
        if (!tab || tab->auto_refresh_sec <= 0 || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) {
            continue;
        }
        if (tab->next_refresh_ms > 0 && now >= tab->next_refresh_ms) {
            tab->next_refresh_ms = now + static_cast<uint64_t>(tab->auto_refresh_sec) * 1000ULL;
            tab->webview->Reload();
        }
    }
}

int TabManager::ActiveTabBlockedCount() const {
    const auto* tab = ActiveTab();
    return tab ? tab->blocked_count : 0;
}

void TabManager::ToggleActiveSiteShield() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page) {
        m_config.ad_shield_enabled = !m_config.ad_shield_enabled;
        if (m_onConfigDirty) m_onConfigDirty();
        NotifyChanged(false);
        PushSnapshotToInternalTabs();
        return;
    }
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    if (host.empty()) return;
    if (!m_config.ad_shield_enabled) {
        m_config.ad_shield_enabled = true;
        m_config.shield_whitelist.erase(host);
    } else if (m_config.shield_whitelist.contains(host)) {
        m_config.shield_whitelist.erase(host);
    } else {
        m_config.shield_whitelist.insert(host);
    }
    if (m_onConfigDirty) m_onConfigDirty();
    ReloadOrStop();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

bool TabManager::HasSplitView() const {
    return SplitTabIndex() >= 0;
}

int TabManager::SplitTabIndex() const {
    if (m_splitTabId == -1 || m_activeIndex < 0) return -1;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->id == m_splitTabId && i != m_activeIndex) return i;
    }
    return -1;
}

int TabManager::SplitDividerX() const {
    const int w = std::max<int>(1, m_viewport.right - m_viewport.left);
    return m_viewport.left + static_cast<int>(std::lround(static_cast<float>(w) * ClampSplitRatio(m_splitRatio)));
}

void TabManager::ToggleSplitViewWithTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int target_id = m_tabs[index]->id;
    if (m_splitTabId == target_id) {
        CloseSplitView();
        return;
    }
    if (index == m_activeIndex) {
        if (HasSplitView()) {
            CloseSplitView();
            return;
        }
        // Pick adjacent tab or create a fresh tab for the right split pane
        if (m_tabs.size() > 1) {
            const int other = (m_activeIndex + 1 < static_cast<int>(m_tabs.size())) ? (m_activeIndex + 1) : (m_activeIndex - 1);
            m_splitTabId = m_tabs[other]->id;
        } else {
            const int new_idx = CreateTab(m_config.home_url, false, false);
            m_splitTabId = m_tabs[new_idx]->id;
        }
    } else {
        m_splitTabId = target_id;
    }
    ActivateTab(m_activeIndex);
}

void TabManager::CloseSplitView() {
    if (m_splitTabId == -1) return;
    m_splitTabId = -1;
    ActivateTab(m_activeIndex);
}

void TabManager::SetSplitRatio(float ratio) {
    m_splitRatio = ClampSplitRatio(ratio);
    LayoutVisibleControllers();
    NotifyChanged(false);
}

void TabManager::SetTabGroup(int index, const std::wstring& name, uint32_t color_rgb) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->group_name = name;
    m_tabs[index]->group_color = color_rgb;
    m_collapsedGroups.erase(name);
    NotifyChanged(false);
}

void TabManager::ClearTabGroup(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->group_name.clear();
    m_tabs[index]->group_color = 0;
    NotifyChanged(false);
}

void TabManager::ToggleGroupCollapse(const std::wstring& group_name) {
    if (group_name.empty()) return;
    if (m_collapsedGroups.contains(group_name)) {
        m_collapsedGroups.erase(group_name);
    } else {
        m_collapsedGroups.insert(group_name);
    }
    NotifyChanged(false);
}

bool TabManager::IsGroupCollapsed(const std::wstring& group_name) const {
    return !group_name.empty() && m_collapsedGroups.contains(group_name);
}

void TabManager::RenameTabGroup(const std::wstring& old_name, const std::wstring& new_name) {
    if (old_name.empty() || new_name.empty() || old_name == new_name) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == old_name) {
            t->group_name = new_name;
            changed = true;
        }
    }
    if (m_collapsedGroups.erase(old_name) > 0) {
        m_collapsedGroups.insert(new_name);
    }
    if (changed) NotifyChanged(false);
}

void TabManager::SetTabGroupColor(const std::wstring& group_name, uint32_t color_rgb) {
    if (group_name.empty()) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == group_name) {
            t->group_color = color_rgb;
            changed = true;
        }
    }
    if (changed) NotifyChanged(false);
}

void TabManager::UngroupTabs(const std::wstring& group_name) {
    if (group_name.empty()) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == group_name) {
            t->group_name.clear();
            t->group_color = 0;
            changed = true;
        }
    }
    m_collapsedGroups.erase(group_name);
    if (changed) NotifyChanged(false);
}

void TabManager::CloseTabGroup(const std::wstring& group_name) {
    if (group_name.empty()) return;
    m_collapsedGroups.erase(group_name);
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->group_name == group_name) {
            CloseTab(i);
        }
    }
}


bool TabManager::IsExtensionPopupOpenFor(const std::wstring& ext_id) const {
    return m_extPopupHwnd && IsWindowVisible(m_extPopupHwnd) && m_extPopupId == ext_id;
}

bool TabManager::WasPopupClosedRecentlyFor(const std::wstring& popup_id, uint64_t within_ms) const {
    return !popup_id.empty() && m_lastClosedPopupId == popup_id &&
           ShouldSuppressPopupReopen(GetTickCount64(), m_lastClosedPopupMs, within_ms);
}

void TabManager::DestroyPooledFlyout() {
    if (m_extPopupWebView) {
        if (m_popupMsgTok.value) m_extPopupWebView->remove_WebMessageReceived(m_popupMsgTok);
        if (m_popupNewWinTok.value) m_extPopupWebView->remove_NewWindowRequested(m_popupNewWinTok);
        if (m_popupNavTok.value) m_extPopupWebView->remove_NavigationCompleted(m_popupNavTok);
    }
    if (m_extPopupCtrl) {
        if (m_popupAccelTok.value) m_extPopupCtrl->remove_AcceleratorKeyPressed(m_popupAccelTok);
        m_extPopupCtrl->Close();
        m_extPopupCtrl.Reset();
    }
    m_popupMsgTok = {};
    m_popupAccelTok = {};
    m_popupNewWinTok = {};
    m_popupNavTok = {};
    m_extPopupWebView.Reset();
    if (m_extPopupHwnd) {
        DestroyWindow(m_extPopupHwnd);
        m_extPopupHwnd = nullptr;
    }
    const bool had_popup = !m_extPopupId.empty();
    m_extPopupId.clear();
    m_extPopupRetryUrl.clear();
    m_extPopupIsFlyout = false;
    m_flyoutHidden = false;
    m_flyoutLoaded = false;
    m_flyoutHiddenAtMs = 0;
    if (had_popup) NotifyChanged(false);
}

void TabManager::CloseExtensionPopup() {
    const uint64_t now_close = GetTickCount64();
    if (!m_extPopupId.empty() && !m_flyoutHidden) {
        m_lastClosedPopupId = m_extPopupId;
        m_lastClosedPopupMs = now_close;
    }
    // Fast path: keep toolbar flyout controller pooled & hidden for <10ms re-open
    if (m_extPopupIsFlyout && m_extPopupHwnd && m_extPopupCtrl && m_flyoutLoaded) {
        if (!m_flyoutHidden) {
            m_flyoutHidden = true;
            m_flyoutHiddenAtMs = GetTickCount64();
            m_extPopupCtrl->put_IsVisible(FALSE);
            ShowWindow(m_extPopupHwnd, SW_HIDE);
            if (m_extPopupWebView) {
                ComPtr<ICoreWebView2_3> wv3;
                if (SUCCEEDED(m_extPopupWebView.As(&wv3)) && wv3) {
                    wv3->TrySuspend(nullptr);
                }
            }
            const bool had_popup = !m_extPopupId.empty();
            m_extPopupId.clear();
            if (had_popup) NotifyChanged(false);
        }
        return;
    }
    DestroyPooledFlyout();
}

void TabManager::ResizeExtPopupToContent() {
    if (!m_extPopupHwnd || !m_extPopupWebView) return;
    auto alive = m_alive;
    HWND target_hwnd = m_extPopupHwnd;
    const bool is_flyout = m_extPopupIsFlyout;
    const wchar_t* measure_js = is_flyout
        ? L"(() => {"
          L"  const a = document.getElementById('app');"
          L"  const h = a ? Math.ceil(a.getBoundingClientRect().height) : (document.body ? document.body.scrollHeight : 140);"
          L"  return '304x' + Math.max(92, h);"
          L"})();"
        : L"(() => {"
          L"  const b = document.body, d = document.documentElement;"
          L"  const w = Math.max(b ? b.scrollWidth : 0, d ? d.scrollWidth : 0, 340);"
          L"  const h = Math.max(b ? b.scrollHeight : 0, d ? d.scrollHeight : 0, 260);"
          L"  return w + 'x' + h;"
          L"})();";
    m_extPopupWebView->ExecuteScript(
        measure_js,
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [this, alive, target_hwnd, is_flyout](HRESULT err, LPCWSTR res_json) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(err) || !res_json ||
                    !m_extPopupHwnd || m_extPopupHwnd != target_hwnd) return S_OK;
                std::wstring s(res_json);
                if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') s = s.substr(1, s.size() - 2);
                const size_t x = s.find(L'x');
                if (x == std::wstring::npos) return S_OK;
                try {
                    const float sc = std::clamp(m_extPopupScale, 1.0f, 3.0f);
                    const int min_w = static_cast<int>(std::lround((is_flyout ? 296.0f : 330.0f) * sc));
                    const int max_w = static_cast<int>(std::lround((is_flyout ? 316.0f : 460.0f) * sc));
                    const int min_h = static_cast<int>(std::lround((is_flyout ? 96.0f : 240.0f) * sc));
                    const int max_h = static_cast<int>(std::lround((is_flyout ? 392.0f : 580.0f) * sc));
                    int pw = std::clamp(static_cast<int>(std::lround(std::stoi(s.substr(0, x)) * sc)) + 2, min_w, max_w);
                    int ph = std::clamp(static_cast<int>(std::lround(std::stoi(s.substr(x + 1)) * sc)) + 2, min_h, max_h);
                    POINT anchor{m_extPopupAnchorX, m_extPopupAnchorY};
                    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{sizeof(mi)};
                    int left = m_extPopupAnchorX - pw;
                    int top = m_extPopupAnchorY;
                    if (GetMonitorInfoW(mon, &mi)) {
                        if (left < mi.rcWork.left + 8) left = mi.rcWork.left + 8;
                        if (top + ph > mi.rcWork.bottom - 8) {
                            top = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - ph - 8);
                        }
                    }
                    SetWindowPos(m_extPopupHwnd, HWND_TOPMOST, left, top, pw, ph, SWP_NOACTIVATE);
                    if (m_extPopupCtrl) {
                        RECT rc{1, 1, pw - 1, ph - 1};
                        m_extPopupCtrl->put_Bounds(rc);
                    }
                } catch (...) {}
                return S_OK;
            }).Get());
}

void TabManager::NotifyActiveStorePageInstalled(const std::string& ext_id, const std::wstring& ext_name) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page) return;
    const std::string cur = WideToUtf8(tab->url);
    if (cur.find("chromewebstore.google.com") == std::string::npos &&
        cur.find("microsoftedge.microsoft.com/addons") == std::string::npos) {
        return;
    }
    const std::wstring label = ext_name.empty() ? Utf8ToWide(ext_id) : ext_name;
    const std::wstring script =
        L"(() => {"
        L"  let b = document.getElementById('bb-ext-toast');"
        L"  if (!b) {"
        L"    b = document.createElement('div'); b.id = 'bb-ext-toast';"
        L"    b.style.cssText = 'position:fixed;top:16px;right:16px;z-index:2147483647;background:#0f2922;color:#6ee7b7;border:1px solid #10b981;border-radius:10px;padding:10px 16px;font:600 13px Segoe UI,sans-serif;box-shadow:0 8px 24px rgba(0,0,0,.45)';"
        L"    document.body && document.body.appendChild(b);"
        L"  }"
        L"  b.textContent = '\\u2713 Added to BrowseBai: " + JsEscapeW(label) + L"';"
        L"  setTimeout(() => { if (b && b.parentNode) b.remove(); }, 5000);"
        L"})();";
    tab->webview->ExecuteScript(script.c_str(), nullptr);
}

void TabManager::OpenToolbarFlyout(HINSTANCE hInst, int anchor_right_x, int anchor_top_y,
                                   const std::string& flyout_kind, float dpi_scale) {
    const std::wstring fly_id = L"__flyout:" + Utf8ToWide(flyout_kind);
    if (IsExtensionPopupOpenFor(fly_id) && !m_flyoutHidden) {
        CloseExtensionPopup();
        return;
    }
    if (WasPopupClosedRecentlyFor(fly_id, 260)) {
        m_lastClosedPopupId.clear();
        m_lastClosedPopupMs = 0;
        return;
    }

    // Fast path: reuse warm pooled toolbar flyout (<10ms open, zero WebView2 creation)
    if (m_extPopupIsFlyout && m_extPopupHwnd && m_extPopupCtrl && m_extPopupWebView && m_flyoutLoaded) {
        m_extPopupId = fly_id;
        m_flyoutHidden = false;
        m_flyoutHiddenAtMs = 0;
        {
            ComPtr<ICoreWebView2_3> wv3;
            if (SUCCEEDED(m_extPopupWebView.As(&wv3)) && wv3) {
                wv3->Resume();
            }
        }
        m_extPopupAnchorX = anchor_right_x;
        m_extPopupAnchorY = anchor_top_y;
        m_extPopupScale = dpi_scale;
        m_extPopupOpenedMs = GetTickCount64();

        const int init_w = static_cast<int>(std::lround(304.0f * dpi_scale));
        const int init_h = static_cast<int>(std::lround(196.0f * dpi_scale));
        POINT anchor{anchor_right_x, anchor_top_y};
        HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        int left = anchor_right_x - init_w;
        int top = anchor_top_y;
        if (GetMonitorInfoW(mon, &mi)) {
            if (left < mi.rcWork.left + 8) left = mi.rcWork.left + 8;
            if (top + init_h > mi.rcWork.bottom - 8) {
                top = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - init_h - 8);
            }
        }
        SetWindowPos(m_extPopupHwnd, HWND_TOPMOST, left, top, init_w, init_h, SWP_SHOWWINDOW);
        RECT rc{};
        GetClientRect(m_extPopupHwnd, &rc);
        RECT inner{1, 1, std::max<LONG>(2, rc.right - 1), std::max<LONG>(2, rc.bottom - 1)};
        m_extPopupCtrl->put_Bounds(inner);
        m_extPopupCtrl->put_IsVisible(TRUE);
        SetForegroundWindow(m_extPopupHwnd);
        m_extPopupCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);

        UiPageSnapshot snap = m_snapshotProvider ? m_snapshotProvider() : UiPageSnapshot{};
        const std::wstring script = L"if(window.__bbSetFlyout){window.__bbSetFlyout('" +
                                    Utf8ToWide(flyout_kind) + L"'," +
                                    Utf8ToWide(SerializeSnapshotJson(snap)) + L");}";
        m_extPopupWebView->ExecuteScript(script.c_str(), nullptr);
        ResizeExtPopupToContent();
        SetTimer(m_extPopupHwnd, 91, 90, nullptr);
        NotifyChanged(false);
        return;
    }

    DestroyPooledFlyout();

    if (!m_env) {
        m_pendingExtPopup = {true, hInst, anchor_right_x, anchor_top_y, fly_id, L"", true, L"", flyout_kind, dpi_scale};
        EnsureEnvironmentInitialized();
        return;
    }

    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = ExtPopupWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"BrowseBaiExtPopup";
        RegisterClassExW(&wc);
        s_reg = true;
    }

    m_extPopupId = fly_id;
    m_extPopupIsFlyout = true;
    m_extPopupAnchorX = anchor_right_x;
    m_extPopupAnchorY = anchor_top_y;
    m_extPopupScale = dpi_scale;
    m_extPopupOpenedMs = GetTickCount64();

    const int init_w = static_cast<int>(std::lround(304.0f * dpi_scale));
    const int init_h = static_cast<int>(std::lround(196.0f * dpi_scale));
    POINT anchor{anchor_right_x, anchor_top_y};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int left = anchor_right_x - init_w;
    int top = anchor_top_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (left < mi.rcWork.left + 8) left = mi.rcWork.left + 8;
        if (top + init_h > mi.rcWork.bottom - 8) {
            top = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - init_h - 8);
        }
    }

    m_extPopupHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"BrowseBaiExtPopup", L"",
        WS_POPUP | WS_CLIPCHILDREN,
        left, top, init_w, init_h,
        m_hwnd, nullptr, hInst, this);
    if (!m_extPopupHwnd) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_extPopupHwnd, 20, &dark, sizeof(dark));
    DWORD corner = 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(m_extPopupHwnd, 33, &corner, sizeof(corner));
    ShowWindow(m_extPopupHwnd, SW_SHOW);
    SetForegroundWindow(m_extPopupHwnd);
    NotifyChanged(false);

    UiPageSnapshot snap = m_snapshotProvider ? m_snapshotProvider() : UiPageSnapshot{};
    const std::string html = BuildToolbarFlyoutHtml(flyout_kind, snap);

    auto alive = m_alive;
    HWND popup_hwnd = m_extPopupHwnd;
    m_env->CreateCoreWebView2Controller(
        popup_hwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [this, alive, popup_hwnd, html](HRESULT hr, ICoreWebView2Controller* ctrl) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != popup_hwnd) {
                    if (ctrl) ctrl->Close();
                    return S_OK;
                }
                if (FAILED(hr) || !ctrl) return hr;
                m_extPopupCtrl = ctrl;
                ctrl->get_CoreWebView2(&m_extPopupWebView);
                if (!m_extPopupWebView) return S_OK;

                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    COREWEBVIEW2_COLOR dark_bg{255, 20, 28, 43};
                    ctrl2->put_DefaultBackgroundColor(dark_bg);
                }

                RECT rc{};
                GetClientRect(popup_hwnd, &rc);
                RECT inner{1, 1, std::max<LONG>(2, rc.right - 1), std::max<LONG>(2, rc.bottom - 1)};
                ctrl->put_Bounds(inner);
                ctrl->put_IsVisible(TRUE);
                ctrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);

                m_extPopupWebView->add_WebMessageReceived(
                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !args) return S_OK;
                            LPWSTR msg_raw = nullptr;
                            if (SUCCEEDED(args->TryGetWebMessageAsString(&msg_raw)) && msg_raw) {
                                const std::string msg = WideToUtf8(msg_raw);
                                CoTaskMemFree(msg_raw);
                                if (msg.starts_with("flyout:") && m_onInternalAction) {
                                    const std::string body = msg.substr(7);
                                    const size_t sep = body.find("::");
                                    const std::string act = (sep == std::string::npos) ? body : body.substr(0, sep);
                                    const std::string val = (sep == std::string::npos) ? "" : body.substr(sep + 2);
                                    const bool should_close =
                                        (act == "nav" || act == "open_url" || act == "open_internal" ||
                                         act == "open_ext_popup" || act == "import_bookmarks" ||
                                         act == "jump_tab" || act == "reopen_tab" || act == "pick_download_dir");
                                    if (should_close) {
                                        CloseExtensionPopup();
                                    }
                                    m_onInternalAction(act, val);
                                }
                            }
                            return S_OK;
                        }).Get(), &m_popupMsgTok);

                ctrl->add_AcceleratorKeyPressed(
                    Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                        [this, alive](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            UINT vk = 0;
                            args->get_VirtualKey(&vk);
                            if (vk == VK_ESCAPE) {
                                args->put_Handled(TRUE);
                                PostMessageW(m_extPopupHwnd, WM_CLOSE, 0, 0);
                            }
                            return S_OK;
                        }).Get(), &m_popupAccelTok);

                m_extPopupWebView->add_NavigationCompleted(
                    Callback<ICoreWebView2NavigationCompletedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            m_flyoutLoaded = true;
                            ResizeExtPopupToContent();
                            if (m_extPopupHwnd) SetTimer(m_extPopupHwnd, 91, 140, nullptr);
                            return S_OK;
                        }).Get(), &m_popupNavTok);

                m_extPopupWebView->NavigateToString(Utf8ToWide(html).c_str());
                if (!m_profileNotified) {
                    m_profileNotified = true;
                    if (m_onProfileReady) m_onProfileReady();
                } else if (m_extPopupId == L"__flyout:extensions" && m_onInternalAction) {
                    m_onInternalAction("refresh_extensions_quiet", "");
                }
                return S_OK;
            }).Get());
}

void TabManager::OpenExtensionPopup(HINSTANCE hInst, int anchor_right_x, int anchor_top_y,
                                    const std::wstring& ext_id, const std::wstring& ext_name,
                                    bool ext_enabled, const std::wstring& url, float dpi_scale) {
    if (ext_id.empty()) return;
    if (IsExtensionPopupOpenFor(ext_id)) {
        CloseExtensionPopup();
        DestroyPooledFlyout();
        return;
    }
    if (WasPopupClosedRecentlyFor(ext_id, 260)) {
        m_lastClosedPopupId.clear();
        m_lastClosedPopupMs = 0;
        return;
    }
    DestroyPooledFlyout();

    // If WebView2 hasn't initialized yet (cold launch on Native Start Page), initialize it and queue popup!
    if (!m_env) {
        m_pendingExtPopup = {true, hInst, anchor_right_x, anchor_top_y, ext_id, ext_name, ext_enabled, url, "", dpi_scale};
        EnsureEnvironmentInitialized();
        return;
    }

    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = ExtPopupWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"BrowseBaiExtPopup";
        RegisterClassExW(&wc);
        s_reg = true;
    }

    m_extPopupId = ext_id;
    m_extPopupAnchorX = anchor_right_x;
    m_extPopupAnchorY = anchor_top_y;
    m_extPopupScale = dpi_scale;
    m_extPopupOpenedMs = GetTickCount64();

    const bool has_real_url = !url.empty();
    const int init_w = static_cast<int>(std::lround((has_real_url ? 376.0f : 340.0f) * dpi_scale));
    const int init_h = static_cast<int>(std::lround((has_real_url ? 470.0f : 176.0f) * dpi_scale));
    POINT anchor{anchor_right_x, anchor_top_y};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int left = anchor_right_x - init_w;
    int top = anchor_top_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (left < mi.rcWork.left + 8) left = mi.rcWork.left + 8;
        if (top + init_h > mi.rcWork.bottom - 8) {
            top = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - init_h - 8);
        }
    }

    m_extPopupHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"BrowseBaiExtPopup", L"",
        WS_POPUP | WS_CLIPCHILDREN,
        left, top, init_w, init_h,
        m_hwnd, nullptr, hInst, this);
    if (!m_extPopupHwnd) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_extPopupHwnd, 20, &dark, sizeof(dark));
    DWORD corner = 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(m_extPopupHwnd, 33, &corner, sizeof(corner));
    ShowWindow(m_extPopupHwnd, SW_SHOW);
    SetForegroundWindow(m_extPopupHwnd);
    NotifyChanged(false);

    auto alive = m_alive;
    HWND popup_hwnd = m_extPopupHwnd;
    const std::string accent_hex = std::string(GetAccentPalette(m_config.accent_color).hex);
    const std::string fallback_html = BuildExtensionFallbackPopupHtml(
        WideToUtf8(ext_name), WideToUtf8(ext_id), ext_enabled, accent_hex);

    m_env->CreateCoreWebView2Controller(
        popup_hwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [this, alive, popup_hwnd, ext_id, ext_name, ext_enabled, url, accent_hex, fallback_html](HRESULT hr, ICoreWebView2Controller* ctrl) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != popup_hwnd) {
                    if (ctrl) ctrl->Close();
                    return S_OK;
                }
                if (FAILED(hr) || !ctrl) return hr;
                m_extPopupCtrl = ctrl;
                ctrl->get_CoreWebView2(&m_extPopupWebView);
                if (!m_extPopupWebView) return S_OK;

                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    COREWEBVIEW2_COLOR dark_bg{255, 18, 24, 36};
                    ctrl2->put_DefaultBackgroundColor(dark_bg);
                }

                RECT rc{};
                GetClientRect(popup_hwnd, &rc);
                RECT inner{1, 1, std::max<LONG>(2, rc.right - 1), std::max<LONG>(2, rc.bottom - 1)};
                ctrl->put_Bounds(inner);
                ctrl->put_IsVisible(TRUE);
                ctrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);

                // Handle actions from the BrowseBai Extension Control Card fallback popup
                m_extPopupWebView->add_WebMessageReceived(
                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !args) return S_OK;
                            LPWSTR msg_raw = nullptr;
                            if (SUCCEEDED(args->TryGetWebMessageAsString(&msg_raw)) && msg_raw) {
                                const std::string msg = WideToUtf8(msg_raw);
                                CoTaskMemFree(msg_raw);
                                if (msg.starts_with("ext_popup_toggle:") && m_onInternalAction) {
                                    const std::string rest = msg.substr(17);
                                    const size_t colon = rest.rfind(':');
                                    if (colon != std::string::npos) {
                                        const std::string val = rest.substr(0, colon) + "::" + rest.substr(colon + 1);
                                        CloseExtensionPopup();
                                        m_onInternalAction("toggle_ext", val);
                                    }
                                } else if (msg.starts_with("ext_popup_reload:")) {
                                    const std::wstring target_id = Utf8ToWide(msg.substr(17));
                                    if (!target_id.empty() && m_extPopupWebView) {
                                        const auto launch = FindExtensionLaunchInfo(target_id, L"");
                                        const HWND ph = m_extPopupHwnd;
                                        SoftReloadExtensionById(target_id, [this, alive, ph, launch](bool woke_ok) {
                                            if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != ph || !m_extPopupWebView) return;
                                            if (woke_ok && !launch.url.empty()) {
                                                m_extPopupWebView->Navigate(launch.url.c_str());
                                            }
                                        });
                                    }
                                } else if (msg.starts_with("ext_popup_mgr:") && m_onInternalAction) {
                                    CloseExtensionPopup();
                                    m_onInternalAction("open_internal", std::string(kExtensionsUrl));
                                } else if (msg.starts_with("flyout:") && m_onInternalAction) {
                                    const std::string body = msg.substr(7);
                                    const size_t sep = body.find("::");
                                    const std::string act = (sep == std::string::npos) ? body : body.substr(0, sep);
                                    const std::string val = (sep == std::string::npos) ? "" : body.substr(sep + 2);
                                    const bool should_close =
                                        (act == "nav" || act == "open_url" || act == "open_internal" ||
                                         act == "open_ext_popup" || act == "import_bookmarks" ||
                                         act == "jump_tab" || act == "reopen_tab");
                                    if (should_close) {
                                        CloseExtensionPopup();
                                    }
                                    m_onInternalAction(act, val);
                                }
                            }
                            return S_OK;
                        }).Get(), &m_popupMsgTok);

                // Pressing Escape inside the extension popup closes it cleanly
                ctrl->add_AcceleratorKeyPressed(
                    Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                        [this, alive](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            UINT vk = 0;
                            args->get_VirtualKey(&vk);
                            if (vk == VK_ESCAPE) {
                                args->put_Handled(TRUE);
                                PostMessageW(m_extPopupHwnd, WM_CLOSE, 0, 0);
                            }
                            return S_OK;
                        }).Get(), &m_popupAccelTok);

                // Links opened from inside the extension popup open in a new BrowseBai tab
                m_extPopupWebView->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            LPWSTR uri_raw = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                                std::wstring target(uri_raw);
                                CoTaskMemFree(uri_raw);
                                args->put_Handled(TRUE);
                                CloseExtensionPopup();
                                CreateTab(target, true, false);
                            }
                            return S_OK;
                        }).Get(), &m_popupNewWinTok);

                auto used_fallback = std::make_shared<bool>(url.empty());
                auto retried_wake = std::make_shared<bool>(false);
                m_extPopupWebView->add_NavigationCompleted(
                    Callback<ICoreWebView2NavigationCompletedEventHandler>(
                        [this, alive, popup_hwnd, ext_id, ext_enabled, url, fallback_html, used_fallback, retried_wake](
                            ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            BOOL ok = TRUE;
                            if (args) args->get_IsSuccess(&ok);
                            if (!ok && sender) {
                                COREWEBVIEW2_WEB_ERROR_STATUS err_st{};
                                if (args) args->get_WebErrorStatus(&err_st);
                                if (IsBenignPopupNavError(static_cast<int>(err_st))) {
                                    return S_OK;
                                }
                                if (ShouldRetryExtensionPopupLoad(WideToUtf8(url), ext_enabled, *retried_wake, *used_fallback)) {
                                    *retried_wake = true;
                                    SoftReloadExtensionById(ext_id, [this, alive, popup_hwnd, url, fallback_html, used_fallback](bool woke_ok) {
                                        if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != popup_hwnd || !m_extPopupWebView) {
                                            return;
                                        }
                                        if (woke_ok) {
                                            m_extPopupRetryUrl = url;
                                            SetTimer(popup_hwnd, 92, 100, nullptr);
                                        } else if (!(*used_fallback)) {
                                            *used_fallback = true;
                                            m_extPopupWebView->NavigateToString(Utf8ToWide(fallback_html).c_str());
                                        }
                                    });
                                    return S_OK;
                                }
                                if (!(*used_fallback)) {
                                    *used_fallback = true;
                                    sender->NavigateToString(Utf8ToWide(fallback_html).c_str());
                                    return S_OK;
                                }
                            }
                            ResizeExtPopupToContent();
                            if (m_extPopupHwnd) SetTimer(m_extPopupHwnd, 91, 240, nullptr);
                            return S_OK;
                        }).Get(), &m_popupNavTok);

                if (!m_profileNotified) {
                    m_profileNotified = true;
                    if (m_onProfileReady) m_onProfileReady();
                }
                if (!url.empty()) {
                    if (ShouldDeferExtensionNavigation(WideToUtf8(url), IsExtensionsWaking())) {
                        const std::string loading_html = BuildExtensionLoadingPopupHtml(WideToUtf8(ext_name), accent_hex);
                        m_extPopupWebView->NavigateToString(Utf8ToWide(loading_html).c_str());
                        m_extPopupRetryUrl = url;
                        SetTimer(popup_hwnd, 93, 1500, nullptr);
                        WhenExtensionsReady([this, alive, popup_hwnd, url]() {
                            if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != popup_hwnd || !m_extPopupWebView) return;
                            KillTimer(popup_hwnd, 93);
                            m_extPopupRetryUrl = url;
                            SetTimer(popup_hwnd, 92, 100, nullptr);
                        });
                    } else {
                        m_extPopupWebView->Navigate(url.c_str());
                    }
                } else {
                    m_extPopupWebView->NavigateToString(Utf8ToWide(fallback_html).c_str());
                }
                return S_OK;
            }).Get());
}

LRESULT CALLBACK TabManager::ExtPopupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TabManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<TabManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TabManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            SetDCBrushColor(dc, RGB(18, 24, 36));
            FillRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetDCBrushColor(dc, RGB(43, 53, 72));
            FrameRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            return 1;
        }
        case WM_TIMER:
            if (wp == 91) {
                KillTimer(hwnd, 91);
                self->ResizeExtPopupToContent();
                return 0;
            }
            if (wp == 92 || wp == 93) {
                KillTimer(hwnd, 92);
                KillTimer(hwnd, 93);
                if (self->m_extPopupHwnd == hwnd && self->m_extPopupWebView && !self->m_extPopupRetryUrl.empty()) {
                    const std::wstring target = std::move(self->m_extPopupRetryUrl);
                    self->m_extPopupRetryUrl.clear();
                    self->m_extPopupWebView->Navigate(target.c_str());
                }
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                HWND next_hwnd = reinterpret_cast<HWND>(lp);
                // Never close when focus moves to WebView2's child HWND or during the initial 250ms spawn window
                if (next_hwnd && (next_hwnd == hwnd || IsChild(hwnd, next_hwnd))) {
                    return 0;
                }
                const uint64_t now = GetTickCount64();
                if (now >= self->m_extPopupOpenedMs && (now - self->m_extPopupOpenedMs) < 250ULL) {
                    return 0;
                }
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_CLOSE:
            self->CloseExtensionPopup();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void TabManager::ToggleTabMute(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    auto& tab = m_tabs[index];
    if (!tab->webview) return;
    ComPtr<ICoreWebView2_8> wv8;
    if (SUCCEEDED(tab->webview.As(&wv8)) && wv8) {
        const bool next = !tab->is_muted;
        wv8->put_IsMuted(next ? TRUE : FALSE);
        tab->is_muted = next;
        NotifyChanged(false);
    }
}

bool TabManager::HasAnyAudibleTab() const {
    for (const auto& t : m_tabs) {
        if (t && (t->is_playing_audio || t->is_muted)) return true;
    }
    return false;
}

void TabManager::TriggerActivePictureInPicture() {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page) return;
    tab->webview->ExecuteScript(
        L"(() => {"
        L"  if (document.pictureInPictureElement) { document.exitPictureInPicture().catch(()=>{}); return; }"
        L"  const v = document.querySelector('video');"
        L"  if (v && v.requestPictureInPicture) { v.requestPictureInPicture().catch(()=>{}); }"
        L"})();",
        nullptr);
}

const PendingPermissionPrompt* TabManager::ActivePermissionPrompt() const {
    return m_permQueue.empty() ? nullptr : &m_permQueue.front();
}

void TabManager::ResolvePendingPermission(bool allow, bool remember) {
    if (m_permQueue.empty()) return;
    auto prompt = std::move(m_permQueue.front());
    m_permQueue.erase(m_permQueue.begin());

    if (remember) {
        m_config.site_permissions[MakePermissionKey(prompt.host, prompt.kind)] = allow;
        SaveConfig(m_config);
        PushSnapshotToInternalTabs();
    }
    if (prompt.args) {
        prompt.args->put_State(allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                     : COREWEBVIEW2_PERMISSION_STATE_DENY);
    }
    if (prompt.deferral) {
        prompt.deferral->Complete();
    }
    NotifyChanged(false);
}

void TabManager::ToggleTabPin(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->is_pinned = !m_tabs[index]->is_pinned;
    NotifyChanged(false);
}

void TabManager::DuplicateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    CreateTab(m_tabs[index]->url, true, m_tabs[index]->is_private);
}

void TabManager::CloseOtherTabs(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int keep_id = m_tabs[index]->id;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[i]->id != keep_id && !m_tabs[i]->is_pinned) {
            const int cid = m_tabs[i]->id;
            if (cid == m_splitTabId) m_splitTabId = -1;
            if (!m_tabs[i]->is_private && IsRestorableTabUrl(WideToUtf8(m_tabs[i]->url))) {
                m_closedTabs.push_back(m_tabs[i]->url);
                if (m_closedTabs.size() > 30) m_closedTabs.erase(m_closedTabs.begin());
            }
            RecycleOrCloseController(*m_tabs[i]);
            std::erase(m_mruTabIds, cid);
            m_tabs.erase(m_tabs.begin() + i);
            if (m_onTabClosed) m_onTabClosed(cid);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->id == keep_id) { new_active = i; break; }
    }
    ActivateTab(new_active);
}

void TabManager::CloseTabsToRight(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i > index; --i) {
        if (!m_tabs[i]->is_pinned) {
            const int cid = m_tabs[i]->id;
            if (cid == m_splitTabId) m_splitTabId = -1;
            if (!m_tabs[i]->is_private && IsRestorableTabUrl(WideToUtf8(m_tabs[i]->url))) {
                m_closedTabs.push_back(m_tabs[i]->url);
                if (m_closedTabs.size() > 30) m_closedTabs.erase(m_closedTabs.begin());
            }
            RecycleOrCloseController(*m_tabs[i]);
            std::erase(m_mruTabIds, cid);
            m_tabs.erase(m_tabs.begin() + i);
            if (m_onTabClosed) m_onTabClosed(cid);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = std::min<int>(index, static_cast<int>(m_tabs.size()) - 1);
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->id == active_id) { new_active = i; break; }
    }
    ActivateTab(new_active);
}

void TabManager::AdjustZoom(double delta) {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    const double next_z = ClampZoomFactor(std::round((tab->zoom_factor + delta) * 100.0) / 100.0);
    tab->zoom_factor = next_z;
    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
    m_applyingZoom = true;
    tab->controller->put_ZoomFactor(next_z);
    m_applyingZoom = false;
    if (!tab->is_internal_page && !tab->is_native_start) {
        const std::string host = ExtractHost(WideToUtf8(tab->url));
        if (!host.empty()) {
            const double def_z = ClampDefaultZoom(m_config.default_zoom);
            if (std::abs(next_z - def_z) <= 0.005) {
                m_config.zoom_by_host.erase(host);
            } else {
                m_config.zoom_by_host[host] = next_z;
            }
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::ResetZoom() {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    const double def_z = tab->is_internal_page ? 1.0 : ClampDefaultZoom(m_config.default_zoom);
    tab->zoom_factor = def_z;
    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
    m_applyingZoom = true;
    tab->controller->put_ZoomFactor(def_z);
    m_applyingZoom = false;
    if (!tab->is_internal_page && !tab->is_native_start) {
        const std::string host = ExtractHost(WideToUtf8(tab->url));
        if (!host.empty()) {
            m_config.zoom_by_host.erase(host);
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::SetDefaultZoom(double factor) {
    m_config.default_zoom = ClampDefaultZoom(factor);
    for (auto& tab : m_tabs) {
        if (!tab || !tab->controller || tab->is_internal_page || tab->is_native_start) continue;
        const std::string host = ExtractHost(WideToUtf8(tab->url));
        if (!m_config.zoom_by_host.contains(host)) {
            tab->zoom_factor = m_config.default_zoom;
            tab->suppress_zoom_until_ms = GetTickCount64() + 350;
            m_applyingZoom = true;
            tab->controller->put_ZoomFactor(tab->zoom_factor);
            m_applyingZoom = false;
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::ClearSiteZoom(const std::string& host) {
    if (host.empty()) return;
    m_config.zoom_by_host.erase(host);
    const double def_z = ClampDefaultZoom(m_config.default_zoom);
    for (auto& tab : m_tabs) {
        if (!tab || !tab->controller || tab->is_internal_page || tab->is_native_start) continue;
        if (ExtractHost(WideToUtf8(tab->url)) == host) {
            tab->zoom_factor = def_z;
            tab->suppress_zoom_until_ms = GetTickCount64() + 350;
            m_applyingZoom = true;
            tab->controller->put_ZoomFactor(def_z);
            m_applyingZoom = false;
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

double TabManager::ActiveZoomFactor() const {
    const auto* tab = ActiveTab();
    return tab ? tab->zoom_factor : 1.0;
}

bool TabManager::IsActiveTabBookmarked() const {
    const auto* tab = ActiveTab();
    if (!tab || !IsRestorableTabUrl(WideToUtf8(tab->url))) return false;
    for (const auto& bm : m_config.bookmarks) {
        if (bm.url == tab->url) return true;
    }
    return false;
}

bool TabManager::ToggleActiveTabBookmark() {
    const auto* tab = ActiveTab();
    if (!tab || !IsRestorableTabUrl(WideToUtf8(tab->url))) return false;
    auto it = std::find_if(m_config.bookmarks.begin(), m_config.bookmarks.end(),
                           [&](const BookmarkItem& b) { return b.url == tab->url; });
    if (it != m_config.bookmarks.end()) {
        m_config.bookmarks.erase(it);
    } else {
        m_config.bookmarks.push_back({tab->title, tab->url});
    }
    SaveConfig(m_config);
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    return true;
}

const DownloadItem* TabManager::LatestDownload() const {
    return m_downloads.empty() ? nullptr : m_downloads.back().get();
}

void TabManager::ToggleDownloadPauseById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d || !d->op) return;
    if (d->status == DownloadStatus::InProgress) {
        if (SUCCEEDED(d->op->Pause())) {
            d->status = DownloadStatus::Paused;
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
        }
    } else if (d->status == DownloadStatus::Paused) {
        if (SUCCEEDED(d->op->Resume())) {
            d->status = DownloadStatus::InProgress;
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
        }
    }
}

bool TabManager::RetryDownloadById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d) return false;
    if (d->op) {
        BOOL can_resume = FALSE;
        if (SUCCEEDED(d->op->get_CanResume(&can_resume)) && can_resume) {
            if (SUCCEEDED(d->op->Resume())) {
                d->status = DownloadStatus::InProgress;
                d->speed_sample_ms = GetTickCount64();
                d->speed_sample_bytes = d->bytes_received;
                NotifyChanged(false);
                PushSnapshotToInternalTabs();
                return true;
            }
        }
    }
    if (d->url.empty()) return false;
    const std::wstring retry_url = d->url;
    CreateTab(retry_url, false, false, false);
    return true;
}

void TabManager::ShowPrintDialog() {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview) return;
    ComPtr<ICoreWebView2_16> wv16;
    if (SUCCEEDED(tab->webview.As(&wv16)) && wv16) {
        wv16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
    } else {
        tab->webview->ExecuteScript(L"window.print();", nullptr);
    }
}

void TabManager::ViewPageSource() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page) return;
    const std::string u = WideToUtf8(tab->url);
    if (u.starts_with("http://") || u.starts_with("https://")) {
        CreateTab(L"view-source:" + tab->url, true, tab->is_private);
    }
}

void TabManager::OpenDownloadFileById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (d && !d->save_path.empty()) {
        ShellExecuteW(nullptr, L"open", d->save_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void TabManager::OpenDownloadFolderById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (d && !d->save_path.empty()) {
        std::wstring arg = L"/select,\"" + d->save_path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void TabManager::DismissDownloadById(int dl_id) {
    auto it = std::find_if(m_downloads.begin(), m_downloads.end(),
                           [&](const auto& ptr) { return ptr->id == dl_id; });
    if (it == m_downloads.end()) return;
    auto& d = *it;
    UnregisterDownloadTokens(*d);
    if (d->op && (d->status == DownloadStatus::InProgress || d->status == DownloadStatus::Paused)) {
        d->op->Cancel();
    }
    const std::wstring rem_path = d->save_path;
    m_downloads.erase(it);
    if (!rem_path.empty()) {
        auto sit = std::remove_if(m_config.saved_downloads.begin(), m_config.saved_downloads.end(),
                                  [&](const SavedDownloadItem& s) { return s.save_path == rem_path; });
        if (sit != m_config.saved_downloads.end()) {
            m_config.saved_downloads.erase(sit, m_config.saved_downloads.end());
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::SaveSessionTabs() {
    m_config.session_tabs.clear();
    if (!m_config.restore_session) return;
    m_config.session_tabs.reserve(m_tabs.size());
    for (const auto& tab : m_tabs) {
        if (!tab->is_private && IsRestorableTabUrl(WideToUtf8(tab->url))) {
            m_config.session_tabs.push_back(tab->url);
        }
    }
}

void TabManager::ClearBrowsingDataNow(std::function<void(bool ok)> on_done) {
    auto profile2 = GetActiveProfile2();
    if (!profile2) {
        if (on_done) on_done(false);
        return;
    }
    const auto kinds = static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(
        COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES |
        COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE |
        COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_DOM_STORAGE |
        COREWEBVIEW2_BROWSING_DATA_KINDS_DOWNLOAD_HISTORY);
    auto alive = m_alive;
    profile2->ClearBrowsingData(
        kinds,
        Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>(
            [alive, on_done](HRESULT err) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (on_done) on_done(SUCCEEDED(err));
                return S_OK;
            }).Get());
}

ComPtr<ICoreWebView2Profile> TabManager::GetActiveProfile() const {
    auto extract_profile = [](ICoreWebView2* wv) -> ComPtr<ICoreWebView2Profile> {
        if (!wv) return nullptr;
        ComPtr<ICoreWebView2_13> wv13;
        if (FAILED(wv->QueryInterface(IID_PPV_ARGS(&wv13))) || !wv13) return nullptr;
        ComPtr<ICoreWebView2Profile> profile;
        if (FAILED(wv13->get_Profile(&profile))) return nullptr;
        return profile;
    };

    if (const auto* tab = ActiveTab(); tab && tab->webview) {
        if (auto p = extract_profile(tab->webview.Get())) return p;
    }
    for (const auto& t : m_tabs) {
        if (t && t->webview) {
            if (auto p = extract_profile(t->webview.Get())) return p;
        }
    }
    if (m_pooledWebView) {
        if (auto p = extract_profile(m_pooledWebView.Get())) return p;
    }
    if (m_extPopupWebView) {
        if (auto p = extract_profile(m_extPopupWebView.Get())) return p;
    }
    return nullptr;
}

ComPtr<ICoreWebView2Profile7> TabManager::GetActiveProfile7() const {
    auto profile = GetActiveProfile();
    if (!profile) return nullptr;
    ComPtr<ICoreWebView2Profile7> profile7;
    if (FAILED(profile.As(&profile7))) return nullptr;
    return profile7;
}

ComPtr<ICoreWebView2Profile2> TabManager::GetActiveProfile2() const {
    auto profile = GetActiveProfile();
    if (!profile) return nullptr;
    ComPtr<ICoreWebView2Profile2> profile2;
    if (FAILED(profile.As(&profile2))) return nullptr;
    return profile2;
}

void TabManager::InstallExtensionFromFolder(
    const std::filesystem::path& folder_path,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready yet.");
        return;
    }

    const auto manifest_dir = FindManifestFolder(folder_path);
    if (manifest_dir.empty()) {
        if (on_done) on_done(false, L"No manifest.json found in the selected extension folder.");
        return;
    }

    const auto clean_dir = PrepareCleanExtensionFolder(manifest_dir);
    auto alive = m_alive;
    profile7->AddBrowserExtension(
        clean_dir.c_str(),
        Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
            [alive, on_done](HRESULT err, ICoreWebView2BrowserExtension* ext) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ext) {
                    LPWSTR name_raw = nullptr;
                    ext->get_Name(&name_raw);
                    std::wstring name = (name_raw && name_raw[0]) ? name_raw : L"Extension";
                    if (name_raw) CoTaskMemFree(name_raw);
                    if (on_done) {
                        on_done(true, L"Enabled extension: " + name + L". Reload open tabs to activate.");
                    }
                } else {
                    if (on_done) {
                        on_done(false, L"Failed to install extension (HRESULT " + std::to_wstring(err) + L").");
                    }
                }
                return S_OK;
            }).Get());
}

void TabManager::GetInstalledExtensions(std::function<void(std::vector<ExtensionInfo>)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done({});
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                std::vector<ExtensionInfo> out;
                if (SUCCEEDED(err) && list) {
                    UINT count = 0;
                    list->get_Count(&count);
                    for (UINT i = 0; i < count; ++i) {
                        ComPtr<ICoreWebView2BrowserExtension> ext;
                        if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                            ExtensionInfo info;
                            LPWSTR id_raw = nullptr, name_raw = nullptr;
                            BOOL enabled = TRUE;
                            ext->get_Id(&id_raw);
                            ext->get_Name(&name_raw);
                            ext->get_IsEnabled(&enabled);
                            if (id_raw) { info.id = id_raw; CoTaskMemFree(id_raw); }
                            if (name_raw) { info.name = name_raw; CoTaskMemFree(name_raw); }
                            info.enabled = (enabled == TRUE);
                            out.push_back(std::move(info));
                        }
                    }
                }
                if (on_done) on_done(std::move(out));
                return S_OK;
            }).Get());
}

void TabManager::SetExtensionEnabledById(
    const std::wstring& ext_id, bool enable,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready.");
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, enable, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false, L"Could not query installed extensions.");
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Enable(
                                enable ? TRUE : FALSE,
                                Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                    [alive, enable, on_done](HRESULT en_err) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (on_done) {
                                            on_done(SUCCEEDED(en_err),
                                                    SUCCEEDED(en_err)
                                                        ? (enable ? L"Extension enabled." : L"Extension disabled.")
                                                        : L"Failed to update extension state.");
                                        }
                                        return S_OK;
                                    }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false, L"Extension not found.");
                return S_OK;
            }).Get());
}

void TabManager::MarkExtensionsStartupComplete() {
    if (m_extensionsStartupReady) return;
    m_extensionsStartupReady = true;
    if (!m_extensionsWaking) {
        auto waiters = std::move(m_onExtensionsReady);
        m_onExtensionsReady.clear();
        for (auto& cb : waiters) {
            if (cb) cb();
        }
    }
}

void TabManager::WhenExtensionsReady(std::function<void()> cb) {
    if (!cb) return;
    if (!IsExtensionsWaking()) {
        cb();
        return;
    }
    m_onExtensionsReady.push_back(std::move(cb));
}

void TabManager::SoftReloadExtensionById(
    const std::wstring& ext_id,
    std::function<void(bool ok)> on_done) {
    if (m_extensionsWaking) {
        // Avoid colliding Enable(FALSE)/Enable(TRUE) calls: wait for active startup wake cycle to finish
        WhenExtensionsReady([on_done]() {
            if (on_done) on_done(true);
        });
        return;
    }
    auto profile7 = GetActiveProfile7();
    if (!profile7 || ext_id.empty()) {
        if (on_done) on_done(false);
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false);
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Enable(
                                FALSE,
                                Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                    [alive, ext, on_done](HRESULT dis_err) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (FAILED(dis_err)) {
                                            if (on_done) on_done(false);
                                            return S_OK;
                                        }
                                        ext->Enable(
                                            TRUE,
                                            Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                                [alive, on_done](HRESULT en_err) -> HRESULT {
                                                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                                                    if (on_done) on_done(SUCCEEDED(en_err));
                                                    return S_OK;
                                                }).Get());
                                        return S_OK;
                                    }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false);
                return S_OK;
            }).Get());
}

void TabManager::WakeEnabledExtensions(std::function<void(int woke_count)> on_done) {
    if (m_extensionsWaking) {
        if (on_done) {
            WhenExtensionsReady([on_done]() { on_done(0); });
        }
        return;
    }
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        MarkExtensionsStartupComplete();
        if (on_done) on_done(0);
        return;
    }

    m_extensionsWaking = true;
    auto finish_wake = [this, on_done](int woke) {
        m_extensionsWaking = false;
        m_extensionsStartupReady = true;
        auto waiters = std::move(m_onExtensionsReady);
        m_onExtensionsReady.clear();
        for (auto& cb : waiters) {
            if (cb) cb();
        }
        if (on_done) on_done(woke);
    };

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, finish_wake](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    finish_wake(0);
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                std::vector<ComPtr<ICoreWebView2BrowserExtension>> enabled_exts;
                enabled_exts.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        BOOL is_en = FALSE;
                        if (SUCCEEDED(ext->get_IsEnabled(&is_en)) && is_en == TRUE) {
                            enabled_exts.push_back(ext);
                        }
                    }
                }
                if (enabled_exts.empty()) {
                    finish_wake(0);
                    return S_OK;
                }

                struct WakeState {
                    int remaining = 0;
                    int woke = 0;
                };
                auto st = std::make_shared<WakeState>();
                st->remaining = static_cast<int>(enabled_exts.size());

                for (auto& ext : enabled_exts) {
                    ext->Enable(
                        FALSE,
                        Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                            [alive, ext, st, finish_wake](HRESULT dis_err) -> HRESULT {
                                if (!alive->load(std::memory_order_acquire)) return S_OK;
                                if (FAILED(dis_err)) {
                                    if (--st->remaining == 0) finish_wake(st->woke);
                                    return S_OK;
                                }
                                ext->Enable(
                                    TRUE,
                                    Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                        [alive, st, finish_wake](HRESULT en_err) -> HRESULT {
                                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                                            if (SUCCEEDED(en_err)) ++st->woke;
                                            if (--st->remaining == 0) finish_wake(st->woke);
                                            return S_OK;
                                        }).Get());
                                return S_OK;
                            }).Get());
                }
                return S_OK;
            }).Get());
}

void TabManager::RemoveExtensionById(
    const std::wstring& ext_id,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready.");
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false, L"Could not query installed extensions.");
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Remove(Callback<ICoreWebView2BrowserExtensionRemoveCompletedHandler>(
                                [alive, on_done](HRESULT rem_err) -> HRESULT {
                                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                                    if (on_done) {
                                        on_done(SUCCEEDED(rem_err),
                                                SUCCEEDED(rem_err) ? L"Extension removed." : L"Failed to remove extension.");
                                    }
                                    return S_OK;
                                }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false, L"Extension not found.");
                return S_OK;
            }).Get());
}

BrowserTab* TabManager::FindTabById(int tab_id) {
    for (auto& tab : m_tabs) {
        if (tab->id == tab_id) return tab.get();
    }
    return nullptr;
}

DownloadItem* TabManager::FindDownloadById(int dl_id) {
    for (auto& d : m_downloads) {
        if (d->id == dl_id) return d.get();
    }
    return nullptr;
}

BrowserTab* TabManager::ActiveTab() {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

const BrowserTab* TabManager::ActiveTab() const {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

size_t TabManager::SuspendedTabCount() const {
    size_t count = 0;
    for (const auto& t : m_tabs) {
        if (t && t->is_suspended && !t->is_discarded) ++count;
    }
    return count;
}

size_t TabManager::DiscardedTabCount() const {
    size_t count = 0;
    for (const auto& t : m_tabs) {
        if (t && t->is_discarded) ++count;
    }
    return count;
}

void TabManager::NotifyChanged(bool sync_url_bar) {
    if (m_onStateChanged) {
        m_onStateChanged(sync_url_bar);
    }
}


bool TabManager::IsTabProtectedFromSleep(const BrowserTab* tab) const {
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = !tab->cached_page_host.empty() ? tab->cached_page_host : ExtractHost(WideToUtf8(tab->url));
    return IsHostProtectedFromSleep(host, m_config.never_sleep_sites);
}

bool TabManager::IsActiveSiteProtected() const {
    return IsTabProtectedFromSleep(ActiveTab());
}

bool TabManager::ToggleSiteProtectedForTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return false;
    const auto& tab = m_tabs[static_cast<size_t>(index)];
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = NormalizeProtectedHost(WideToUtf8(tab->url));
    if (host.empty()) return false;
    m_config.never_sleep_customized = true;
    bool now_protected = false;
    if (m_config.never_sleep_sites.contains(host)) {
        m_config.never_sleep_sites.erase(host);
        now_protected = false;
    } else {
        m_config.never_sleep_sites.insert(host);
        now_protected = true;
        if (tab->webview) {
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
            }
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    return now_protected;
}

bool TabManager::SleepTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return false;
    if (index == m_activeIndex) return false;
    auto& tab = m_tabs[static_cast<size_t>(index)];
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended) return false;
    ComPtr<ICoreWebView2_19> wv19;
    if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
        wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
    }
    ComPtr<ICoreWebView2_3> wv3;
    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
        auto alive = m_alive;
        const int tid = tab->id;
        wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
            [this, alive, tid](HRESULT err, BOOL ok) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ok) {
                    if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t) {
                        t->is_suspended = true;
                        NotifyChanged(false);
                        PushSnapshotToInternalTabs();
                    }
                }
                return S_OK;
            }).Get());
        return true;
    }
    return false;
}


void TabManager::SyncAdShieldForTab(BrowserTab& tab) {
    const bool whitelisted = !tab.cached_page_host.empty() && m_config.shield_whitelist.contains(tab.cached_page_host);
    const bool want = m_config.ad_shield_enabled && !tab.is_internal_page && !tab.is_native_start && !whitelisted;
    ApplyAdShieldFilters(tab, want);
}

void TabManager::HandleBrowserProcessCrash() {
    ReleaseSharedEnvironment();
    m_env.Reset();
    m_envReady = false;
    m_envInitializing = false;
    m_browserPid = 0;
    DestroyPooledFlyout();
    EvictStalePooledController(true);
    for (auto& tab : m_tabs) {
        if (!tab) continue;
        tab->tokens = {};
        tab->ad_filter_attached = false;
        tab->controller.Reset();
        tab->webview.Reset();
        if (!tab->is_native_start) {
            tab->is_discarded = true;
            tab->is_suspended = false;
        }
    }
    if (auto* act = ActiveTab(); act && !act->is_native_start) {
        act->is_discarded = false;
        EnsureEnvironmentInitialized();
    }
    NotifyChanged(true);
    PushSnapshotToInternalTabs();
}

std::unique_ptr<BrowserTab> TabManager::DetachTab(int index) {
    if (m_tabs.size() <= 1 || index < 0 || index >= static_cast<int>(m_tabs.size())) return nullptr;
    auto tab = std::move(m_tabs[static_cast<size_t>(index)]);
    if (!tab) return nullptr;
    const int old_id = tab->id;
    const bool was_fs = tab->contains_fullscreen;
    if (old_id == m_splitTabId) m_splitTabId = -1;
    ApplyAdShieldFilters(*tab, false);
    UnregisterTabTokens(*tab);
    if (tab->controller) {
        tab->controller->put_IsVisible(FALSE);
    }
    std::erase(m_mruTabIds, old_id);
    m_tabs.erase(m_tabs.begin() + index);
    if (m_onTabClosed) m_onTabClosed(old_id);
    if (was_fs && m_onFullscreenChanged) m_onFullscreenChanged(false);
    m_activeIndex = ComputeActiveIndexAfterClose(m_activeIndex, index, static_cast<int>(m_tabs.size()));
    if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_tabs.size())) {
        ActivateTab(m_activeIndex);
    }
    return tab;
}

int TabManager::AdoptTab(std::unique_ptr<BrowserTab> tab) {
    if (!tab) return -1;
    tab->id = m_nextTabId++;
    tab->parent_tab_id = -1;
    tab->last_active_ms = GetTickCount64();
    const int new_id = tab->id;
    ComPtr<ICoreWebView2Controller> live_ctrl = tab->controller;
    m_tabs.push_back(std::move(tab));
    const int idx = static_cast<int>(m_tabs.size()) - 1;
    m_activeIndex = idx;
    m_mruTabIds.push_back(new_id);
    if (live_ctrl) {
        live_ctrl->put_ParentWindow(m_hwnd);
        ConfigureAttachedController(new_id, live_ctrl.Get(), true);
        live_ctrl->put_IsVisible(TRUE);
        LayoutVisibleControllers();
    } else if (!m_tabs[static_cast<size_t>(idx)]->is_native_start) {
        if (m_envReady) AttachWebViewToTab(new_id);
        else EnsureEnvironmentInitialized();
    }
    NotifyChanged(true);
    return new_id;
}

void TabManager::ApplyDecodedFavicon(int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra) {
    BrowserTab* t = FindTabById(tab_id);
    if (!t || w == 0 || h == 0 || bgra.empty()) return;
    t->favicon.width = w;
    t->favicon.height = h;
    t->favicon.bgra = std::move(bgra);
    t->favicon.generation = ++m_faviconGen;
    NotifyChanged(false);
}

bool TabManager::HasProtectedOrAudibleLiveTab() const {
    for (const auto& t : m_tabs) {
        if (!t || t->is_suspended || t->is_discarded || !t->webview) continue;
        if (t->is_playing_audio || IsTabProtectedFromSleep(t.get())) return true;
    }
    return false;
}

std::vector<UiProcessEntry> TabManager::CollectProcessList() const {
    std::vector<UiProcessEntry> out;
    auto read_mb = [](DWORD pid) -> uint64_t {
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) return 0;
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        uint64_t mb = 0;
        if (K32GetProcessMemoryInfo(hp, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            mb = static_cast<uint64_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
        }
        CloseHandle(hp);
        return mb;
    };
    {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        uint64_t host_mb = 0;
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            host_mb = static_cast<uint64_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
        }
        out.push_back({static_cast<uint32_t>(GetCurrentProcessId()), "BrowseBai Host", host_mb, false});
    }
    if (!m_env) return out;
    ComPtr<ICoreWebView2Environment8> env8;
    if (FAILED(m_env.As(&env8)) || !env8) return out;
    ComPtr<ICoreWebView2ProcessInfoCollection> infos;
    if (FAILED(env8->GetProcessInfos(&infos)) || !infos) return out;
    UINT32 count = 0;
    if (FAILED(infos->get_Count(&count))) return out;
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<ICoreWebView2ProcessInfo> info;
        if (FAILED(infos->GetValueAtIndex(i, &info)) || !info) continue;
        COREWEBVIEW2_PROCESS_KIND kind{};
        INT32 pid = 0;
        if (SUCCEEDED(info->get_Kind(&kind)) && SUCCEEDED(info->get_ProcessId(&pid)) && pid > 0) {
            const int kcode = static_cast<int>(kind);
            const bool can_kill = (kind != COREWEBVIEW2_PROCESS_KIND_BROWSER);
            out.push_back({
                static_cast<uint32_t>(pid),
                std::string(FormatProcessKindLabel(kcode)),
                read_mb(static_cast<DWORD>(pid)),
                can_kill
            });
        }
    }
    return out;
}

bool TabManager::TerminateProcessByPid(uint32_t pid) {
    if (pid == 0 || pid == GetCurrentProcessId() || pid == m_browserPid) return false;
    bool is_owned = false;
    if (m_env) {
        ComPtr<ICoreWebView2Environment8> env8;
        ComPtr<ICoreWebView2ProcessInfoCollection> infos;
        if (SUCCEEDED(m_env.As(&env8)) && env8 && SUCCEEDED(env8->GetProcessInfos(&infos)) && infos) {
            UINT32 count = 0;
            if (SUCCEEDED(infos->get_Count(&count))) {
                for (UINT32 i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2ProcessInfo> info;
                    INT32 p = 0;
                    COREWEBVIEW2_PROCESS_KIND k{};
                    if (SUCCEEDED(infos->GetValueAtIndex(i, &info)) && info &&
                        SUCCEEDED(info->get_ProcessId(&p)) && SUCCEEDED(info->get_Kind(&k)) &&
                        static_cast<uint32_t>(p) == pid && k != COREWEBVIEW2_PROCESS_KIND_BROWSER) {
                        is_owned = true;
                        break;
                    }
                }
            }
        }
    }
    if (!is_owned) return false;
    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!hp) return false;
    const BOOL ok = TerminateProcess(hp, 1);
    CloseHandle(hp);
    return ok != FALSE;
}

} // namespace browsebai
