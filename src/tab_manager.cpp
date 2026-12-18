#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"

#include <WebView2EnvironmentOptions.h>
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

std::filesystem::path FindManifestFolder(const std::filesystem::path& root) {
    std::error_code ec;
    if (std::filesystem::exists(root / L"manifest.json", ec)) {
        return root;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (entry.is_regular_file() && entry.path().filename() == L"manifest.json") {
            return entry.path().parent_path();
        }
    }
    return {};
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
        case COREWEBVIEW2_WEB_ERROR_STATUS_DISCONNECTED: return "ERR_INTERNET_DISCONNECTED";
        case COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT: return "ERR_TIMED_OUT";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED: return "ERR_CERT_DATE_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT: return "ERR_CERT_COMMON_NAME_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID: return "ERR_CERT_INVALID";
        case COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE: return "ERR_ADDRESS_UNREACHABLE";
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

} // namespace

TabManager::TabManager(HWND parent_hwnd, AppConfig& config)
    : m_hwnd(parent_hwnd),
      m_config(config),
      m_alive(std::make_shared<std::atomic<bool>>(true)) {}

TabManager::~TabManager() {
    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }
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
        if (tab.tokens.title.value) tab.webview->remove_DocumentTitleChanged(tab.tokens.title);
        if (tab.tokens.new_win.value) tab.webview->remove_NewWindowRequested(tab.tokens.new_win);
        if (tab.tokens.proc_failed.value) tab.webview->remove_ProcessFailed(tab.tokens.proc_failed);
        if (tab.tokens.permission.value) tab.webview->remove_PermissionRequested(tab.tokens.permission);

        ComPtr<ICoreWebView2_8> wv8;
        if (SUCCEEDED(tab.webview.As(&wv8)) && wv8) {
            if (tab.tokens.audio.value) wv8->remove_IsDocumentPlayingAudioChanged(tab.tokens.audio);
            if (tab.tokens.muted.value) wv8->remove_IsMutedChanged(tab.tokens.muted);
        }
        ComPtr<ICoreWebView2_4> wv4;
        if (SUCCEEDED(tab.webview.As(&wv4)) && wv4) {
            if (tab.tokens.download.value) wv4->remove_DownloadStarting(tab.tokens.download);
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
                            std::function<void(int current, int total)> on_find_count,
                            std::function<void(int tab_id)> on_tab_closed,
                            std::function<void()> on_config_dirty) {
    m_onStateChanged = std::move(on_state_changed);
    m_onFullscreenChanged = std::move(on_fullscreen_changed);
    m_onAccelerator = std::move(on_accelerator);
    m_onInternalAction = std::move(on_internal_action);
    m_snapshotProvider = std::move(snapshot_provider);
    m_onProfileReady = std::move(on_profile_ready);
    m_onHoverUrl = std::move(on_hover_url);
    m_onFindCount = std::move(on_find_count);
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

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(
        L"--disable-background-networking --disable-sync --disable-breakpad "
        L"--disable-component-update --disable-domain-reliability --metrics-recording-only "
        L"--no-first-run --disk-cache-size=104857600 "
        L"--disable-features=msEdgeSidebarV2,msEdgeCollections,msEdgeShoppingAssistant,msEdgeReadAloud,msEdgeDiscover,Translate");

    ComPtr<ICoreWebView2EnvironmentOptions6> options6;
    if (SUCCEEDED(options.As(&options6)) && options6) {
        options6->put_AreBrowserExtensionsEnabled(TRUE);
    }

    const auto profile_dir = GetAppDataDir() / L"Profile";
    auto alive = m_alive;
    CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        profile_dir.c_str(),
        options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this, alive](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(result) || !env) {
                    MessageBoxW(m_hwnd,
                                L"Microsoft Edge WebView2 Runtime was not found. Please install the Evergreen WebView2 Runtime.",
                                L"BrowseBai", MB_ICONERROR | MB_OK);
                    return result;
                }
                m_env = env;
                m_envReady = true;

                if (m_tabs.empty()) {
                    if (m_config.restore_session && !m_config.session_tabs.empty()) {
                        for (size_t i = 0; i < m_config.session_tabs.size(); ++i) {
                            const bool is_last = (i + 1 == m_config.session_tabs.size());
                            CreateTab(m_config.session_tabs[i], is_last, false, !is_last);
                        }
                    } else {
                        CreateTab(m_config.home_url, true, false);
                    }
                } else {
                    for (auto& tab : m_tabs) {
                        if (!tab->controller && !tab->is_suspended) {
                            AttachWebViewToTab(tab->id);
                        }
                    }
                }
                return S_OK;
            }).Get());
}

