#include "tab_manager.hpp"
#include "chrome_layout.hpp"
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
#include <cstdio>
#include <fstream>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {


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
    bool ultralight = false;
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
    const bool is_ul = GetSharedWebViewEnv().ultralight;
    const std::wstring browser_args = Utf8ToWide(std::string(DefaultWebView2BrowserArgs(is_ul)));
    options->put_AdditionalBrowserArguments(browser_args.c_str());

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

std::string TabHostUtf8(const BrowserTab& tab) {
    return !tab.cached_page_host.empty() ? tab.cached_page_host : ExtractHost(WideToUtf8(tab.url));
}

TabManager::TabManager(HWND parent_hwnd, AppConfig& config, const std::string& profile_name)
    : m_hwnd(parent_hwnd),
      m_config(config),
      m_profileName(NormalizeProfileName(profile_name)),
      m_alive(std::make_shared<std::atomic<bool>>(true)) {
    const uint64_t seed = GetTickCount64() ^
        (static_cast<uint64_t>(GetCurrentProcessId()) << 17) ^
        reinterpret_cast<uintptr_t>(this);
    char nbuf[24]{};
    std::snprintf(nbuf, sizeof(nbuf), "%016llx", static_cast<unsigned long long>(seed));
    m_previewNonce = nbuf;
}

TabManager::~TabManager() {
    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }
    m_snapshotPending = false;
    if (m_hwnd) KillTimer(m_hwnd, kSnapshotFlushTimerId);
    CloseLinkPreviewModal();
    DestroyPooledFlyout();
    EvictStalePooledController(true);
    m_cachedSeenOkResp.Reset();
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
    m_tabsById.clear();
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
        if (tab.tokens.find_idx.value || tab.tokens.find_cnt.value) {
            ComPtr<ICoreWebView2_28> wv28;
            ComPtr<ICoreWebView2Find> finder;
            if (SUCCEEDED(tab.webview.As(&wv28)) && wv28 && SUCCEEDED(wv28->get_Find(&finder)) && finder) {
                if (tab.tokens.find_idx.value) finder->remove_ActiveMatchIndexChanged(tab.tokens.find_idx);
                if (tab.tokens.find_cnt.value) finder->remove_MatchCountChanged(tab.tokens.find_cnt);
            }
        }
        if (!tab.helper_script_id.empty()) {
            tab.webview->RemoveScriptToExecuteOnDocumentCreated(tab.helper_script_id.c_str());
        }
    }
    tab.helper_script_id.clear();
    tab.find_events_wired = false;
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
        ApplyBackgroundEcoQoS(false);
        PrewarmPooledController();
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
    if (IsInternalPageUrlWide(tab->url)) {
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
    m_tabsById[tab_id] = tab.get();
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
    m_tabsById.erase(closed_id);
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
            bool resumed_now = false;
            if (tab->is_suspended || tab->is_discarded) {
                tab->is_suspended = false;
                tab->is_discarded = false;
                if (tab->webview) {
                    ComPtr<ICoreWebView2_3> wv3;
                    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3 && SUCCEEDED(wv3->Resume())) {
                        tab->low_mem_target = false;
                        resumed_now = true;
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
            if (tab->webview && !resumed_now && tab->low_mem_target) {
                ComPtr<ICoreWebView2_19> wv19;
                if (SUCCEEDED(tab->webview.As(&wv19)) && wv19 &&
                    SUCCEEDED(wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL))) {
                    tab->low_mem_target = false;
                }
            }
        } else if (tab->webview && !tab->low_mem_target &&
                   ShouldApplyLowMemTargetToBgTab(false, tab->is_suspended, tab->is_discarded,
                                                  tab->is_playing_audio, tab->is_pinned,
                                                  IsTabProtectedFromSleep(tab.get()))) {
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19 &&
                SUCCEEDED(wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW))) {
                tab->low_mem_target = true;
            }
        }
    }
    LayoutVisibleControllers();
    if (auto* act = ActiveTab()) {
        if (act->is_internal_page && act->snapshot_dirty && act->webview) {
            act->snapshot_dirty = false;
            PushSnapshotToInternalTabs(true);
        } else if (act->controller && !act->is_native_start && !act->is_internal_page) {
            act->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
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
    // Prevent Edge WebView2 default Balanced Tracking Prevention from blocking cross-site
    // Google/YouTube Premium auth cookies when switching Wi-Fi / WLAN providers.
    ComPtr<ICoreWebView2Profile3> profile3;
    if (SUCCEEDED(profile.As(&profile3)) && profile3) {
        profile3->put_PreferredTrackingPreventionLevel(COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_NONE);
    }

}

void TabManager::ApplyChromeTheme() {
    auto apply_ctrl_bg = [](ICoreWebView2Controller* ctrl, uint32_t rgb) {
        if (!ctrl) return;
        ComPtr<ICoreWebView2Controller2> ctrl2;
        if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
            COREWEBVIEW2_COLOR bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
            ctrl2->put_DefaultBackgroundColor(bg);
        }
    };
    const uint32_t tab_rgb = ResolveWebViewBgRgb(m_config.chrome_theme, false);
    const uint32_t fly_rgb = ResolveWebViewBgRgb(m_config.chrome_theme, true);
    for (auto& tab : m_tabs) {
        if (tab && tab->controller) apply_ctrl_bg(tab->controller.Get(), tab_rgb);
    }
    apply_ctrl_bg(m_pooledCtrl.Get(), tab_rgb);
    apply_ctrl_bg(m_extPopupCtrl.Get(), fly_rgb);
    apply_ctrl_bg(m_previewCtrl.Get(), tab_rgb);
    if (m_extPopupHwnd && IsWindowVisible(m_extPopupHwnd)) InvalidateRect(m_extPopupHwnd, nullptr, TRUE);
    if (m_previewHwnd && IsWindowVisible(m_previewHwnd)) InvalidateRect(m_previewHwnd, nullptr, TRUE);
}

