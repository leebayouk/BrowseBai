#include "tab_manager.hpp"
#include "core_logic.hpp"

#include <WebView2EnvironmentOptions.h>
#include <shlwapi.h>

#include <algorithm>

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

std::wstring JsEscape(const std::string& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    const std::wstring w = Utf8ToWide(s);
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
    for (auto& tab : m_tabs) {
        if (tab && tab->controller) {
            tab->controller->Close();
        }
    }
    m_tabs.clear();
}

void TabManager::Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                            std::function<void(bool is_fullscreen)> on_fullscreen_changed) {
    m_onStateChanged = std::move(on_state_changed);
    m_onFullscreenChanged = std::move(on_fullscreen_changed);

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_AdditionalBrowserArguments(
        L"--disable-background-networking --disable-sync --disable-features=msEdgeSidebarV2");

    // Enable native WebView2 Chromium browser extensions (MDM, IDM, etc.)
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
                    CreateTab(m_config.home_url, true);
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

                EventRegistrationToken tok{};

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
                                t->url = uri_raw;
                                CoTaskMemFree(uri_raw);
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
                                t->url = uri_raw;
                                CoTaskMemFree(uri_raw);
                            }

                            const std::string page_utf8 = WideToUtf8(t->url);
                            const std::string host = ExtractHost(page_utf8);
                            if (m_config.adblock_enabled && !m_config.whitelisted_hosts.contains(host)) {
                                const auto cosm = m_adblock.GetCosmetics(page_utf8);
                                if (!cosm.hide_css.empty()) {
                                    std::wstring js = L"(() => { let s = document.getElementById('bb-cosm'); "
                                                      L"if (!s) { s = document.createElement('style'); s.id='bb-cosm'; "
                                                      L"(document.head||document.documentElement).appendChild(s); } "
                                                      L"s.textContent = '" + JsEscape(cosm.hide_css) + L"'; })();";
                                    sender->ExecuteScript(js.c_str(), nullptr);
                                }
                                if (!cosm.injected_script.empty()) {
                                    sender->ExecuteScript(Utf8ToWide(cosm.injected_script).c_str(), nullptr);
                                }
                            }

                            if (!t->url.empty() && t->url != L"about:blank") {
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

                tab->webview->Navigate(tab->url.c_str());
                return S_OK;
            }).Get());
}

void TabManager::NavigateActive(const std::wstring& raw_input) {
    BrowserTab* tab = ActiveTab();
    if (!tab) return;
    const auto search_tpl = GetSearchEngineTemplate(m_config.search_engine);
    const std::string normalized = NormalizeAddressInput(WideToUtf8(raw_input), search_tpl);
    tab->url = Utf8ToWide(normalized);
    if (tab->webview) {
        tab->webview->Navigate(tab->url.c_str());
    }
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
        if (tab->is_loading) tab->webview->Stop();
        else tab->webview->Reload();
    }
}

void TabManager::ResizeViewport(const RECT& bounds) {
    m_viewport = bounds;
    if (auto* tab = ActiveTab(); tab && tab->controller) {
        tab->controller->put_Bounds(m_viewport);
    }
}

void TabManager::CheckIdleSuspension() {
    const uint64_t now = GetTickCount64();
    const uint64_t threshold_ms = m_config.idle_suspend_minutes * 60ULL * 1000ULL;
    bool changed = false;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        TabSuspendState st{};
        st.is_active = (i == m_activeIndex);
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

bool TabManager::ToggleSiteShield() {
    auto* tab = ActiveTab();
    if (!tab) return false;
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
    if (!tab) return true;
    const std::string host = ExtractHost(WideToUtf8(tab->url));
    return host.empty() || !m_config.whitelisted_hosts.contains(host);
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

BrowserTab* TabManager::ActiveTab() {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

const BrowserTab* TabManager::ActiveTab() const {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

void TabManager::NotifyChanged(bool sync_url_bar) {
    if (m_onStateChanged) {
        m_onStateChanged(sync_url_bar);
    }
}

} // namespace browsebai