int TabManager::CreateTab(const std::wstring& initial_url, bool activate, bool is_private, bool lazy) {
    auto tab = std::make_unique<BrowserTab>();
    tab->id = m_nextTabId++;
    tab->is_private = is_private;
    tab->url = initial_url.empty() ? m_config.home_url : initial_url;
    if (IsInternalPageUrl(WideToUtf8(tab->url))) {
        tab->is_internal_page = true;
        tab->title = is_private ? L"InPrivate" : InternalTitleForUrl(tab->url);
    } else if (is_private) {
        tab->title = L"InPrivate";
    } else if (lazy) {
        const std::string host = ExtractHost(WideToUtf8(tab->url));
        tab->title = host.empty() ? tab->url : Utf8ToWide(host);
    }
    tab->is_suspended = (lazy && !activate);
    tab->last_active_ms = GetTickCount64();
    const int tab_id = tab->id;
    m_tabs.push_back(std::move(tab));
    const int idx = static_cast<int>(m_tabs.size()) - 1;

    if (activate) {
        ActivateTab(idx);
    }
    if (m_envReady && !(lazy && !activate)) {
        AttachWebViewToTab(tab_id);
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
    if (!m_tabs[index]->is_private && IsRestorableTabUrl(WideToUtf8(m_tabs[index]->url))) {
        m_closedTabs.push_back(m_tabs[index]->url);
        if (m_closedTabs.size() > 30) {
            m_closedTabs.erase(m_closedTabs.begin());
        }
    }
    UnregisterTabTokens(*m_tabs[index]);
    if (m_tabs[index]->controller) {
        m_tabs[index]->controller->Close();
    }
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
    if (m_activeIndex >= static_cast<int>(m_tabs.size())) {
        m_activeIndex = static_cast<int>(m_tabs.size()) - 1;
    }
    ActivateTab(m_activeIndex);
}

bool TabManager::ReopenClosedTab() {
    if (m_closedTabs.empty()) return false;
    std::wstring url = std::move(m_closedTabs.back());
    m_closedTabs.pop_back();
    CreateTab(url, true, false);
    return true;
}

void TabManager::MoveTab(int from_index, int to_index) {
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
    NotifyChanged(false);
}

void TabManager::ActivateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_activeIndex = index;
    const uint64_t now = GetTickCount64();

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        const bool active = (i == m_activeIndex);
        if (active) {
            tab->last_active_ms = now;
            if (tab->is_suspended) {
                tab->is_suspended = false;
                if (tab->webview) {
                    ComPtr<ICoreWebView2_3> wv3;
                    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
                        wv3->Resume();
                    }
                } else if (m_envReady) {
                    AttachWebViewToTab(tab->id);
                }
            }
            if (tab->webview) {
                ComPtr<ICoreWebView2_19> wv19;
                if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                    wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
                }
            }
        } else if (tab->webview && !tab->is_suspended) {
            // Instant RAM Guard: immediately drop background tabs to LOW memory target
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
            }
        }
        if (tab->controller) {
            tab->controller->put_IsVisible(active ? TRUE : FALSE);
            if (active) {
                tab->controller->put_Bounds(m_viewport);
            }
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
    ComPtr<ICoreWebView2_15> wv15;
    if (FAILED(tab->webview.As(&wv15)) || !wv15) return;

    auto alive = m_alive;
    wv15->GetFavicon(
        COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
        Callback<ICoreWebView2GetFaviconCompletedHandler>(
            [this, alive, tab_id](HRESULT err, IStream* stream) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(err) || !stream) return S_OK;
                BrowserTab* t = FindTabById(tab_id);
                if (!t) return S_OK;
                uint32_t w = 0, h = 0;
                std::vector<uint8_t> pixels;
                if (DecodePngStreamToPbgra(stream, w, h, pixels)) {
                    t->favicon.width = w;
                    t->favicon.height = h;
                    t->favicon.bgra = std::move(pixels);
                    t->favicon.generation = ++m_faviconGen;
                    NotifyChanged(false);
                }
                return S_OK;
            }).Get());
}