void TabManager::ApplyProfilePreferences() {
    bool applied_default = false;
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview) continue;
        if (!tab->is_private) {
            if (applied_default) continue;
            applied_default = true;
        }
        ApplyProfileSettingsToTab(tab->webview.Get());
    }
    if (applied_default) m_profilePrefsApplied = true;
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
    const bool host_minimized = (m_hwnd && IsIconic(m_hwnd));
    const bool flyout_live = (!host_minimized && m_extPopupIsFlyout && !m_flyoutHidden &&
                              m_extPopupHwnd && IsWindowVisible(m_extPopupHwnd) && m_extPopupWebView != nullptr);
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    bool has_visible_target = flyout_live;
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || !tab->is_internal_page) continue;
        const bool is_visible = !host_minimized &&
                                ((tab->id == active_id) || (m_splitTabId != -1 && tab->id == m_splitTabId));
        if (ShouldPushSnapshotToTab(true, is_visible)) {
            has_visible_target = true;
        } else {
            tab->snapshot_dirty = true;
        }
    }
    if (!has_visible_target) return;

    const uint64_t now = GetTickCount64();
    if (ShouldThrottleSnapshotPush(now, m_lastSnapshotPushMs, force)) {
        if (!m_snapshotPending && m_hwnd) {
            m_snapshotPending = true;
            SetTimer(m_hwnd, kSnapshotFlushTimerId, 160, nullptr);
        }
        return;
    }
    m_snapshotPending = false;
    if (m_hwnd) KillTimer(m_hwnd, kSnapshotFlushTimerId);
    m_lastSnapshotPushMs = now;

    const std::wstring script = L"if(window.__bbUpdate){window.__bbUpdate(" +
                                Utf8ToWide(SerializeSnapshotJson(m_snapshotProvider())) + L");}";
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || !tab->is_internal_page) continue;
        const bool is_visible = (tab->id == active_id) || (m_splitTabId != -1 && tab->id == m_splitTabId);
        if (ShouldPushSnapshotToTab(true, is_visible)) {
            tab->snapshot_dirty = false;
            tab->webview->ExecuteScript(script.c_str(), nullptr);
        }
    }
    if (flyout_live) {
        m_extPopupWebView->ExecuteScript(script.c_str(), nullptr);
    }
}

void TabManager::FlushPendingSnapshot() {
    if (!m_snapshotPending) return;
    m_snapshotPending = false;
    PushSnapshotToInternalTabs(true);
}

HRESULT TabManager::CreateControllerForProfile(HWND target_hwnd, bool is_private,
                                               ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler) {
    if (!m_env || !handler) return E_POINTER;
    if (is_private || !m_profileName.empty()) {
        ComPtr<ICoreWebView2Environment10> env10;
        if (SUCCEEDED(m_env.As(&env10)) && env10) {
            ComPtr<ICoreWebView2ControllerOptions> opts;
            if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&opts)) && opts) {
                if (!m_profileName.empty()) {
                    const std::wstring pw = Utf8ToWide(m_profileName);
                    if (FAILED(opts->put_ProfileName(pw.c_str()))) {
                        return E_INVALIDARG;
                    }
                }
                if (is_private) {
                    opts->put_IsInPrivateModeEnabled(TRUE);
                }
                return env10->CreateCoreWebView2ControllerWithOptions(target_hwnd, opts.Get(), handler);
            }
        }
    }
    return m_env->CreateCoreWebView2Controller(target_hwnd, handler);
}

