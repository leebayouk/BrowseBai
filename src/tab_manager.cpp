#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"

#include <WebView2EnvironmentOptions.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>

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

std::wstring InternalTitleForUrl(const std::wstring& url) {
    if (url == kSettingsUrlW) return L"Settings";
    if (url == kBookmarksUrlW) return L"Bookmarks";
    if (url == kHistoryUrlW) return L"History";
    if (url == kExtensionsUrlW) return L"Extensions";
    if (url == kDownloadsUrlW) return L"Downloads";
    return L"New Tab";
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

        ComPtr<ICoreWebView2_8> wv8;
        if (SUCCEEDED(tab.webview.As(&wv8)) && wv8) {
            if (tab.tokens.audio.value) wv8->remove_IsDocumentPlayingAudioChanged(tab.tokens.audio);
            if (tab.tokens.muted.value) wv8->remove_IsMutedChanged(tab.tokens.muted);
        }
        ComPtr<ICoreWebView2_4> wv4;
        if (SUCCEEDED(tab.webview.As(&wv4)) && wv4) {
            if (tab.tokens.download.value) wv4->remove_DownloadStarting(tab.tokens.download);
        }
    }
    tab.tokens = {};
}

void TabManager::Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                            std::function<void(bool is_fullscreen)> on_fullscreen_changed,
                            std::function<bool(UINT vk, bool ctrl, bool shift)> on_accelerator,
                            std::function<void(const std::string& action, const std::string& value)> on_internal_action,
                            std::function<UiPageSnapshot()> snapshot_provider,
                            std::function<void()> on_profile_ready) {
    m_onStateChanged = std::move(on_state_changed);
    m_onFullscreenChanged = std::move(on_fullscreen_changed);
    m_onAccelerator = std::move(on_accelerator);
    m_onInternalAction = std::move(on_internal_action);
    m_snapshotProvider = std::move(snapshot_provider);
    m_onProfileReady = std::move(on_profile_ready);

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
    if (IsInternalPageUrl(WideToUtf8(tab->url))) {
        tab->is_internal_page = true;
        tab->title = InternalTitleForUrl(tab->url);
    }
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

int TabManager::OpenOrFocusInternalTab(const std::wstring& internal_url) {
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[i]->url == internal_url) {
            ActivateTab(i);
            PushSnapshotToInternalTabs();
            return i;
        }
    }
    return CreateTab(internal_url, true);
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
    UnregisterTabTokens(*m_tabs[index]);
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
                if (tab->webview) {
                    ComPtr<ICoreWebView2_3> wv3;
                    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
                        wv3->Resume();
                    }
                    ComPtr<ICoreWebView2_19> wv19;
                    if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                        wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
                    }
                } else if (m_envReady) {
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

void TabManager::PushSnapshotToInternalTabs() {
    if (!m_snapshotProvider) return;
    const std::wstring script = L"if(window.__bbUpdate){window.__bbUpdate(" +
                                Utf8ToWide(SerializeSnapshotJson(m_snapshotProvider())) + L");}";
    for (auto& tab : m_tabs) {
        if (tab->webview && IsInternalPageUrl(WideToUtf8(tab->url))) {
            tab->webview->ExecuteScript(script.c_str(), nullptr);
        }
    }
}

void TabManager::NavigateTabToCurrentUrl(BrowserTab* tab) {
    if (!tab || !tab->webview) return;
    const std::string url_utf8 = WideToUtf8(tab->url);
    if (IsInternalPageUrl(url_utf8)) {
        tab->is_internal_page = true;
        UiPageSnapshot snap = m_snapshotProvider ? m_snapshotProvider() : UiPageSnapshot{};
        tab->title = InternalTitleForUrl(tab->url);
        tab->webview->NavigateToString(Utf8ToWide(BuildInternalPageHtml(url_utf8, snap)).c_str());
    } else {
        tab->is_internal_page = false;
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

                // Renderer crash recovery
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
                                                PushSnapshotToInternalTabs();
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
                                                PushSnapshotToInternalTabs();
                                            }
                                            return S_OK;
                                        }).Get(), &dtok);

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
                                if (!(is_synthetic && t->is_internal_page)) {
                                    t->url = u;
                                    t->is_internal_page = IsInternalPageUrl(WideToUtf8(u));
                                }
                            }
                            t->is_loading = true;
                            NotifyChanged(true);
                            return S_OK;
                        }).Get(), &tab->tokens.nav_start);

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
                                const bool is_synthetic = (src == L"about:blank" || src.starts_with(L"data:"));
                                if (!(is_synthetic && t->is_internal_page)) {
                                    t->url = src;
                                    t->is_internal_page = IsInternalPageUrl(WideToUtf8(src));
                                }
                            }

                            const std::string page_utf8 = WideToUtf8(t->url);
                            if (IsRestorableTabUrl(page_utf8)) {
                                if (m_config.history.empty() || m_config.history.back().url != t->url) {
                                    m_config.history.push_back({t->title, t->url});
                                    SaveConfig(m_config);
                                }
                            }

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
                                if (!IsInternalPageUrl(WideToUtf8(t->url))) {
                                    t->title = title_raw[0] ? title_raw : L"New Tab";
                                }
                                CoTaskMemFree(title_raw);
                                if (!m_config.history.empty() && m_config.history.back().url == t->url) {
                                    m_config.history.back().title = t->title;
                                }
                                NotifyChanged(false);
                            }
                            return S_OK;
                        }).Get(), &tab->tokens.title);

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
                        }).Get(), &tab->tokens.new_win);

                NavigateTabToCurrentUrl(tab);

                if (!m_profileNotified) {
                    m_profileNotified = true;
                    if (m_onProfileReady) m_onProfileReady();
                }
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
        if (IsInternalPageUrl(WideToUtf8(tab->url))) {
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

        // Drop memory target level to LOW first
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
        }

        // Suspend cleanly via TrySuspend() so scroll & form state stay intact on Resume()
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

void TabManager::ToggleTabPin(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->is_pinned = !m_tabs[index]->is_pinned;
    NotifyChanged(false);
}

void TabManager::DuplicateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    CreateTab(m_tabs[index]->url, true);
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
    if (!tab || !tab->webview || query.empty()) return;
    std::wstring script = L"window.find('" + JsEscapeW(query) + L"', false, " +
                          (backwards ? L"true" : L"false") + L", true, false, false, false);";
    tab->webview->ExecuteScript(script.c_str(), nullptr);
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
    if (d->op && (d->status == DownloadStatus::InProgress || d->status == DownloadStatus::Paused)) {
        d->op->Cancel();
    }
    m_downloads.erase(it);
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