void TabManager::PushSnapshotToInternalTabs() {
    if (!m_snapshotProvider) return;
    bool has_internal = false;
    for (const auto& tab : m_tabs) {
        if (tab && tab->webview && tab->is_internal_page) {
            has_internal = true;
            break;
        }
    }
    if (!has_internal) return;

    const std::wstring script = L"if(window.__bbUpdate){window.__bbUpdate(" +
                                Utf8ToWide(SerializeSnapshotJson(m_snapshotProvider())) + L");}";
    for (auto& tab : m_tabs) {
        if (tab && tab->webview && tab->is_internal_page) {
            tab->webview->ExecuteScript(script.c_str(), nullptr);
        }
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
        tab->webview->Navigate(tab->url.c_str());
    }
}

void TabManager::AttachWebViewToTab(int tab_id) {
    if (!m_env) return;
    BrowserTab* tab_init = FindTabById(tab_id);
    if (!tab_init) return;
    const bool is_private = tab_init->is_private;
    auto alive = m_alive;

    auto on_controller = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [this, alive, tab_id](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
            if (!alive->load(std::memory_order_acquire)) {
                if (controller) controller->Close();
                return S_OK;
            }
            if (FAILED(result) || !controller) return result;
            BrowserTab* tab = FindTabById(tab_id);
            if (!tab) {
                controller->Close();
                return S_OK;
            }

            tab->controller = controller;
            controller->get_CoreWebView2(&tab->webview);
            if (!tab->webview) return S_OK;

            ApplyProfileSettingsToTab(tab->webview.Get());

            // Eliminate white flash while new pages initialize
            ComPtr<ICoreWebView2Controller2> ctrl2;
            if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                COREWEBVIEW2_COLOR dark_bg{255, 14, 18, 26};
                ctrl2->put_DefaultBackgroundColor(dark_bg);
            }
            const bool is_active = (ActiveTab() == tab);
            controller->put_Bounds(m_viewport);
            controller->put_IsVisible(is_active ? TRUE : FALSE);
            controller->put_ZoomFactor(tab->zoom_factor);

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
                                t->zoom_factor = z;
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
                        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                            kind == COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED) {
                            if (BrowserTab* t = FindTabById(tab_id); t && t->webview) {
                                NavigateTabToCurrentUrl(t);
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

                            if (m_config.external_downloader_handoff && !url.empty() &&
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

                            auto item = std::make_unique<DownloadItem>();
                            const int dl_id = m_nextDownloadId++;
                            item->id = dl_id;
                            item->filename = fname;
                            item->url = url;
                            item->save_path = save_path;
                            item->op = op;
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
                                                INT64 rec = 0;
                                                dop->get_BytesReceived(&rec);
                                                d->bytes_received = rec;
                                                if (d->total_bytes <= 0) d->total_bytes = rec;
                                            } else if (st == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) {
                                                BOOL can_resume = FALSE;
                                                dop->get_CanResume(&can_resume);
                                                d->status = can_resume ? DownloadStatus::Paused : DownloadStatus::Interrupted;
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

            tab->webview->add_NavigationStarting(
                Callback<ICoreWebView2NavigationStartingEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                            std::wstring u(uri_raw);
                            CoTaskMemFree(uri_raw);
                            const bool is_synthetic = (u == L"about:blank" || u.starts_with(L"data:"));
                            if (IsInternalPageUrl(WideToUtf8(u))) {
                                args->put_Cancel(TRUE);
                                t->url = u;
                                NavigateTabToCurrentUrl(t);
                                NotifyChanged(true);
                                return S_OK;
                            }
                            if (!(is_synthetic && t->is_internal_page)) {
                                t->url = u;
                                t->is_internal_page = false;
                            }
                        }
                        t->is_loading = true;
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
                                if (err_st != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED &&
                                    err_st != COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED) {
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

                        if (!t->is_internal_page && t->controller) {
                            const std::string host = ExtractHost(WideToUtf8(t->url));
                            auto zit = m_config.zoom_by_host.find(host);
                            const double target_z = (zit != m_config.zoom_by_host.end()) ? zit->second : 1.0;
                            if (std::abs(t->zoom_factor - target_z) > 0.005) {
                                t->zoom_factor = target_z;
                                t->controller->put_ZoomFactor(target_z);
                            }
                        }
                        FetchFaviconForTab(tab_id);
                        NotifyChanged(true);
                        return S_OK;
                    }).Get(), &tab->tokens.nav_done);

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
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        const bool priv = t ? t->is_private : false;
                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                            std::wstring target(uri_raw);
                            CoTaskMemFree(uri_raw);
                            args->put_Handled(TRUE);
                            CreateTab(target, true, priv);
                        }
                        return S_OK;
                    }).Get(), &tab->tokens.new_win);

            NavigateTabToCurrentUrl(tab);

            if (!m_profileNotified) {
                m_profileNotified = true;
                if (m_onProfileReady) m_onProfileReady();
            }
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

