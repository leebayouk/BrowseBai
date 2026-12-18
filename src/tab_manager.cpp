#include "tab_manager.hpp"
#include "core_logic.hpp"

#include <WebView2EnvironmentOptions.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {

const char* MapResourceContext(COREWEBVIEW2_WEB_RESOURCE_CONTEXT ctx) {
    switch (ctx) {
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT: return "document";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_STYLESHEET: return "stylesheet";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE: return "image";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_MEDIA: return "media";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FONT: return "font";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT: return "script";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_XML_HTTP_REQUEST: return "xhr";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FETCH: return "fetch";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_WEBSOCKET: return "websocket";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_PING: return "ping";
        default: return "other";
    }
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

std::wstring EscapePsQuoteW(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\'') out += L"''";
        else out.push_back(c);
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

ComPtr<ICoreWebView2WebResourceResponse> BuildBlockedResponse(
    ICoreWebView2Environment* env,
    const std::string& redirect_data_uri) {
    ComPtr<ICoreWebView2WebResourceResponse> resp;
    if (!redirect_data_uri.empty()) {
        if (const auto decoded = DecodeDataUri(redirect_data_uri)) {
            ComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(
                decoded->bytes.empty() ? nullptr : decoded->bytes.data(),
                static_cast<UINT>(decoded->bytes.size())));
            if (stream) {
                const std::wstring headers = L"Content-Type: " + Utf8ToWide(decoded->mime_type) +
                                             L"\r\nAccess-Control-Allow-Origin: *";
                if (SUCCEEDED(env->CreateWebResourceResponse(
                        stream.Get(), 200, L"OK", headers.c_str(), &resp)) && resp) {
                    return resp;
                }
            }
        }
    }
    env->CreateWebResourceResponse(nullptr, 204, L"No Content", L"", &resp);
    return resp;
}

} // namespace

TabManager::TabManager(HWND parent_hwnd, AppConfig& config, AdblockEngine& adblock)
    : m_hwnd(parent_hwnd),
      m_config(config),
      m_adblock(adblock),
      m_alive(std::make_shared<std::atomic<bool>>(true)) {}

TabManager::~TabManager() {
    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }
    m_downloads.clear();
    for (auto& tab : m_tabs) {
        if (tab && tab->controller) {
            tab->controller->Close();
        }
    }
    m_tabs.clear();
}

void TabManager::Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                            std::function<void(bool is_fullscreen)> on_fullscreen_changed,
                            std::function<bool(UINT vk, bool ctrl, bool shift)> on_accelerator) {
    m_onStateChanged = std::move(on_state_changed);
    m_onFullscreenChanged = std::move(on_fullscreen_changed);
    m_onAccelerator = std::move(on_accelerator);

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(
        L"--disable-background-networking --disable-sync --disable-breakpad "
        L"--disable-component-update --disable-features=msEdgeSidebarV2");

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
                            CreateTab(m_config.session_tabs[i], i + 1 == m_config.session_tabs.size());
                        }
                    } else {
                        CreateTab(m_config.home_url, true);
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

int TabManager::CreateTab(const std::wstring& initial_url, bool activate) {
    auto tab = std::make_unique<BrowserTab>();
    tab->id = m_nextTabId++;
    tab->url = initial_url.empty() ? m_config.home_url : initial_url;
    tab->last_active_ms = GetTickCount64();
    const int tab_id = tab->id;
    m_tabs.push_back(std::move(tab));
    const int idx = static_cast<int>(m_tabs.size()) - 1;

    if (activate) {
        ActivateTab(idx);
    }
    if (m_envReady) {
        AttachWebViewToTab(tab_id);
    }
    NotifyChanged(true);
    return idx;
}

void TabManager::CloseTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const bool was_fs = m_tabs[index]->contains_fullscreen;
    if (IsRestorableTabUrl(WideToUtf8(m_tabs[index]->url))) {
        m_closedTabs.push_back(m_tabs[index]->url);
        if (m_closedTabs.size() > 30) {
            m_closedTabs.erase(m_closedTabs.begin());
        }
    }
    if (m_tabs[index]->controller) {
        m_tabs[index]->controller->Close();
    }
    m_tabs.erase(m_tabs.begin() + index);
    if (was_fs && m_onFullscreenChanged) {
        m_onFullscreenChanged(false);
    }
    if (m_tabs.empty()) {
        m_activeIndex = -1;
        CreateTab(m_config.home_url, true);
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
    CreateTab(url, true);
    return true;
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
                if (m_envReady) {
                    AttachWebViewToTab(tab->id);
                }
            }
        }
        if (tab->controller) {
            tab->controller->put_IsVisible(active ? TRUE : FALSE);
            if (active) {
                tab->controller->put_Bounds(m_viewport);
            }
        }
    }
    if (m_onFullscreenChanged) {
        const auto* active = ActiveTab();
        m_onFullscreenChanged(active && active->contains_fullscreen);
    }
    NotifyChanged(true);
}