bool TabManager::DeleteCurrentProfile() {
    if (m_profileName.empty()) return false;
    for (const auto& t : m_tabs) {
        if (!t || !t->webview || t->is_private) continue;
        ComPtr<ICoreWebView2_13> wv13;
        ComPtr<ICoreWebView2Profile> prof;
        ComPtr<ICoreWebView2Profile8> prof8;
        if (SUCCEEDED(t->webview.As(&wv13)) && wv13 &&
            SUCCEEDED(wv13->get_Profile(&prof)) && prof &&
            SUCCEEDED(prof.As(&prof8)) && prof8) {
            return SUCCEEDED(prof8->Delete());
        }
    }
    return false;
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
    // Narrow URL globs for Meta Seen/Typing endpoints ONLY — never wildcard L"*" so
    // binary/multipart file uploads (rupload.facebook.com, /upload, fbcdn.net) bypass WebResourceRequested IPC completely.
    static constexpr const wchar_t* kSeenFilterPatterns[] = {
        L"*://*.instagram.com/*stories/reel/seen*",
        L"*://*.instagram.com/*mark_story_seen*",
        L"*://*.instagram.com/*mark_thread_seen*",
        L"*://*.instagram.com/*send_thread_seen_marker*",
        L"*://*.instagram.com/*send_typing_indicator*",
        L"*://*.facebook.com/*change_read_status*",
        L"*://*.facebook.com/*mark_seen.php*",
        L"*://*.facebook.com/*delivery_receipts*",
        L"*://*.facebook.com/*messaging/typ.php*",
        L"*://*.messenger.com/*change_read_status*",
        L"*://*.messenger.com/*mark_seen.php*",
        L"*://*.messenger.com/*delivery_receipts*",
        L"*://*.messenger.com/*messaging/typ.php*",
        L"*://*.fb.com/*change_read_status*",
        L"*://*.fb.com/*delivery_receipts*",
    };
    static constexpr COREWEBVIEW2_WEB_RESOURCE_CONTEXT kSeenContexts[] = {
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_XML_HTTP_REQUEST,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FETCH,
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_PING,
    };
    ComPtr<ICoreWebView2_22> wv22;
    const bool has_wv22 = SUCCEEDED(tab.webview.As(&wv22)) && wv22;
    if (enable && !tab.ad_filter_attached) {
        for (const wchar_t* pat : kSeenFilterPatterns) {
            for (auto ctx : kSeenContexts) {
                if (has_wv22) {
                    wv22->AddWebResourceRequestedFilterWithRequestSourceKinds(
                        pat, ctx, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT);
                } else {
                    tab.webview->AddWebResourceRequestedFilter(pat, ctx);
                }
            }
        }
        tab.ad_filter_attached = true;
    } else if (!enable && tab.ad_filter_attached) {
        for (const wchar_t* pat : kSeenFilterPatterns) {
            for (auto ctx : kSeenContexts) {
                if (has_wv22) {
                    wv22->RemoveWebResourceRequestedFilterWithRequestSourceKinds(
                        pat, ctx, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT);
                } else {
                    tab.webview->RemoveWebResourceRequestedFilter(pat, ctx);
                }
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
        m_pooledPreconfigured = true;
    } else {
        tab.controller->Close();
        tab.controller.Reset();
        tab.webview.Reset();
    }
}

ICoreWebView2WebResourceResponse* TabManager::GetOrCreateSeenOkResponse() {
    if (!m_cachedSeenOkResp && m_env) {
        m_env->CreateWebResourceResponse(nullptr, 200, L"OK", L"Content-Type: application/json",
                                         m_cachedSeenOkResp.GetAddressOf());
    }
    return m_cachedSeenOkResp.Get();
}

void TabManager::EvictStalePooledController(bool force) {
    if (!m_pooledCtrl) return;
    const uint64_t now = GetTickCount64();
    if (force || (m_pooledAtMs > 0 && now >= m_pooledAtMs && (now - m_pooledAtMs) >= 60000ULL)) {
        m_pooledCtrl->Close();
        m_pooledCtrl.Reset();
        m_pooledWebView.Reset();
        m_pooledAtMs = 0;
        m_pooledPreconfigured = false;
    }
}

void TabManager::PrewarmPooledController() {
    const bool is_ultralight = (NormalizeMemoryMode(m_config.memory_mode) == "ultralight");
    if (!ShouldPrewarmPooledController(m_envReady && m_env != nullptr, m_pooledCtrl != nullptr,
                                       is_ultralight, IsActiveTabNativeStart(), m_config.boost_mode)) {
        return;
    }
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms) && ShouldEvictIdlePoolsUnderRamPressure(ms.dwMemoryLoad)) {
        return;
    }
    auto alive = m_alive;
    CreateControllerForProfile(
        m_hwnd, false,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [this, alive](HRESULT hr, ICoreWebView2Controller* controller) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(hr) || !controller) {
                    if (controller) controller->Close();
                    return S_OK;
                }
                if (m_pooledCtrl) {
                    controller->Close();
                    return S_OK;
                }
                controller->put_IsVisible(FALSE);
                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    const uint32_t rgb = ResolveWebViewBgRgb(m_config.chrome_theme, false);
                    COREWEBVIEW2_COLOR dark_bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
                    ctrl2->put_DefaultBackgroundColor(dark_bg);
                }
                ComPtr<ICoreWebView2> wv;
                controller->get_CoreWebView2(&wv);
                if (wv) {
                    ComPtr<ICoreWebView2Settings> settings;
                    if (SUCCEEDED(wv->get_Settings(&settings)) && settings) {
                        settings->put_AreDefaultContextMenusEnabled(TRUE);
                        settings->put_IsStatusBarEnabled(FALSE);
                        settings->put_AreDevToolsEnabled(TRUE);
                        settings->put_IsWebMessageEnabled(TRUE);
                        ComPtr<ICoreWebView2Settings6> settings6;
                        if (SUCCEEDED(settings.As(&settings6)) && settings6) {
                            settings6->put_IsSwipeNavigationEnabled(FALSE);
                        }
                    }
                    ComPtr<ICoreWebView2_19> wv19;
                    if (SUCCEEDED(wv.As(&wv19)) && wv19) {
                        wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
                    }
                    m_pooledCtrl = controller;
                    m_pooledWebView = std::move(wv);
                    m_pooledAtMs = GetTickCount64();
                    m_pooledPreconfigured = true;
                } else {
                    controller->Close();
                }
                return S_OK;
            }).Get());
}