void TabManager::NavigateActive(const std::wstring& raw_input) {
    BrowserTab* tab = ActiveTab();
    if (!tab) return;
    const auto search_tpl = GetSearchEngineTemplate(m_config.search_engine);
    const std::string normalized = NormalizeAddressInput(WideToUtf8(raw_input), search_tpl);
    tab->url = Utf8ToWide(normalized);
    NavigateTabToCurrentUrl(tab);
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
    if (auto* tab = ActiveTab(); tab && tab->webview) {
        if (tab->is_internal_page || IsInternalPageUrl(WideToUtf8(tab->url))) {
            NavigateTabToCurrentUrl(tab);
        } else if (tab->is_loading) {
            tab->webview->Stop();
        } else {
            tab->webview->Reload();
        }
    }
}

void TabManager::ResizeViewport(const RECT& bounds) {
    m_viewport = bounds;
    if (auto* tab = ActiveTab(); tab && tab->controller) {
        tab->controller->put_Bounds(m_viewport);
    }
}

void TabManager::FlushDirtyConfig() {
    if (m_historyDirty) {
        m_historyDirty = false;
        SaveConfig(m_config);
    }
}

void TabManager::CheckIdleSuspension() {
    FlushDirtyConfig();
    if (m_config.idle_suspend_minutes == 0) return;
    const uint64_t now = GetTickCount64();
    const uint64_t threshold_ms = m_config.idle_suspend_minutes * 60ULL * 1000ULL;
    auto alive = m_alive;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        TabSuspendState st{};
        st.is_active = (i == m_activeIndex);
        st.is_pinned = tab->is_pinned;
        st.is_audible = tab->is_playing_audio;
        st.is_suspended = tab->is_suspended;
        st.last_active_ms = tab->last_active_ms;

        if (!ShouldSuspendTab(st, now, threshold_ms) || !tab->webview) continue;

        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
        }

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

void TabManager::SetWindowMinimized(bool minimized) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_suspended) return;
    ComPtr<ICoreWebView2_19> wv19;
    if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
        wv19->put_MemoryUsageTargetLevel(
            minimized ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW
                      : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
    }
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

bool TabManager::AreAllAudibleMuted() const {
    bool any = false;
    for (const auto& t : m_tabs) {
        if (t && (t->is_playing_audio || t->is_muted)) {
            any = true;
            if (!t->is_muted) return false;
        }
    }
    return any;
}

void TabManager::ToggleMuteAllAudibleTabs() {
    const bool mute_target = !AreAllAudibleMuted();
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || !tab->webview) continue;
        if (tab->is_playing_audio || tab->is_muted) {
            ComPtr<ICoreWebView2_8> wv8;
            if (SUCCEEDED(tab->webview.As(&wv8)) && wv8) {
                wv8->put_IsMuted(mute_target ? TRUE : FALSE);
                tab->is_muted = mute_target;
            }
        }
    }
    NotifyChanged(false);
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
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[i]->id != keep_id && !m_tabs[i]->is_pinned) {
            CloseTab(i);
        }
    }
}