void TabManager::NavigateTabToCurrentUrl(BrowserTab* tab) {
    if (!tab || !tab->webview) return;
    if (tab->url == kNewTabUrlW) {
        StartPageStats stats;
        stats.search_engine_id = m_config.search_engine;
        stats.total_ads_blocked = m_config.total_ads_blocked;
        stats.active_filter_rules = m_adblock.LoadedRuleLines();
        stats.suspended_tabs = SuspendedTabCount();
        tab->title = L"New Tab";
        tab->webview->NavigateToString(Utf8ToWide(BuildStartPageHtml(stats)).c_str());
    } else {
        tab->webview->Navigate(tab->url.c_str());
    }
}

void TabManager::AttachWebViewToTab(int tab_id) {
    if (!m_env) return;
    auto alive = m_alive;
    m_env->CreateCoreWebView2Controller(
        m_hwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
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

                const bool is_active = (ActiveTab() == tab);
                controller->put_Bounds(m_viewport);
                controller->put_IsVisible(is_active ? TRUE : FALSE);
                controller->put_ZoomFactor(tab->zoom_factor);

                EventRegistrationToken tok{};

                // Forward keyboard shortcuts from inside WebView2 to BrowserWindow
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
                        }).Get(), &tok);

                // Track zoom changes triggered by Ctrl+MouseWheel inside WebView2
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
                        }).Get(), &tok);

                ComPtr<ICoreWebView2Settings> settings;
                if (SUCCEEDED(tab->webview->get_Settings(&settings)) && settings) {
                    settings->put_AreDefaultContextMenusEnabled(TRUE);
                    settings->put_IsStatusBarEnabled(FALSE);
                    settings->put_AreDevToolsEnabled(TRUE);
                }

                ComPtr<ICoreWebView2_22> wv22;
                if (SUCCEEDED(tab->webview.As(&wv22)) && wv22) {
                    wv22->AddWebResourceRequestedFilterWithRequestSourceKinds(
                        L"*",
                        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
                        COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL);
                } else {
                    tab->webview->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                }

                // Audio & Mute events (ICoreWebView2_8)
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
                            }).Get(), &tok);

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
                            }).Get(), &tok);
                }

                // Custom Download Bar + Optional External Downloader Handoff (ICoreWebView2_4)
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

                                // Hide default Edge popup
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
                                m_downloads.push_back(std::move(item));

                                EventRegistrationToken dtok{};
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
                                                NotifyChanged(false);
                                            }
                                            return S_OK;
                                        }).Get(), &dtok);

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
                                            }
                                            return S_OK;
                                        }).Get(), &dtok);

                                NotifyChanged(false);
                                return S_OK;
                            }).Get(), &tok);
                }

                // True HTML5 Fullscreen video handler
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
                        }).Get(), &tok);

                // Network Adblock filter
                tab->webview->add_WebResourceRequested(
                    Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || !m_config.adblock_enabled) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t) return S_OK;

                            const std::string page_utf8 = WideToUtf8(t->url);
                            const std::string host = ExtractHost(page_utf8);
                            if (!host.empty() && m_config.whitelisted_hosts.contains(host)) {
                                return S_OK;
                            }

                            ComPtr<ICoreWebView2WebResourceRequest> req;
                            if (FAILED(args->get_Request(&req)) || !req) return S_OK;

                            LPWSTR uri_raw = nullptr;
                            if (FAILED(req->get_Uri(&uri_raw)) || !uri_raw) return S_OK;
                            std::wstring uri_w(uri_raw);
                            CoTaskMemFree(uri_raw);

                            COREWEBVIEW2_WEB_RESOURCE_CONTEXT ctx = COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL;
                            args->get_ResourceContext(&ctx);
                            if (ctx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT) {
                                return S_OK;
                            }

                            const auto dec = m_adblock.CheckRequest(
                                WideToUtf8(uri_w), page_utf8, MapResourceContext(ctx));
                            if (dec.blocked) {
                                auto resp = BuildBlockedResponse(m_env.Get(), dec.redirect_data_uri);
                                if (resp) {
                                    args->put_Response(resp.Get());
                                    t->blocked_count.fetch_add(1, std::memory_order_relaxed);
                                    ++m_config.total_ads_blocked;
                                    if (ActiveTab() == t) {
                                        NotifyChanged(false);
                                    }
                                }
                            }
                            return S_OK;
                        }).Get(), &tok);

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
                                // Keep browsebai://newtab virtual URL when NavigateToString loads about:blank
                                if (!(u == L"about:blank" && t->url == kNewTabUrlW)) {
                                    t->url = u;
                                }
                            }
                            t->is_loading = true;
                            t->blocked_count.store(0, std::memory_order_relaxed);
                            NotifyChanged(true);
                            return S_OK;
                        }).Get(), &tok);

                tab->webview->add_NavigationCompleted(
                    Callback<ICoreWebView2NavigationCompletedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t) return S_OK;
                            t->is_loading = false;

                            BOOL back = FALSE, fwd = FALSE;
                            sender->get_CanGoBack(&back);
                            sender->get_CanGoForward(&fwd);
                            t->can_go_back = (back == TRUE);
                            t->can_go_forward = (fwd == TRUE);

                            LPWSTR uri_raw = nullptr;
                            if (SUCCEEDED(sender->get_Source(&uri_raw)) && uri_raw) {
                                std::wstring src(uri_raw);
                                CoTaskMemFree(uri_raw);
                                if (!(src == L"about:blank" && t->url == kNewTabUrlW)) {
                                    t->url = src;
                                }
                            }

                            const std::string page_utf8 = WideToUtf8(t->url);
                            const std::string host = ExtractHost(page_utf8);
                            if (m_config.adblock_enabled && !host.empty() &&
                                t->url != kNewTabUrlW && !m_config.whitelisted_hosts.contains(host)) {
                                const auto cosm = m_adblock.GetCosmetics(page_utf8);
                                if (!cosm.hide_css.empty()) {
                                    std::wstring js = L"(() => { let s = document.getElementById('bb-cosm'); "
                                                      L"if (!s) { s = document.createElement('style'); s.id='bb-cosm'; "
                                                      L"(document.head||document.documentElement).appendChild(s); } "
                                                      L"s.textContent = '" + JsEscapeW(Utf8ToWide(cosm.hide_css)) + L"'; })();";
                                    sender->ExecuteScript(js.c_str(), nullptr);
                                }
                                if (!cosm.injected_script.empty()) {
                                    sender->ExecuteScript(Utf8ToWide(cosm.injected_script).c_str(), nullptr);
                                }
                            }

                            if (IsRestorableTabUrl(page_utf8)) {
                                if (m_config.history.empty() || m_config.history.back().url != t->url) {
                                    m_config.history.push_back({t->title, t->url});
                                    SaveConfig(m_config);
                                }
                            }

                            NotifyChanged(true);
                            return S_OK;
                        }).Get(), &tok);

                tab->webview->add_DocumentTitleChanged(
                    Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            BrowserTab* t = FindTabById(tab_id);
                            if (!t) return S_OK;
                            LPWSTR title_raw = nullptr;
                            if (SUCCEEDED(sender->get_DocumentTitle(&title_raw)) && title_raw) {
                                t->title = title_raw[0] ? title_raw : L"New Tab";
                                CoTaskMemFree(title_raw);
                                if (!m_config.history.empty() && m_config.history.back().url == t->url) {
                                    m_config.history.back().title = t->title;
                                }
                                NotifyChanged(false);
                            }
                            return S_OK;
                        }).Get(), &tok);

                tab->webview->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                        [this, alive](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            LPWSTR uri_raw = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                                std::wstring target(uri_raw);
                                CoTaskMemFree(uri_raw);
                                args->put_Handled(TRUE);
                                CreateTab(target, true);
                            }
                            return S_OK;
                        }).Get(), &tok);

                NavigateTabToCurrentUrl(tab);
                return S_OK;
            }).Get());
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
        if (tab->url == kNewTabUrlW) {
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

void TabManager::CheckIdleSuspension() {
    if (m_config.idle_suspend_minutes == 0) return;
    const uint64_t now = GetTickCount64();
    const uint64_t threshold_ms = m_config.idle_suspend_minutes * 60ULL * 1000ULL;
    bool changed = false;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        TabSuspendState st{};
        st.is_active = (i == m_activeIndex);
        st.is_audible = tab->is_playing_audio;
        st.is_suspended = tab->is_suspended;
        st.last_active_ms = tab->last_active_ms;

        if (ShouldSuspendTab(st, now, threshold_ms) && tab->controller) {
            tab->controller->Close();
            tab->controller.Reset();
            tab->webview.Reset();
            tab->is_suspended = true;
            changed = true;
        }
    }
    if (changed) {
        NotifyChanged(false);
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
    if (!tab || !tab->webview || query.empty()) return;
    std::wstring script = L"window.find('" + JsEscapeW(query) + L"', false, " +
                          (backwards ? L"true" : L"false") + L", true, false, false, false);";
    tab->webview->ExecuteScript(script.c_str(), nullptr);
}

bool TabManager::ToggleSiteShield() {
    auto* tab = ActiveTab();
    if (!tab || tab->url == kNewTabUrlW) return false;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    if (host.empty()) return false;

    if (m_config.whitelisted_hosts.contains(host)) {
        m_config.whitelisted_hosts.erase(host);
    } else {
        m_config.whitelisted_hosts.insert(host);
    }
    SaveConfig(m_config);
    if (tab->webview) {
        tab->webview->Reload();
    }
    NotifyChanged(false);
    return true;
}

bool TabManager::IsCurrentSiteShielded() const {
    if (!m_config.adblock_enabled) return false;
    const auto* tab = ActiveTab();
    if (!tab || tab->url == kNewTabUrlW) return true;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    return host.empty() || !m_config.whitelisted_hosts.contains(host);
}

const DownloadItem* TabManager::LatestDownload() const {
    return m_downloads.empty() ? nullptr : m_downloads.back().get();
}

void TabManager::ToggleLatestDownloadPause() {
    if (m_downloads.empty()) return;
    auto& d = m_downloads.back();
    if (!d->op) return;
    if (d->status == DownloadStatus::InProgress) {
        if (SUCCEEDED(d->op->Pause())) {
            d->status = DownloadStatus::Paused;
            NotifyChanged(false);
        }
    } else if (d->status == DownloadStatus::Paused) {
        if (SUCCEEDED(d->op->Resume())) {
            d->status = DownloadStatus::InProgress;
            NotifyChanged(false);
        }
    }
}

void TabManager::CancelOrDismissLatestDownload() {
    if (m_downloads.empty()) return;
    auto& d = m_downloads.back();
    if (d->op && (d->status == DownloadStatus::InProgress || d->status == DownloadStatus::Paused)) {
        d->op->Cancel();
    }
    m_downloads.pop_back();
    NotifyChanged(false);
}

void TabManager::OpenLatestDownloadFolder() {
    if (m_downloads.empty()) return;
    const auto& d = m_downloads.back();
    if (!d->save_path.empty()) {
        std::wstring arg = L"/select,\"" + d->save_path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void TabManager::SaveSessionTabs() {
    m_config.session_tabs.clear();
    if (!m_config.restore_session) return;
    for (const auto& tab : m_tabs) {
        if (IsRestorableTabUrl(WideToUtf8(tab->url))) {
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

ComPtr<ICoreWebView2Profile7> TabManager::GetActiveProfile7() const {
    const auto* tab = ActiveTab();
    if (!tab || !tab->webview) return nullptr;
    ComPtr<ICoreWebView2_13> wv13;
    if (FAILED(tab->webview.As(&wv13)) || !wv13) return nullptr;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(wv13->get_Profile(&profile)) || !profile) return nullptr;
    ComPtr<ICoreWebView2Profile7> profile7;
    if (FAILED(profile.As(&profile7))) return nullptr;
    return profile7;
}

ComPtr<ICoreWebView2Profile2> TabManager::GetActiveProfile2() const {
    const auto* tab = ActiveTab();
    if (!tab || !tab->webview) return nullptr;
    ComPtr<ICoreWebView2_13> wv13;
    if (FAILED(tab->webview.As(&wv13)) || !wv13) return nullptr;
    ComPtr<ICoreWebView2Profile> profile;
    if (FAILED(wv13->get_Profile(&profile)) || !profile) return nullptr;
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

    auto alive = m_alive;
    profile7->AddBrowserExtension(
        manifest_dir.c_str(),
        Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
            [alive, on_done](HRESULT err, ICoreWebView2BrowserExtension* ext) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ext) {
                    LPWSTR name_raw = nullptr;
                    ext->get_Name(&name_raw);
                    std::wstring name = (name_raw && name_raw[0]) ? name_raw : L"Extension";
                    if (name_raw) CoTaskMemFree(name_raw);
                    if (on_done) {
                        on_done(true, L"Installed extension: " + name + L"\nReload open tabs for it to take effect.");
                    }
                } else {
                    if (on_done) {
                        on_done(false, L"Failed to install extension (HRESULT " + std::to_wstring(err) + L").");
                    }
                }
                return S_OK;
            }).Get());
}

void TabManager::InstallExtensionFromZip(
    const std::filesystem::path& zip_path,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    std::error_code ec;
    const auto ext_root = GetAppDataDir() / L"Extensions" / zip_path.stem();
    std::filesystem::remove_all(ext_root, ec);
    std::filesystem::create_directories(ext_root, ec);

    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                       EscapePsQuoteW(zip_path.wstring()) + L"' -DestinationPath '" +
                       EscapePsQuoteW(ext_root.wstring()) + L"' -Force\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (on_done) on_done(false, L"Could not launch PowerShell to extract extension ZIP.");
        return;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (exit_code != 0) {
        if (on_done) on_done(false, L"Failed to extract extension ZIP file.");
        return;
    }

    InstallExtensionFromFolder(ext_root, std::move(on_done));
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