void TabManager::NavigateActive(const std::wstring& raw_input) {
    BrowserTab* tab = ActiveTab();
    if (!tab) return;
    const std::string normalized = NormalizeAddressInputWithCustom(WideToUtf8(raw_input), m_config.search_engine, m_config.custom_search_url, m_config.search_keywords);
    tab->url = Utf8ToWide(normalized);

    if (!tab->is_private && tab->url == kNewTabUrlW) {
        tab->is_internal_page = true;
        tab->is_native_start = true;
        tab->title = L"New Tab";
        tab->is_loading = false;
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
    if (tab->is_internal_page || IsInternalPageUrlWide(tab->url)) {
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
        if (IsInternalPageUrlWide(tab->url)) continue;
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
            const RECT target_rc = has_split ? left_rc : m_viewport;
            if (!ShouldSkipRectUpdate(tab->last_bounds.left, tab->last_bounds.top, tab->last_bounds.right, tab->last_bounds.bottom,
                                      target_rc.left, target_rc.top, target_rc.right, target_rc.bottom, tab->has_last_bounds)) {
                tab->controller->put_Bounds(target_rc);
                tab->last_bounds = target_rc;
                tab->has_last_bounds = true;
            }
            if (!tab->is_internal_page) {
                const double tz = ResolveZoomForHost(TabHostUtf8(*tab), m_config.default_zoom, m_config.zoom_by_host);
                if (std::abs(tab->zoom_factor - tz) > 0.005) {
                    tab->zoom_factor = tz;
                    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
                    m_applyingZoom = true;
                    tab->controller->put_ZoomFactor(tz);
                    m_applyingZoom = false;
                }
            }
            if (!ShouldSkipVisibilityUpdate(tab->last_visible, true)) {
                tab->controller->put_IsVisible(TRUE);
                tab->last_visible = 1;
            }
        } else if (has_split && tab->id == m_splitTabId) {
            if (!ShouldSkipRectUpdate(tab->last_bounds.left, tab->last_bounds.top, tab->last_bounds.right, tab->last_bounds.bottom,
                                      right_rc.left, right_rc.top, right_rc.right, right_rc.bottom, tab->has_last_bounds)) {
                tab->controller->put_Bounds(right_rc);
                tab->last_bounds = right_rc;
                tab->has_last_bounds = true;
            }
            if (!ShouldSkipVisibilityUpdate(tab->last_visible, true)) {
                tab->controller->put_IsVisible(TRUE);
                tab->last_visible = 1;
            }
        } else {
            if (!ShouldSkipVisibilityUpdate(tab->last_visible, false)) {
                tab->controller->put_IsVisible(FALSE);
                tab->last_visible = 0;
            }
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
        if (m_onConfigDirty) m_onConfigDirty();
        else SaveConfig(m_config);
    }
}

} // namespace browsebai