void TabManager::CloseTabsToRight(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i > index; --i) {
        if (!m_tabs[i]->is_pinned) {
            CloseTab(i);
        }
    }
}

void TabManager::AdjustZoom(double delta) {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    tab->zoom_factor = ClampZoomFactor(std::round((tab->zoom_factor + delta) * 100.0) / 100.0);
    tab->controller->put_ZoomFactor(tab->zoom_factor);
    NotifyChanged(false);
}

void TabManager::ResetZoom() {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    tab->zoom_factor = 1.0;
    tab->controller->put_ZoomFactor(1.0);
    NotifyChanged(false);
}

double TabManager::ActiveZoomFactor() const {
    const auto* tab = ActiveTab();
    return tab ? tab->zoom_factor : 1.0;
}

void TabManager::FindInActivePage(const std::wstring& query, bool backwards) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview) return;
    if (query.empty()) {
        ClearFindInActivePage();
        return;
    }

    // Zero-DOM-mutation Find using CSS Custom Highlight API (CSS.highlights + Range objects)
    std::wstring script =
        L"(() => {"
        L"const q = '" + JsEscapeW(query) + L"';"
        L"const back = " + (backwards ? L"true" : L"false") + L";"
        L"const ql = q.toLowerCase();"
        L"if (typeof CSS === 'undefined' || !CSS.highlights || typeof Highlight === 'undefined') {"
        L"  const ok = window.find(q, false, back, true, false, false, false);"
        L"  return ok ? '1/1' : '0/0';"
        L"}"
        L"if (!document.getElementById('bb-find-hl-style')) {"
        L"  const stEl = document.createElement('style'); stEl.id = 'bb-find-hl-style';"
        L"  stEl.textContent = '::highlight(bb-find-all){background:#facc15;color:#0e121a;} ::highlight(bb-find-active){background:#38bdf8;color:#0e121a;}';"
        L"  (document.head || document.documentElement).appendChild(stEl);"
        L"}"
        L"let st = window.__bbFind || {q:'', idx:-1, ranges:[]};"
        L"if (st.q !== ql) {"
        L"  st.q = ql; st.idx = -1; st.ranges = [];"
        L"  const w = document.createTreeWalker(document.body || document.documentElement, NodeFilter.SHOW_TEXT);"
        L"  let n;"
        L"  while ((n = w.nextNode())) {"
        L"    if (!n.parentElement) continue;"
        L"    const tag = n.parentElement.tagName;"
        L"    if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'NOSCRIPT') continue;"
        L"    const txt = n.nodeValue; if (!txt) continue;"
        L"    const low = txt.toLowerCase(); let pos = 0, hit;"
        L"    while ((hit = low.indexOf(ql, pos)) !== -1) {"
        L"      const r = new Range(); r.setStart(n, hit); r.setEnd(n, hit + q.length);"
        L"      st.ranges.push(r); pos = hit + q.length;"
        L"      if (st.ranges.length >= 2000) break;"
        L"    }"
        L"    if (st.ranges.length >= 2000) break;"
        L"  }"
        L"  if (st.ranges.length > 0) CSS.highlights.set('bb-find-all', new Highlight(...st.ranges));"
        L"  else CSS.highlights.delete('bb-find-all');"
        L"}"
        L"const total = st.ranges.length;"
        L"if (total > 0) {"
        L"  st.idx = back ? ((st.idx <= 0 ? total : st.idx) - 1) : ((st.idx + 1) % total);"
        L"  const cur = st.ranges[st.idx];"
        L"  CSS.highlights.set('bb-find-active', new Highlight(cur));"
        L"  const el = cur.startContainer.parentElement;"
        L"  if (el && el.scrollIntoView) el.scrollIntoView({behavior:'smooth', block:'center'});"
        L"} else {"
        L"  CSS.highlights.delete('bb-find-active');"
        L"}"
        L"window.__bbFind = st;"
        L"return (total > 0 ? (st.idx + 1) : 0) + '/' + total;"
        L"})();";

    auto alive = m_alive;
    tab->webview->ExecuteScript(
        script.c_str(),
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [this, alive](HRESULT err, LPCWSTR result_json) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(err) || !result_json || !m_onFindCount) return S_OK;
                std::wstring s(result_json);
                if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
                    s = s.substr(1, s.size() - 2);
                }
                const size_t slash = s.find(L'/');
                if (slash != std::wstring::npos) {
                    try {
                        int cur = std::stoi(s.substr(0, slash));
                        int tot = std::stoi(s.substr(slash + 1));
                        m_onFindCount(cur, tot);
                    } catch (...) {}
                }
                return S_OK;
            }).Get());
}

void TabManager::ClearFindInActivePage() {
    auto* tab = ActiveTab();
    if (tab && tab->webview) {
        tab->webview->ExecuteScript(
            L"(() => {"
            L"  if (typeof CSS !== 'undefined' && CSS.highlights) {"
            L"    CSS.highlights.delete('bb-find-all'); CSS.highlights.delete('bb-find-active');"
            L"  }"
            L"  window.__bbFind = null;"
            L"})();",
            nullptr);
    }
    if (m_onFindCount) m_onFindCount(0, 0);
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

void TabManager::OpenDevTools() {
    if (auto* tab = ActiveTab(); tab && tab->webview) {
        tab->webview->OpenDevToolsWindow();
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

void TabManager::SaveActivePageToFile(const std::filesystem::path& target_path,
                                      std::function<void(bool ok)> on_done) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview) {
        if (on_done) on_done(false);
        return;
    }
    auto alive = m_alive;
    tab->webview->ExecuteScript(
        L"document.documentElement ? document.documentElement.outerHTML : ''",
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [alive, target_path, on_done](HRESULT err, LPCWSTR result_json) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !result_json) {
                    if (on_done) on_done(false);
                    return S_OK;
                }
                // Decode JSON string returned by ExecuteScript
                const std::string raw = WideToUtf8(result_json);
                std::string html;
                if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
                    html.reserve(raw.size());
                    for (size_t i = 1; i + 1 < raw.size(); ++i) {
                        if (raw[i] == '\\' && i + 2 < raw.size()) {
                            char e = raw[++i];
                            if (e == 'n') html.push_back('\n');
                            else if (e == 'r') html.push_back('\r');
                            else if (e == 't') html.push_back('\t');
                            else if (e == '"' || e == '\\' || e == '/') html.push_back(e);
                            else if (e == 'u' && i + 4 < raw.size() - 1) {
                                int code = 0;
                                try { code = std::stoi(raw.substr(i + 1, 4), nullptr, 16); } catch (...) {}
                                if (code >= 0 && code < 128) html.push_back(static_cast<char>(code));
                                i += 4;
                            }
                        } else {
                            html.push_back(raw[i]);
                        }
                    }
                }
                std::ofstream out(target_path, std::ios::binary | std::ios::trunc);
                const bool ok = out.is_open() && !html.empty();
                if (ok) out.write(html.data(), static_cast<std::streamsize>(html.size()));
                if (on_done) on_done(ok);
                return S_OK;
            }).Get());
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

void TabManager::ToggleLatestDownloadPause() {
    if (!m_downloads.empty()) ToggleDownloadPauseById(m_downloads.back()->id);
}

void TabManager::CancelOrDismissLatestDownload() {
    if (!m_downloads.empty()) DismissDownloadById(m_downloads.back()->id);
}

void TabManager::OpenLatestDownloadFolder() {
    if (!m_downloads.empty()) OpenDownloadFolderById(m_downloads.back()->id);
}

void TabManager::SaveSessionTabs() {
    m_config.session_tabs.clear();
    if (!m_config.restore_session) return;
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
    const auto* tab = ActiveTab();
    if (!tab || !tab->webview) return nullptr;
    ComPtr<ICoreWebView2_13> wv13;
    if (FAILED(tab->webview.As(&wv13)) || !wv13) return nullptr;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(wv13->get_Profile(&profile))) return nullptr;
    return profile;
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
        if (t->is_suspended) ++count;
    }
    return count;
}

void TabManager::NotifyChanged(bool sync_url_bar) {
    if (m_onStateChanged) {
        m_onStateChanged(sync_url_bar);
    }
}

} // namespace browsebai
