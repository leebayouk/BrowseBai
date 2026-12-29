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
#include <fstream>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

bool FetchGoogleTranslateText(const std::string& utf8_text, const std::string& target_lang, std::string& out_translated, std::string& out_lang);
void DownloadFacebookStoryToDisk(const FbStoryDownloadRequest& req, const std::wstring& custom_dl_dir,
                                 bool& ok_out, std::wstring& filename_out, std::wstring& save_path_out,
                                 int64_t& bytes_out, std::wstring& msg_out);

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


} // namespace

void TabManager::AttachWebViewToTab(int tab_id) {
    if (!m_env) return;
    BrowserTab* tab_init = FindTabById(tab_id);
    if (!tab_init || tab_init->is_native_start) return;
    const bool is_private = tab_init->is_private;

    // Fast path: reuse warm pooled WebView2 controller (0ms startup overhead)
    if (!is_private && m_pooledCtrl && m_pooledWebView) {
        ComPtr<ICoreWebView2Controller> reused = std::move(m_pooledCtrl);
        const bool preconf = m_pooledPreconfigured;
        m_pooledWebView.Reset();
        m_pooledAtMs = 0;
        m_pooledPreconfigured = false;
        ConfigureAttachedController(tab_id, reused.Get(), false, preconf);
        if (m_config.boost_mode) PrewarmPooledController();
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

void TabManager::ConfigureAttachedController(int tab_id, ICoreWebView2Controller* controller, bool skip_initial_navigate, bool already_preconfigured) {
    if (!controller) return;
    BrowserTab* tab = FindTabById(tab_id);
    if (!tab || tab->is_native_start) {
        controller->Close();
        return;
    }
    auto alive = m_alive;

    tab->controller = controller;
    tab->has_last_bounds = false;
    tab->last_visible = -1;
    controller->get_CoreWebView2(&tab->webview);
    if (!tab->webview) return;
    if (m_browserPid == 0) {
        UINT32 bpid = 0;
        if (SUCCEEDED(tab->webview->get_BrowserProcessId(&bpid)) && bpid != 0) {
            m_browserPid = bpid;
        }
    }

            if (!m_profilePrefsApplied || tab->is_private) {
                ApplyProfileSettingsToTab(tab->webview.Get());
                if (!tab->is_private) m_profilePrefsApplied = true;
            }
    tab->low_mem_target = false;
    if (ActiveTab() == tab) {
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
        }
    }

            {
                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    const uint32_t rgb = ResolveWebViewBgRgb(m_config.chrome_theme, false);
                    COREWEBVIEW2_COLOR dark_bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
                    ctrl2->put_DefaultBackgroundColor(dark_bg);
                }
            }
            LayoutVisibleControllers();
            {
                const std::string init_host = tab->is_internal_page ? std::string{} : TabHostUtf8(*tab);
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
                                        const std::string host = TabHostUtf8(*t);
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
                                const std::string host = TabHostUtf8(*t);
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

            if (!already_preconfigured) {
                ComPtr<ICoreWebView2Settings> settings;
                if (SUCCEEDED(tab->webview->get_Settings(&settings)) && settings) {
                    settings->put_AreDefaultContextMenusEnabled(TRUE);
                    settings->put_IsStatusBarEnabled(FALSE);
                    settings->put_AreDevToolsEnabled(TRUE);
                    settings->put_IsWebMessageEnabled(TRUE);
                    ComPtr<ICoreWebView2Settings6> settings6;
                    if (SUCCEEDED(settings.As(&settings6)) && settings6) {
                        settings6->put_IsSwipeNavigationEnabled(FALSE);
                    }
                }
            }

            WireResourceShieldEvents(*tab, tab_id);
            WireContextMenuEvents(*tab);
            WireTabLifecycleEvents(*tab, tab_id);
            WireDownloadEvents(*tab);
            WireNavigationEvents(*tab, tab_id);

            if (!skip_initial_navigate) {
                NavigateTabToCurrentUrl(tab);
            }
            if (m_config.boost_mode) {
                ApplyBackgroundEcoQoS(false);
            }

    if (!m_profileNotified) {
        m_profileNotified = true;
        if (m_onProfileReady) m_onProfileReady();
    }
}


void TabManager::WireResourceShieldEvents(BrowserTab& tab, int tab_id) {
    auto alive = m_alive;
    const bool any_seen_on = m_config.seen_block_stories || m_config.seen_block_messages || m_config.seen_block_typing;
    ApplyAdShieldFilters(tab, any_seen_on && IsMetaSocialHost(TabHostUtf8(tab)));
    tab.webview->add_WebResourceRequested(
        Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this, alive, tab_id](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || !args || !m_env) return S_OK;
                const bool seen_any = m_config.seen_block_stories || m_config.seen_block_messages || m_config.seen_block_typing;
                if (!seen_any) return S_OK;
                BrowserTab* t = FindTabById(tab_id);
                if (!t || t->is_internal_page) return S_OK;
                if (t->cached_page_host.empty() && !t->url.empty()) {
                    t->cached_page_host = ExtractHost(WideToUtf8(t->url));
                }
                const std::string& page_host = t->cached_page_host;
                if (!IsMetaSocialHost(page_host)) return S_OK;

                ComPtr<ICoreWebView2WebResourceRequest> req;
                if (FAILED(args->get_Request(&req)) || !req) return S_OK;
                LPWSTR uri_raw = nullptr;
                if (FAILED(req->get_Uri(&uri_raw)) || !uri_raw) return S_OK;
                const std::wstring_view wsv(uri_raw);
                const bool block_seen = !wsv.starts_with(L"data:") && !wsv.starts_with(L"blob:") &&
                                        !wsv.starts_with(L"browsebai://") && !wsv.starts_with(L"chrome-extension://") &&
                                        ShouldBlockMetaSeenUrlWide(wsv, page_host,
                                                                   m_config.seen_block_stories,
                                                                   m_config.seen_block_messages,
                                                                   m_config.seen_block_typing);
                CoTaskMemFree(uri_raw);
                if (block_seen) {
                    if (ICoreWebView2WebResourceResponse* ok_resp = GetOrCreateSeenOkResponse()) {
                        args->put_Response(ok_resp);
                    }
                }
                return S_OK;
            }).Get(), &tab.tokens.web_res);
}

void TabManager::WireContextMenuEvents(BrowserTab& tab) {
    auto alive = m_alive;
            ComPtr<ICoreWebView2_11> wv11;
            if (SUCCEEDED(tab.webview.As(&wv11)) && wv11) {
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
                                    constexpr int kCmdOpenSplitView = -105;
                                    constexpr int kCmdPreviewLink = -106;

                                    if (!link_url.empty()) {
                                        DarkContextMenuItem bg;
                                        bg.id = kCmdOpenBgTab;
                                        bg.label = L"Open link in new tab";
                                        bg.shortcut = L"Bg";
                                        menu_items.push_back(std::move(bg));

                                        DarkContextMenuItem split;
                                        split.id = kCmdOpenSplitView;
                                        split.label = L"Open link in Split View";
                                        split.shortcut = L"Split";
                                        menu_items.push_back(std::move(split));

                                        if (IsPreviewableLinkUrl(WideToUtf8(link_url))) {
                                            DarkContextMenuItem prev;
                                            prev.id = kCmdPreviewLink;
                                            prev.label = L"Preview link";
                                            prev.shortcut = L"Shift+Click";
                                            menu_items.push_back(std::move(prev));
                                        }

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
                                                } else if (cmd == kCmdOpenSplitView) {
                                                    OpenLinkInSplitView(link_url, false);
                                                } else if (cmd == kCmdPreviewLink) {
                                                    OpenLinkPreviewModal(link_url, false);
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
                        }).Get(), &tab.tokens.ctx_menu);
            }

            // Site Permissions Manager (Camera, Microphone, Notifications, Geolocation, Clipboard)
}

void TabManager::WireTabLifecycleEvents(BrowserTab& tab, int tab_id) {
    auto alive = m_alive;
            tab.webview->add_PermissionRequested(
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
                    }).Get(), &tab.tokens.permission);

            // Crash recovery
            tab.webview->add_ProcessFailed(
                Callback<ICoreWebView2ProcessFailedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                        args->get_ProcessFailedKind(&kind);
                        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                            HandleBrowserProcessCrash();
                            return S_OK;
                        }
                        if (ShouldReplaceTabWithCrashPage(kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)) {
                            if (BrowserTab* t = FindTabById(tab_id); t && t->webview) {
                                const std::string_view acc_hex = GetAccentPalette(m_config.accent_color).hex;
                                const std::string html = BuildCrashRecoveryHtml(WideToUtf8(t->title), WideToUtf8(t->url), acc_hex);
                                t->webview->NavigateToString(Utf8ToWide(html).c_str());
                                NotifyChanged(false);
                            }
                        }
                        return S_OK;
                    }).Get(), &tab.tokens.proc_failed);

            // Secure WebMessage bridge gated strictly to internal browsebai:// pages
            tab.webview->add_WebMessageReceived(
                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;

                        LPWSTR msg_raw = nullptr;
                        if (FAILED(args->TryGetWebMessageAsString(&msg_raw)) || !msg_raw) return S_OK;
                        std::string msg = WideToUtf8(msg_raw);
                        CoTaskMemFree(msg_raw);

                        // Authenticated Shift+Click Link Preview modal trigger from top-frame helper script
                        const std::string preview_pfx = "__bb_preview:" + m_previewNonce + "|";
                        if (!t->is_internal_page && msg.starts_with(preview_pfx)) {
                            const bool shift_down = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                            const bool ctrl_down = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                            const bool alt_down = (GetKeyState(VK_MENU) & 0x8000) != 0;
                            const std::string_view target_u8 = std::string_view(msg).substr(preview_pfx.size());
                            if (shift_down && !ctrl_down && !alt_down && IsPreviewableLinkUrl(target_u8)) {
                                OpenLinkPreviewModal(Utf8ToWide(std::string(target_u8)), t->is_private);
                            }
                            return S_OK;
                        }

                        // Authenticated Mouse Gesture command from top-frame page script
                        if (!t->is_internal_page && msg.starts_with("__bb_gesture:")) {
                            if (m_config.mouse_gestures && m_onInternalAction) {
                                const std::string dir = ParseMouseGestureMessage(msg, m_previewNonce);
                                if (!dir.empty()) {
                                    m_onInternalAction("mouse_gesture", dir);
                                }
                            }
                            return S_OK;
                        }

                        // Authenticated Native Facebook Story Downloader message
                        if (!t->is_internal_page && msg.starts_with("__bb_fbstory_none:")) {
                            if (msg == ("__bb_fbstory_none:" + m_previewNonce) && m_onFbStoryResult) {
                                m_onFbStoryResult(false, L"", L"", L"", 0, L"Open a Facebook Story first, then click Save Story.");
                            }
                            return S_OK;
                        }
                        if (!t->is_internal_page && msg.starts_with("__bb_fbstory:")) {
                            const auto fbreq = ParseFbStoryDownloadMessage(msg, m_previewNonce);
                            if (fbreq.valid && m_onFbStoryResult) {
                                auto cb = m_onFbStoryResult;
                                const std::wstring dl_dir = m_config.custom_download_dir;
                                const std::wstring src_url_w = Utf8ToWide(fbreq.primary_url);
                                GlobalBgWorker().Enqueue([alive, fbreq, dl_dir, src_url_w, cb = std::move(cb)]() {
                                    if (!alive->load(std::memory_order_acquire)) return;
                                    bool ok = false;
                                    std::wstring fname, spath, rmsg;
                                    int64_t bytes = 0;
                                    DownloadFacebookStoryToDisk(fbreq, dl_dir, ok, fname, spath, bytes, rmsg);
                                    if (alive->load(std::memory_order_acquire)) {
                                        std::wstring url_copy = src_url_w;
                                        cb(ok, std::move(fname), std::move(url_copy), std::move(spath), bytes, std::move(rmsg));
                                    }
                                });
                            } else if (m_onFbStoryResult) {
                                m_onFbStoryResult(false, L"", L"", L"", 0, L"Could not extract a downloadable Facebook Story URL.");
                            }
                            return S_OK;
                        }

                        // Authenticated Page Translate chunk request from top-frame page script
                        if (!t->is_internal_page && msg.starts_with("__bb_tr:")) {
                            const auto treq = ParseTranslateChunkMessage(msg, m_previewNonce);
                            if (treq.valid && m_onTranslateReady) {
                                auto cb = m_onTranslateReady;
                                const int rid = treq.req_id;
                                std::string src_text = treq.text;
                                const std::string target_lang = NormalizeTranslateLangCode(m_config.translate_target_lang);
                                GlobalBgWorker().Enqueue([alive, tab_id, rid, target_lang, src_text = std::move(src_text), cb = std::move(cb)]() {
                                    if (!alive->load(std::memory_order_acquire)) return;
                                    std::string translated;
                                    std::string lang;
                                    const bool ok = FetchGoogleTranslateText(src_text, target_lang, translated, lang);
                                    if (alive->load(std::memory_order_acquire)) {
                                        cb(tab_id, rid, std::move(translated), ok);
                                    }
                                });
                            }
                            return S_OK;
                        }

                        // Authenticated "+ Add to BrowseBai" button from Edge Add-ons / Chrome Web Store detail pages
                        if (!t->is_internal_page) {
                            const auto sreq = ParseStoreInstallMessage(msg, m_previewNonce);
                            if (sreq.valid && m_onCrxDownload) {
                                const std::string cur_u8 = ToLowerAscii(WideToUtf8(t->url));
                                const bool on_store = (cur_u8.find("microsoftedge.microsoft.com/addons") != std::string::npos) ||
                                                      (cur_u8.find("chromewebstore.google.com") != std::string::npos) ||
                                                      (cur_u8.find("chrome.google.com/webstore") != std::string::npos);
                                if (on_store) {
                                    m_onCrxDownload(sreq.extension_id, sreq.store);
                                }
                                return S_OK;
                            }
                        }

                        if (!m_onInternalAction || (!t->is_internal_page && !IsInternalPageUrlWide(t->url))) return S_OK;
                        const size_t sep = msg.find('|');
                        const std::string action = (sep == std::string::npos) ? msg : msg.substr(0, sep);
                        const std::string value = (sep == std::string::npos) ? "" : msg.substr(sep + 1);
                        m_onInternalAction(action, value);
                        return S_OK;
                    }).Get(), &tab.tokens.web_msg);

            // Favicons (ICoreWebView2_15)
            ComPtr<ICoreWebView2_15> wv15;
            if (SUCCEEDED(tab.webview.As(&wv15)) && wv15) {
                wv15->add_FaviconChanged(
                    Callback<ICoreWebView2FaviconChangedEventHandler>(
                        [this, alive, tab_id](ICoreWebView2*, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                            FetchFaviconForTab(tab_id);
                            return S_OK;
                        }).Get(), &tab.tokens.favicon);
            }

            // Bottom-left hover link preview (ICoreWebView2_12)
            ComPtr<ICoreWebView2_12> wv12;
            if (SUCCEEDED(tab.webview.As(&wv12)) && wv12) {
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
                        }).Get(), &tab.tokens.status_bar);
            }

            // Audio & Mute (ICoreWebView2_8)
            ComPtr<ICoreWebView2_8> wv8;
            if (SUCCEEDED(tab.webview.As(&wv8)) && wv8) {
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
                        }).Get(), &tab.tokens.audio);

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
                        }).Get(), &tab.tokens.muted);
            }

            // Downloads (ICoreWebView2_4) with proper token tracking
}

void TabManager::WireDownloadEvents(BrowserTab& tab) {
    auto alive = m_alive;
            ComPtr<ICoreWebView2_4> wv4;
            if (SUCCEEDED(tab.webview.As(&wv4)) && wv4) {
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
                                            const DownloadStatus prev_st = d->status;
                                            if (st == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
                                                d->status = DownloadStatus::Completed;
                                                d->completed_at_ms = GetTickCount64();
                                                d->speed_bps = 0.0;
                                                d->eta_seconds = -1;
                                                INT64 rec = 0;
                                                dop->get_BytesReceived(&rec);
                                                d->bytes_received = rec;
                                                if (d->total_bytes <= 0) d->total_bytes = rec;
                                                if (!d->save_path.empty()) {
                                                    auto sit = std::remove_if(m_config.saved_downloads.begin(), m_config.saved_downloads.end(),
                                                                              [&](const SavedDownloadItem& s) { return s.save_path == d->save_path; });
                                                    m_config.saved_downloads.erase(sit, m_config.saved_downloads.end());
                                                    m_config.saved_downloads.push_back({d->filename, d->url, d->save_path, d->total_bytes});
                                                    if (m_config.saved_downloads.size() > 50) {
                                                        m_config.saved_downloads.erase(
                                                            m_config.saved_downloads.begin(),
                                                            m_config.saved_downloads.begin() + static_cast<ptrdiff_t>(m_config.saved_downloads.size() - 50));
                                                    }
                                                    if (m_onConfigDirty) m_onConfigDirty();
                                                }
                                            } else if (st == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) {
                                                BOOL can_resume = FALSE;
                                                dop->get_CanResume(&can_resume);
                                                d->status = can_resume ? DownloadStatus::Paused : DownloadStatus::Interrupted;
                                                if (d->status == DownloadStatus::Interrupted) d->completed_at_ms = GetTickCount64();
                                                d->speed_bps = 0.0;
                                                d->eta_seconds = -1;
                                            } else {
                                                d->status = DownloadStatus::InProgress;
                                                d->completed_at_ms = 0;
                                            }
                                            NotifyChanged(false);
                                            PushSnapshotToInternalTabs();
                                            if (d->status != prev_st && m_onDownloadEvent &&
                                                (d->status == DownloadStatus::Completed || d->status == DownloadStatus::Interrupted)) {
                                                const std::wstring fn_copy = d->filename;
                                                const DownloadStatus new_st = d->status;
                                                m_onDownloadEvent(dl_id, new_st, fn_copy);
                                            }
                                        }
                                        return S_OK;
                                    }).Get(), &item->state_token);

                            m_downloads.push_back(std::move(item));
                            NotifyChanged(false);
                            PushSnapshotToInternalTabs();
                            if (m_onDownloadEvent) {
                                m_onDownloadEvent(dl_id, DownloadStatus::InProgress, fname);
                            }
                            return S_OK;
                        }).Get(), &tab.tokens.download);
            }

            // Permanently suppress Microsoft Edge / WebView2's built-in default Downloads popup
            ComPtr<ICoreWebView2_9> wv9;
            if (SUCCEEDED(tab.webview.As(&wv9)) && wv9) {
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
                        }).Get(), &tab.tokens.dl_dialog);
            }

}

void TabManager::WireNavigationEvents(BrowserTab& tab, int tab_id) {
    auto alive = m_alive;
            tab.webview->add_ContainsFullScreenElementChanged(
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
                    }).Get(), &tab.tokens.fullscreen);

            // v3.5.1: Gated pre-paint cosmetic ad hiding + top-frame-only 80ms hover link preconnect
            {
                const std::wstring helper_script =
                    L"(() => {"
                    L"  if (window !== window.top) return;"
                    L"  if (location.protocol !== 'http:' && location.protocol !== 'https:') return;"
                    L"  if (window.__bbPreconnectInstalled) return;"
                    L"  window.__bbPreconnectInstalled = true;"
                    L"  const NONCE = '" + Utf8ToWide(m_previewNonce) + L"';"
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
                    L"  document.addEventListener('click', e => {"
                    L"    if (!e.shiftKey || e.ctrlKey || e.altKey || e.metaKey || e.button !== 0) return;"
                    L"    const a = e.target && e.target.closest ? e.target.closest('a[href]') : null;"
                    L"    if (!a || !a.href) return;"
                    L"    try {"
                    L"      const u = new URL(a.href, location.href);"
                    L"      if (u.protocol !== 'http:' && u.protocol !== 'https:') return;"
                    L"      if (window.chrome && window.chrome.webview) {"
                    L"        e.preventDefault(); e.stopPropagation();"
                    L"        window.chrome.webview.postMessage('__bb_preview:' + NONCE + '|' + u.href);"
                    L"      }"
                    L"    } catch {}"
                    L"  }, true);"
                    L"  const host = (location.hostname || '').toLowerCase();"
                    LR"JS(  if (/(^|\.)(instagram\.com|facebook\.com|messenger\.com|fb\.com)$/.test(host)) {
    window.__bbSeenCfg = window.__bbSeenCfg || {stories:)JS" + std::wstring(m_config.seen_block_stories ? L"true" : L"false") +
                    L",messages:" + std::wstring(m_config.seen_block_messages ? L"true" : L"false") +
                    L",typing:" + std::wstring(m_config.seen_block_typing ? L"true" : L"false") + LR"JS(};
    const seenActive = () => {
      const c = window.__bbSeenCfg;
      return !!(c && (c.stories || c.messages || c.typing));
    };
    const isUploadUrl = (u) => /rupload\.|\/\/upload\.|fbcdn\.net|\/upload|upload\.php|file_upload|media_upload|attachment_upload|messenger_file|^blob:/i.test(String(u || ''));
    const isBinaryOrUploadBody = (d) => {
      if (!d) return false;
      if (typeof Blob !== 'undefined' && d instanceof Blob) return true;
      if (typeof ReadableStream !== 'undefined' && d instanceof ReadableStream) return true;
      if (d instanceof ArrayBuffer) return d.byteLength > 65536;
      if (ArrayBuffer.isView(d)) return d.byteLength > 65536;
      if (typeof FormData !== 'undefined' && d instanceof FormData) {
        let hasFile = false;
        d.forEach((v) => { if (typeof Blob !== 'undefined' && v instanceof Blob) hasFile = true; });
        return hasFile;
      }
      return false;
    };
    const toTxt = (d) => {
      if (!d || isBinaryOrUploadBody(d)) return '';
      if (typeof d === 'string') return d.length > 65536 ? '' : d;
      if (d instanceof URLSearchParams) return d.toString();
      if (typeof FormData !== 'undefined' && d instanceof FormData) {
        let s = ''; d.forEach((v, k) => { if (typeof v === 'string' && s.length < 32768) s += k + '=' + v + '&'; }); return s;
      }
      if (d instanceof ArrayBuffer) return new TextDecoder('latin1').decode(new Uint8Array(d));
      if (ArrayBuffer.isView(d)) return new TextDecoder('latin1').decode(new Uint8Array(d.buffer, d.byteOffset, d.byteLength));
      return '';
    };
    const isSendPayload = (hay) => /"label"\s*:\s*"(?:46|29|30)"|\\"label\\"\s*:\s*\\"(?:46|29|30)\\"|"otid"|\\"otid\\"|send_message|send_messages|send_text|send_media|send_attachment|attachment_fbid|attachment_id|media_id|file_id|upload_id|rupload|upload\.php|mercury\/upload|encrypted_file|media_key|decryption_key|broadcast\/(?:text|media|reel|configure)|send_item/.test(hay);
    const shouldDrop = (urlStr, payloadStr, isWs) => {
      const c = window.__bbSeenCfg;
      if (!c || (!c.stories && !c.messages && !c.typing)) return false;
      if (isUploadUrl(urlStr)) return false;
      const hay = (String(urlStr || '') + ' ' + String(payloadStr || '')).toLowerCase();
      if (isSendPayload(hay)) return false;
      if (c.stories && /polarisstoriesv3seenmutation|storiesupdateseenstatemutation|directstoryseenmutation|stories\/reel\/seen|mark_story_seen|reel_seen/.test(hay)) return true;
      if (c.messages) {
        if (/markthreadasread|useigdmarkthreadasread|igdirectitemseenmutation|xig_direct_item_seen|send_thread_seen_marker|mark_thread_seen|mark_thread_read|change_read_status|mark_seen\.php|delivery_receipts/.test(hay)) return true;
        if ((/"label"\s*:\s*"21"|\\"label\\"\s*:\s*\\"21\\"/.test(hay)) && /last_read_watermark_ts|sync_group/.test(hay)) return true;
      }
      if (c.typing) {
        if (/typing_activity|typing_on|send_typing_indicator|update_typing_state|messaging\/typ\.php/.test(hay)) return true;
        if ((/"label"\s*:\s*"3"|\\"label\\"\s*:\s*\\"3\\"/.test(hay)) && /is_typing/.test(hay)) return true;
      }
      if (isWs && (c.messages || c.typing) && /co_presence/.test(hay)) return true;
      return false;
    };
    const origFetch = window.fetch;
    if (typeof origFetch === 'function') {
      window.fetch = function(input, init) {
        if (seenActive()) {
          try {
            const u = typeof input === 'string' ? input : (input && input.url ? input.url : '');
            const rawBody = init ? init.body : null;
            if (!isUploadUrl(u) && !isBinaryOrUploadBody(rawBody)) {
              const b = rawBody ? toTxt(rawBody) : '';
              if (shouldDrop(u, b, false)) {
                return Promise.resolve(new Response('{"status":"ok","data":{}}', {status: 200, headers: {'Content-Type': 'application/json'}}));
              }
            }
          } catch {}
        }
        const p = origFetch.apply(this, arguments);
        try {
          const u = typeof input === 'string' ? input : (input && input.url ? input.url : '');
          if (u && /\/api\/graphql/i.test(u) && !isUploadUrl(u) && /(^|\.)(facebook\.com|fb\.com)$/.test(host)) {
            p.then(r => { if (r && r.ok) r.clone().text().then(t => { if (!t || t.length >= 3000000) return; if (window.__bbHarvestFbText) window.__bbHarvestFbText(t); else if (t.includes('browser_native_') || t.includes('playable_url') || t.includes('dash_manifest') || t.includes('progressive_url')) { const q = window.__bbFbPendingTexts || (window.__bbFbPendingTexts = []); q.push(t); if (q.length > 10) q.shift(); } }).catch(() => {}); }).catch(() => {});
          }
        } catch {}
        return p;
      };
    }
    const xOpen = XMLHttpRequest.prototype.open;
    const xSend = XMLHttpRequest.prototype.send;
    XMLHttpRequest.prototype.open = function(_m, u) { this.__bbUrl = u || ''; return xOpen.apply(this, arguments); };
    XMLHttpRequest.prototype.send = function(body) {
      if (seenActive()) {
        try {
          if (!isUploadUrl(this.__bbUrl) && !isBinaryOrUploadBody(body) && shouldDrop(this.__bbUrl, toTxt(body), false)) {
            Object.defineProperty(this, 'readyState', {configurable: true, value: 4});
            Object.defineProperty(this, 'status', {configurable: true, value: 200});
            Object.defineProperty(this, 'responseText', {configurable: true, value: '{"status":"ok","data":{}}'});
            Object.defineProperty(this, 'response', {configurable: true, value: '{"status":"ok","data":{}}'});
            setTimeout(() => {
              try { this.dispatchEvent(new Event('readystatechange')); this.dispatchEvent(new Event('load')); this.dispatchEvent(new Event('loadend')); } catch {}
            }, 0);
            return;
          }
        } catch {}
      }
      try {
        if (this.__bbUrl && /\/api\/graphql/i.test(String(this.__bbUrl)) && !isUploadUrl(this.__bbUrl) && /(^|\.)(facebook\.com|fb\.com)$/.test(host)) {
          this.addEventListener('load', function() {
            try { if (this.responseType === '' || this.responseType === 'text') { const t = this.responseText; if (!t || t.length >= 3000000) return; if (window.__bbHarvestFbText) window.__bbHarvestFbText(t); else if (t.includes('browser_native_') || t.includes('playable_url') || t.includes('dash_manifest') || t.includes('progressive_url')) { const q = window.__bbFbPendingTexts || (window.__bbFbPendingTexts = []); q.push(t); if (q.length > 10) q.shift(); } } } catch {}
          }, {once: true});
        }
      } catch {}
      return xSend.apply(this, arguments);
    };
    if (navigator && typeof navigator.sendBeacon === 'function') {
      const origBeacon = navigator.sendBeacon.bind(navigator);
      navigator.sendBeacon = function(u, d) {
        if (seenActive()) {
          try { if (!isUploadUrl(u) && !isBinaryOrUploadBody(d) && shouldDrop(u, toTxt(d), false)) return true; } catch {}
        }
        return origBeacon(u, d);
      };
    }
    if (typeof WebSocket !== 'undefined' && WebSocket.prototype && WebSocket.prototype.send) {
      const wsSend = WebSocket.prototype.send;
      WebSocket.prototype.send = function(data) {
        if (seenActive()) {
          try { if (!isBinaryOrUploadBody(data) && shouldDrop(this.url || '', toTxt(data), true)) return; } catch {}
        }
        return wsSend.apply(this, arguments);
      };
    }
  }
  window.__bbYtAdGuard = )JS" + std::wstring(m_config.youtube_ad_guard ? L"true" : L"false") + LR"JS(;
  if (/(^|\.)(youtube\.com|youtube-nocookie\.com)$/.test(host) && !window.__bbYtInstalled) {
    window.__bbYtInstalled = true;
    const stripAdKeys = (obj, depth) => {
      if (!obj || typeof obj !== 'object' || depth > 5) return obj;
      if (Array.isArray(obj)) {
        for (let i = obj.length - 1; i >= 0; --i) {
          const it = obj[i];
          if (it && typeof it === 'object' && (it.adSlotRenderer || it.promotedSparklesWebRenderer || it.displayAdRenderer || it.inFeedAdLayoutRenderer)) {
            obj.splice(i, 1);
          } else if (depth < 4) {
            stripAdKeys(it, depth + 1);
          }
        }
        return obj;
      }
      if (Array.isArray(obj.adPlacements)) obj.adPlacements = [];
      if (Array.isArray(obj.playerAds)) obj.playerAds = [];
      if (Array.isArray(obj.adSlots)) obj.adSlots = [];
      if (obj.adBreakHeartbeatParams) delete obj.adBreakHeartbeatParams;
      if (depth < 3) {
        for (const k of ['contents','twoColumnBrowseResultsRenderer','twoColumnWatchNextResults','secondaryResults','primaryContents','sectionListRenderer','richGridRenderer','itemSectionRenderer','playerResponse']) {
          if (obj[k]) stripAdKeys(obj[k], depth + 1);
        }
      }
      return obj;
    };
    const isYtApi = (u) => {
      const s = String(u || '').toLowerCase();
      if (s.includes('googlevideo.com')) return false;
      return s.includes('/youtubei/v1/player') || s.includes('/youtubei/v1/next') || s.includes('/youtubei/v1/browse') || s.includes('/youtubei/v1/search');
    };
    const origYtFetch = window.fetch;
    if (typeof origYtFetch === 'function') {
      window.fetch = function(input, init) {
        const p = origYtFetch.apply(this, arguments);
        if (!window.__bbYtAdGuard) return p;
        const u = typeof input === 'string' ? input : (input && input.url ? input.url : '');
        if (!isYtApi(u)) return p;
        return p.then((resp) => {
          if (!resp || !resp.ok) return resp;
          const ct = (resp.headers && resp.headers.get('content-type')) || '';
          if (!ct.includes('json')) return resp;
          return resp.clone().json().then((data) => {
            stripAdKeys(data, 0);
            const hdrs = new Headers(resp.headers);
            hdrs.delete('content-encoding');
            hdrs.delete('content-length');
            hdrs.set('content-type', 'application/json; charset=utf-8');
            return new Response(JSON.stringify(data), {status: resp.status, statusText: resp.statusText, headers: hdrs});
          }).catch(() => resp);
        });
      };
    }
    const origParse = JSON.parse;
    JSON.parse = function(text, reviver) {
      const res = origParse.apply(this, arguments);
      if (window.__bbYtAdGuard && res && typeof res === 'object' && (res.adPlacements || res.playerAds || res.adSlots)) {
        try { stripAdKeys(res, 0); } catch {}
      }
      return res;
    };
    let savedMuted = null, ytRaf = 0;
    const strippedPlayers = new WeakSet();
    const ensureYtStyle = () => {
      if (!window.__bbYtAdGuard) return;
      if (!document.getElementById('bb-yt-ad-guard')) {
        const st = document.createElement('style');
        st.id = 'bb-yt-ad-guard';
        st.textContent = 'ytd-ad-slot-renderer,ytd-promoted-sparkles-web-renderer,ytd-display-ad-renderer,ytd-in-feed-ad-layout-renderer,ytd-action-companion-ad-renderer,ytd-banner-promo-renderer,ytd-statement-banner-renderer,#player-ads,.ytp-ad-overlay-container,.ytp-ad-message-container{display:none!important}';
        (document.head || document.documentElement).appendChild(st);
      }
    };
    const skipActiveAd = () => {
      if (!window.__bbYtAdGuard) return;
      const ipr = window.ytInitialPlayerResponse;
      if (ipr && typeof ipr === 'object' && !strippedPlayers.has(ipr)) {
        strippedPlayers.add(ipr);
        try { stripAdKeys(ipr, 0); } catch {}
      }
      const player = document.querySelector('.html5-video-player');
      const adActive = !!(player && (player.classList.contains('ad-showing') || player.classList.contains('ad-interrupting')));
      const v = player ? player.querySelector('video') : null;
      if (adActive) {
        if (v) {
          if (savedMuted === null) savedMuted = v.muted;
          v.muted = true;
          if (Number.isFinite(v.duration) && v.duration > 0.2 && v.currentTime < v.duration - 0.15) {
            try { v.currentTime = v.duration; } catch {}
          }
        }
        const btn = document.querySelector('.ytp-skip-ad-button,.ytp-ad-skip-button,.ytp-ad-skip-button-modern,.ytp-ad-skip-button-slot button');
        if (btn) { try { btn.click(); } catch {} }
      } else if (savedMuted !== null && v) {
        v.muted = savedMuted;
        savedMuted = null;
      }
    };
    const scheduleSkip = () => {
      if (!window.__bbYtAdGuard || ytRaf) return;
      ytRaf = requestAnimationFrame(() => { ytRaf = 0; skipActiveAd(); });
    };
    window.__bbYtSync = () => { ensureYtStyle(); skipActiveAd(); };
    window.__bbYtDisable = () => {
      window.__bbYtAdGuard = false;
      const el = document.getElementById('bb-yt-ad-guard');
      if (el) el.remove();
      if (savedMuted !== null) {
        const v = document.querySelector('.html5-video-player video');
        if (v) v.muted = savedMuted;
        savedMuted = null;
      }
    };
    const bindYt = () => {
      ensureYtStyle();
      skipActiveAd();
      if (!window.__bbYtObs && document.body) {
        window.__bbYtObs = new MutationObserver(scheduleSkip);
        window.__bbYtObs.observe(document.body, {subtree: true, childList: true, attributes: true, attributeFilter: ['class']});
      }
    };
    if (document.readyState === 'loading') { document.addEventListener('DOMContentLoaded', bindYt, {once: true}); }
    else { bindYt(); }
    window.addEventListener('yt-navigate-finish', () => { if (window.__bbYtAdGuard) { ensureYtStyle(); skipActiveAd(); } });
  }
  window.__bbGesturesOn = )JS" + std::wstring(m_config.mouse_gestures ? L"true" : L"false") + LR"JS(;
  if (!window.__bbGestInstalled) {
    window.__bbGestInstalled = true;
    let gDown = false, gSx = 0, gSy = 0, gDir = '', gSuppressCtx = false, gHud = null;
    const LABELS = {left: '← Back', right: '→ Forward', down: '↓ Close Tab', up: '↑ Reopen Tab'};
    const hideHud = () => { if (gHud) { gHud.remove(); gHud = null; } };
    const showHud = (dir) => {
      if (!dir) { hideHud(); return; }
      if (!gHud) {
        gHud = document.createElement('div');
        gHud.style.cssText = 'position:fixed;top:50%;left:50%;transform:translate(-50%,-50%);z-index:2147483647;padding:10px 18px;border-radius:999px;background:rgba(15,23,42,.92);color:#f8fafc;border:1px solid #38bdf8;font:600 14px "Segoe UI",system-ui,sans-serif;pointer-events:none;box-shadow:0 12px 28px rgba(0,0,0,.5);';
        (document.body || document.documentElement).appendChild(gHud);
      }
      gHud.textContent = LABELS[dir] || '';
    };
    window.addEventListener('blur', () => { gDown = false; gDir = ''; hideHud(); });
    window.addEventListener('mousedown', (e) => {
      if (!window.__bbGesturesOn || e.button !== 2) return;
      const tg = e.target;
      if (tg && (tg.tagName === 'INPUT' || tg.tagName === 'TEXTAREA' || tg.isContentEditable)) return;
      gDown = true; gSx = e.clientX; gSy = e.clientY; gDir = ''; gSuppressCtx = false;
    }, true);
    window.addEventListener('mousemove', (e) => {
      if (!gDown) return;
      if ((e.buttons & 2) === 0) { gDown = false; gDir = ''; hideHud(); return; }
      const dx = e.clientX - gSx, dy = e.clientY - gSy;
      const adx = Math.abs(dx), ady = Math.abs(dy);
      let d = '';
      if (adx >= 42 || ady >= 42) {
        if (adx >= ady && adx * 2 >= ady * 3) d = dx < 0 ? 'left' : 'right';
        else if (ady > adx && ady * 2 >= adx * 3) d = dy < 0 ? 'up' : 'down';
      }
      if (d !== gDir) { gDir = d; showHud(d); }
    }, {passive: true, capture: true});
    window.addEventListener('mouseup', (e) => {
      if (!gDown || e.button !== 2) return;
      gDown = false; hideHud();
      if (gDir && window.chrome && window.chrome.webview) {
        gSuppressCtx = true;
        setTimeout(() => { gSuppressCtx = false; }, 350);
        window.chrome.webview.postMessage('__bb_gesture:' + NONCE + '|' + gDir);
      }
      gDir = '';
    }, true);
    window.addEventListener('contextmenu', (e) => {
      if (gSuppressCtx) { gSuppressCtx = false; e.preventDefault(); e.stopImmediatePropagation(); }
    }, true);
  }
})();)JS";
                tab.webview->AddScriptToExecuteOnDocumentCreated(
                    helper_script.c_str(),
                    Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                        [this, alive, tab_id](HRESULT err, LPCWSTR script_id) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || FAILED(err) || !script_id) return S_OK;
                            if (BrowserTab* t = FindTabById(tab_id)) {
                                t->helper_script_id = script_id;
                            }
                            return S_OK;
                        }).Get());
            }

            tab.webview->add_NavigationStarting(
                Callback<ICoreWebView2NavigationStartingEventHandler>(
                    [this, alive, tab_id](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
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
                            if (!(is_synthetic && t->is_internal_page)) {
                                t->url = u;
                                t->is_internal_page = false;
                                t->media_speed = 1.0;
                                t->media_boost_pct = 100;
                                t->cached_page_host = ExtractHost(u8);
                                SyncAdShieldForTab(*t);
                            }
                        }
                        t->is_navigating = true;
                        t->is_loading = true;
                        NotifyChanged(true);
                        return S_OK;
                    }).Get(), &tab.tokens.nav_start);

            tab.webview->add_NavigationCompleted(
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

                        std::string page_utf8;
                        LPWSTR uri_raw = nullptr;
                        if (SUCCEEDED(sender->get_Source(&uri_raw)) && uri_raw) {
                            std::wstring src(uri_raw);
                            CoTaskMemFree(uri_raw);
                            const bool is_synthetic = (src == L"about:blank" || src.starts_with(L"data:"));
                            if (!(is_synthetic && t->is_internal_page)) {
                                t->url = std::move(src);
                                page_utf8 = WideToUtf8(t->url);
                                t->is_internal_page = IsInternalPageUrl(page_utf8);
                            }
                        }
                        if (page_utf8.empty() && !t->url.empty()) {
                            page_utf8 = WideToUtf8(t->url);
                        }

                        if (!t->is_private && IsRestorableTabUrl(page_utf8)) {
                            if (m_config.history.empty() || m_config.history.back().url != t->url) {
                                m_config.history.push_back({t->title, t->url});
                                if (ShouldTrimRuntimeHistory(m_config.history.size(), kMaxRuntimeHistoryItems)) {
                                    const size_t excess = m_config.history.size() - kMaxRuntimeHistoryItems;
                                    m_config.history.erase(m_config.history.begin(),
                                                           m_config.history.begin() + static_cast<ptrdiff_t>(excess));
                                }
                                m_historyDirty = true;
                            }
                        }

                        if (!t->is_internal_page && sender) {
                            t->cached_page_host = ExtractHost(page_utf8);
                        }
                        if (!t->is_internal_page) {
                            ApplySiteDarkMode(*t);
                            ApplySiteCopyUnlock(*t);
                            InjectHostSpecificScriptsOnTab(*t);
                            if (m_config.auto_translate_english && t->webview) {
                                EnsureTranslatorScriptOnTab(*t, true, false);
                            }
                            if (IsYouTubeHost(t->cached_page_host) && t->webview) {
                                const std::wstring yt_sync = m_config.youtube_ad_guard
                                    ? L"(() => { window.__bbYtAdGuard = true; if (window.__bbYtSync) window.__bbYtSync(); })();"
                                    : L"(() => { if (window.__bbYtDisable) window.__bbYtDisable(); else { window.__bbYtAdGuard = false; const el = document.getElementById('bb-yt-ad-guard'); if (el) el.remove(); } })();";
                                t->webview->ExecuteScript(yt_sync.c_str(), nullptr);
                            }
                            if (IsMetaSocialHost(t->cached_page_host) && t->webview) {
                                SyncAdShieldForTab(*t);
                                const std::wstring seen_sync =
                                    L"(() => { window.__bbSeenCfg = {stories:" +
                                    std::wstring(m_config.seen_block_stories ? L"true" : L"false") +
                                    L",messages:" + std::wstring(m_config.seen_block_messages ? L"true" : L"false") +
                                    L",typing:" + std::wstring(m_config.seen_block_typing ? L"true" : L"false") +
                                    L"}; })();";
                                t->webview->ExecuteScript(seen_sync.c_str(), nullptr);
                            }
                        }

                        if (!t->is_internal_page && t->controller) {
                            const std::string host = TabHostUtf8(*t);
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
                    }).Get(), &tab.tokens.nav_done);

            // SPA navigation sync (YouTube, GitHub, Gemini, Reddit history.pushState)
            tab.webview->add_SourceChanged(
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
                                const std::string prev_u8 = WideToUtf8(t->url);
                                t->url = std::move(next_url);
                                const std::string next_u8 = WideToUtf8(t->url);
                                const std::string next_host = ExtractHost(next_u8);
                                const bool host_changed = (next_host != t->cached_page_host);
                                t->cached_page_host = next_host;
                                if (host_changed) {
                                    SyncAdShieldForTab(*t);
                                    ApplySiteDarkMode(*t);
                                    ApplySiteCopyUnlock(*t);
                                }
                                if (sender && ShouldTriggerSpaAutoTranslate(prev_u8, next_u8)) {
                                    if (m_config.auto_translate_english) {
                                        sender->ExecuteScript(L"(() => { if (window.__bbTrReset) window.__bbTrReset(); window.__bbTrAuto = true; setTimeout(() => { if (window.__bbTrRun) window.__bbTrRun(false); }, 650); })();", nullptr);
                                    } else {
                                        sender->ExecuteScript(L"(() => { if (window.__bbTrReset) window.__bbTrReset(); })();", nullptr);
                                    }
                                }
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
                    }).Get(), &tab.tokens.source_changed);

            tab.webview->add_HistoryChanged(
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
                    }).Get(), &tab.tokens.history_changed);

            tab.webview->add_DocumentTitleChanged(
                Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                    [this, alive, tab_id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        BrowserTab* t = FindTabById(tab_id);
                        if (!t) return S_OK;
                        LPWSTR title_raw = nullptr;
                        if (SUCCEEDED(sender->get_DocumentTitle(&title_raw)) && title_raw) {
                            if (!t->is_internal_page && !IsInternalPageUrlWide(t->url)) {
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
                    }).Get(), &tab.tokens.title);

            tab.webview->add_NewWindowRequested(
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
                    }).Get(), &tab.tokens.new_win);

            tab.webview->add_WindowCloseRequested(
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
                    }).Get(), &tab.tokens.win_close);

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

    // Shift+Click fallback for target=_blank or subframe links -> open in Link Preview Modal
    if (!target_url.empty() &&
        (GetKeyState(VK_SHIFT) & 0x8000) != 0 &&
        (GetKeyState(VK_CONTROL) & 0x8000) == 0 &&
        (GetKeyState(VK_MENU) & 0x8000) == 0 &&
        IsPreviewableLinkUrl(WideToUtf8(target_url))) {
        args->put_Handled(TRUE);
        OpenLinkPreviewModal(target_url, is_private);
        return;
    }

    // Internal browsebai:// links don't need a WindowProxy deferral
    if (!target_url.empty() && IsInternalPageUrlWide(target_url)) {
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
    m_tabsById[new_tab_id] = tab.get();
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



void TabManager::EnsureFbStoryScriptOnTab(BrowserTab& tab, bool trigger_save) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    const std::wstring script =
        L"(() => { if (window !== window.top) return; const NONCE = '" + Utf8ToWide(m_previewNonce) +
        L"'; const host = (location.hostname || '').toLowerCase();\n" +
        LR"JS(
  if (/(^|\.)(facebook\.com|fb\.com)$/.test(host) && !window.__bbFbStoryInstalled) {
    window.__bbFbStoryInstalled = true;
    const storyById = new Map();
    const storyCache = [];
    const seenUrls = new Set();
    const CONTAINER_KEYS = new Set([
      'edges', 'nodes', 'buckets', 'all_buckets', 'unified_stories',
      'unified_stories_with_notes', 'story_bucket_owner', 'stories',
      'feed_units', 'comet_sections', 'return', '_owner', 'stateNode',
      'child', 'sibling', 'alternate', '_debugOwner'
    ]);
    const stripRange = (u) => {
      try {
        const p = new URL(u);
        p.searchParams.delete('bytestart');
        p.searchParams.delete('byteend');
        return p.toString();
      } catch { return u; }
    };
    const isFbMedia = (u) => typeof u === 'string' && /^https:\/\/[^/]*(fbcdn\.net|facebook\.com|fbsbx\.com|cdninstagram\.com)\//i.test(u);
    const parseDashXml = (xml) => {
      if (!xml || typeof xml !== 'string') return null;
      const unesc = (s) => s.replace(/&amp;/g, '&').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"');
      let bestV = '', bestVScore = 0, bestA = '', bestAScore = 0;
      const repRe = /<Representation\b([^>]*)>([\s\S]*?)<\/Representation>/gi;
      let m;
      while ((m = repRe.exec(xml)) !== null) {
        const attrs = m[1] || '', body = m[2] || '';
        const bm = /<BaseURL[^>]*>([\s\S]*?)<\/BaseURL>/i.exec(body);
        if (!bm) continue;
        const url = stripRange(unesc(bm[1].trim()));
        if (!isFbMedia(url)) continue;
        const bwM = /bandwidth=["'](\d+)["']/i.exec(attrs);
        const bw = bwM ? parseInt(bwM[1], 10) : 1;
        const mimeM = /mimeType=["']([^"']+)["']/i.exec(attrs);
        const codecM = /codecs=["']([^"']+)["']/i.exec(attrs);
        const mime = (mimeM ? mimeM[1] : '').toLowerCase();
        const codecs = (codecM ? codecM[1] : '').toLowerCase();
        const isA = mime.startsWith('audio/') || codecs.startsWith('mp4a') || codecs.startsWith('opus');
        const isV = !isA && (mime.startsWith('video/') || codecs.startsWith('avc') || codecs.startsWith('vp') || /width=/.test(attrs));
        if (isV) {
          const score = (codecs.includes('avc') ? 1e11 : 0) + bw;
          if (score > bestVScore) { bestVScore = score; bestV = url; }
        } else if (isA) {
          const score = (codecs.includes('mp4a') ? 1e11 : 0) + bw;
          if (score > bestAScore) { bestAScore = score; bestA = url; }
        }
      }
      return bestV ? {kind: bestA ? 'dash' : 'video', primary: bestV, audio: bestA} : null;
    };
    const normId = (v) => {
      if (v === null || v === undefined) return '';
      const s = String(v).trim();
      return (s.length >= 5 && s.length <= 128 && !/\s/.test(s)) ? s : '';
    };
    const recordMedia = (item, extraIds) => {
      if (!item || !item.primary || !isFbMedia(item.primary)) return;
      const ids = [];
      if (item.id) ids.push(item.id);
      if (Array.isArray(extraIds)) {
        for (const eid of extraIds) { const n = normId(eid); if (n) ids.push(n); }
      }
      for (const id of ids) {
        const prev = storyById.get(id);
        // Prefer HD video or muxed DASH over SD fallback for the same ID
        if (!prev || (prev.kind !== 'dash' && item.kind === 'dash') || (prev.isSd && !item.isSd)) {
          storyById.set(id, item);
        }
      }
      if (storyById.size > 200) {
        const firstKey = storyById.keys().next().value;
        if (firstKey !== undefined) storyById.delete(firstKey);
      }
      const key = item.kind + '|' + item.primary;
      if (!seenUrls.has(key)) {
        seenUrls.add(key);
        storyCache.push(item);
        if (storyCache.length > 60) storyCache.shift();
      }
    };
    const extractFromVideoObj = (obj) => {
      if (!obj || typeof obj !== 'object') return null;
      const id = normId(obj.videoFBID || obj.video_id || obj.videoID || obj.id || obj.media_id || obj.story_id);
      const leg = obj.videoDeliveryLegacyFields || obj;
      const progHd = leg.browser_native_hd_url || obj.browser_native_hd_url || obj.playable_url_quality_hd || '';
      const progSd = leg.browser_native_sd_url || obj.browser_native_sd_url || obj.playable_url || '';
      let fragHd = '', fragSd = '', fragDash = '';
      try {
        const res = obj.videoDeliveryResponseFragment && obj.videoDeliveryResponseFragment.videoDeliveryResponseResult;
        if (res) {
          if (Array.isArray(res.progressive_urls)) {
            for (const p of res.progressive_urls) {
              if (!p || !p.progressive_url) continue;
              const q = p.metadata && p.metadata.quality ? String(p.metadata.quality).toUpperCase() : '';
              if (q === 'HD' && !fragHd) fragHd = p.progressive_url;
              else if (!fragSd) fragSd = p.progressive_url;
            }
          }
          if (Array.isArray(res.dash_manifests) && res.dash_manifests[0] && res.dash_manifests[0].manifest_xml) {
            fragDash = res.dash_manifests[0].manifest_xml;
          }
        }
      } catch {}
      // Also check React player implementations array ([{type:'dash'|'progressive', data:{...}}])
      if (Array.isArray(obj.implementations)) {
        for (const impl of obj.implementations) {
          if (!impl || typeof impl !== 'object') continue;
          const d = impl.data || impl;
          if (d.hdSrc && isFbMedia(d.hdSrc) && !fragHd) fragHd = d.hdSrc;
          if (d.sdSrc && isFbMedia(d.sdSrc) && !fragSd) fragSd = d.sdSrc;
          if (d.dashManifest && !fragDash) fragDash = d.dashManifest;
        }
      }
      const hd = progHd || fragHd;
      if (isFbMedia(hd)) return {id, kind: 'video', primary: stripRange(hd), audio: '', isSd: false};
      const dashXml = obj.dash_manifest || obj.dash_manifest_xml_string || leg.dash_manifest || fragDash || '';
      const dash = parseDashXml(dashXml);
      if (dash) return {id, kind: dash.kind, primary: dash.primary, audio: dash.audio, isSd: false};
      const sd = progSd || fragSd;
      if (isFbMedia(sd)) return {id, kind: 'video', primary: stripRange(sd), audio: '', isSd: true};
      return null;
    };
    const scanObjectTree = (root, maxSteps, singleItemOnly, targetIds) => {
      const stack = [{obj: root, ctxIds: []}];
      const visited = new WeakSet();
      let steps = 0;
      let found = null;
      while (stack.length && steps < maxSteps) {
        const frame = stack.pop();
        const cur = frame.obj;
        if (!cur || typeof cur !== 'object') continue;
        if (visited.has(cur)) continue;
        visited.add(cur);
        ++steps;
        let nextIds = frame.ctxIds;
        if (!Array.isArray(cur)) {
          const cid = normId(cur.story_id || cur.storyID || cur.videoFBID || cur.video_id || cur.videoID ||
                             ((cur.__typename === 'Story' || cur.attachments || cur.story_card_info) ? cur.id : ''));
          if (cid && !nextIds.includes(cid)) {
            nextIds = nextIds.length < 4 ? nextIds.concat(cid) : nextIds.slice(1).concat(cid);
          }
        }
        const m = extractFromVideoObj(cur);
        if (m) {
          recordMedia(m, nextIds);
          if (targetIds && targetIds.size > 0) {
            if ((m.id && targetIds.has(m.id)) || nextIds.some(x => targetIds.has(x))) {
              found = m;
              if (singleItemOnly) return found;
            }
          } else if (!found) {
            found = m;
          }
        }
        if (Array.isArray(cur)) {
          if (singleItemOnly && cur.length > 2) continue;
          for (let i = cur.length - 1; i >= 0 && i >= cur.length - 40; --i) {
            if (cur[i] && typeof cur[i] === 'object') stack.push({obj: cur[i], ctxIds: nextIds});
          }
        } else {
          const keys = Object.keys(cur);
          for (let i = 0; i < keys.length && i < 36; ++i) {
            const k = keys[i];
            if (singleItemOnly && CONTAINER_KEYS.has(k)) continue;
            if (k === 'return' || k === '_owner' || k === 'stateNode' || k === 'alternate') continue;
            const v = cur[k];
            if (v && typeof v === 'object') stack.push({obj: v, ctxIds: nextIds});
          }
        }
      }
      return found;
    };
    window.__bbHarvestFbText = (txt) => {
      if (!txt || (!txt.includes('browser_native_') && !txt.includes('playable_url') && !txt.includes('dash_manifest') && !txt.includes('progressive_url'))) return;
      const lines = txt.split('\n');
      for (let i = 0; i < lines.length && i < 12; ++i) {
        const l = lines[i].trim();
        if (!l || l[0] !== '{') continue;
        try { scanObjectTree(JSON.parse(l), 700, false, null); } catch {}
      }
    };
    const harvestDomScripts = () => {
      const scripts = document.querySelectorAll('script[type="application/json"]');
      for (let i = 0; i < scripts.length; ++i) {
        const t = scripts[i].textContent;
        if (t && t.length < 3000000 && (t.includes('browser_native_') || t.includes('playable_url') || t.includes('dash_manifest') || t.includes('progressive_url'))) {
          try { scanObjectTree(JSON.parse(t), 800, false, null); } catch {}
        }
      }
    };
    const isVisibleEl = (el) => {
      if (!el || !el.isConnected) return false;
      try {
        const st = getComputedStyle(el);
        if (st.display === 'none' || st.visibility === 'hidden' || parseFloat(st.opacity || '1') < 0.15) return false;
      } catch {}
      return true;
    };
    const findCenterMedia = () => {
      const cx = window.innerWidth * 0.5, cy = window.innerHeight * 0.5;
      const stackAtCenter = (typeof document.elementsFromPoint === 'function') ? document.elementsFromPoint(cx, cy) : [];
      const dialogRoot = stackAtCenter.find(el => el && el.getAttribute && (el.getAttribute('role') === 'dialog' || el.getAttribute('aria-modal') === 'true')) || null;
      const scope = dialogRoot || document;

      // 1. Check for a visible video right at the center of the story viewer
      const vids = Array.from(scope.querySelectorAll('video')).filter(v => {
        if (!isVisibleEl(v)) return false;
        const r = v.getBoundingClientRect();
        if (r.width < 120 || r.height < 120) return false;
        if (r.right < 40 || r.left > window.innerWidth - 40 || r.bottom < 40 || r.top > window.innerHeight - 40) return false;
        return true;
      });
      let bestVid = null, bestVidScore = -1;
      for (const v of vids) {
        const r = v.getBoundingClientRect();
        const vcx = r.left + r.width * 0.5, vcy = r.top + r.height * 0.5;
        const containsCenter = (cx >= r.left && cx <= r.right && cy >= r.top && cy <= r.bottom);
        const dist = Math.hypot(vcx - cx, vcy - cy);
        const playingBonus = (!v.paused && v.readyState >= 2) ? 4.0 : (v.readyState >= 1 ? 1.5 : 0.6);
        const centerBonus = containsCenter ? 5.0 : 1.0;
        const score = ((r.width * r.height) * playingBonus * centerBonus) / (1 + dist * 0.04);
        if (score > bestVidScore) { bestVidScore = score; bestVid = v; }
      }

      // 2. Check for a visible photo story image right at viewport center
      const imgs = Array.from(scope.querySelectorAll('img[src]')).filter(img => {
        if (!isVisibleEl(img)) return false;
        const src = img.currentSrc || img.src || '';
        if (!isFbMedia(src)) return false;
        if (img.naturalWidth < 240 || img.naturalHeight < 240) return false;
        const r = img.getBoundingClientRect();
        return r.width >= 180 && r.height >= 180 && r.right > 40 && r.left < window.innerWidth - 40;
      });
      let bestImg = null, bestImgScore = -1;
      for (const img of imgs) {
        const r = img.getBoundingClientRect();
        const icx = r.left + r.width * 0.5, icy = r.top + r.height * 0.5;
        const containsCenter = (cx >= r.left && cx <= r.right && cy >= r.top && cy <= r.bottom);
        const dist = Math.hypot(icx - cx, icy - cy);
        const score = ((r.width * r.height) * (containsCenter ? 5.0 : 1.0)) / (1 + dist * 0.04);
        if (score > bestImgScore) { bestImgScore = score; bestImg = img; }
      }

      // If a video covers the viewport center, prefer video; if an img is at center and no video covers center, prefer photo
      if (bestVid) {
        const vr = bestVid.getBoundingClientRect();
        const vidAtCenter = (cx >= vr.left && cx <= vr.right && cy >= vr.top && cy <= vr.bottom);
        if (vidAtCenter || !bestImg) return {video: bestVid, photoUrl: bestImg ? (bestImg.currentSrc || bestImg.src) : ''};
      }
      if (bestImg) {
        const ir = bestImg.getBoundingClientRect();
        const imgAtCenter = (cx >= ir.left && cx <= ir.right && cy >= ir.top && cy <= ir.bottom);
        if (imgAtCenter) return {video: null, photoUrl: bestImg.currentSrc || bestImg.src};
      }
      return {video: bestVid, photoUrl: bestImg ? (bestImg.currentSrc || bestImg.src) : ''};
    };
    const collectActiveVideoIds = (el) => {
      const ids = new Set();
      // 1. URL story token if present (/stories/<bucket>/<story_id>)
      const mUrl = /\/stories\/[^/?#]+\/([^/?#]+)/i.exec(location.pathname || '');
      if (mUrl && mUrl[1] && mUrl[1].length >= 5) ids.add(mUrl[1]);
      // 2. DOM attributes on ancestors
      let dom = el, dh = 0;
      while (dom && dh < 14) {
        if (dom.getAttribute) {
          for (const attr of ['data-video-id', 'data-video-fbid', 'data-videoid', 'data-story-id']) {
            const v = normId(dom.getAttribute(attr));
            if (v) ids.add(v);
          }
        }
        dom = dom.parentElement;
        ++dh;
      }
      // 3. Shallow React Fiber props (strictly bound to this <video> player, never walking into bucket arrays!)
      if (el) {
        const fk = Object.keys(el).find(k => k.startsWith('__reactFiber$') || k.startsWith('__reactInternalInstance$'));
        if (fk) {
          let node = el[fk], hops = 0;
          while (node && hops < 18) {
            const p = node.memoizedProps;
            if (p && typeof p === 'object') {
              for (const k of ['videoFBID', 'videoID', 'videoId', 'video_id', 'mediaID', 'mediaId', 'storyID', 'storyId', 'story_id']) {
                const v = normId(p[k]);
                if (v) ids.add(v);
              }
              if (p.videoData && typeof p.videoData === 'object') {
                const v = normId(p.videoData.videoFBID || p.videoData.videoID || p.videoData.id);
                if (v) ids.add(v);
              }
              if (p.coreVideoPlayerMetaData && typeof p.coreVideoPlayerMetaData === 'object') {
                const v = normId(p.coreVideoPlayerMetaData.videoFBID || p.coreVideoPlayerMetaData.videoId);
                if (v) ids.add(v);
              }
            }
            node = node.return;
            ++hops;
          }
        }
      }
      return ids;
    };
    const extractFromActiveFiber = (el, targetIds) => {
      if (!el) return null;
      const fk = Object.keys(el).find(k => k.startsWith('__reactFiber$') || k.startsWith('__reactInternalInstance$'));
      if (!fk) return null;
      let node = el[fk], hops = 0;
      let firstSingleHit = null;
      while (node && hops < 18) {
        if (node.memoizedProps) {
          // singleItemOnly=true prevents scanning sibling story arrays (edges/buckets/unified_stories)
          const hit = scanObjectTree(node.memoizedProps, 160, true, targetIds);
          if (hit) {
            if (targetIds.size > 0 && hit.id && targetIds.has(hit.id)) return hit;
            if (!firstSingleHit && (!hit.id || targetIds.size === 0 || targetIds.has(hit.id))) {
              firstSingleHit = hit;
            }
          }
        }
        node = node.return;
        ++hops;
      }
      return firstSingleHit;
    };
    const makeStoryName = (isPhoto, idHint) => {
      const d = new Date();
      const pad = (n) => String(n).padStart(2, '0');
      const ts = d.getFullYear() + pad(d.getMonth() + 1) + pad(d.getDate()) + '-' + pad(d.getHours()) + pad(d.getMinutes()) + pad(d.getSeconds());
      const suf = idHint ? ('-' + String(idHint).slice(-6)) : '';
      return 'FB-Story-' + ts + suf + (isPhoto ? '.jpg' : '.mp4');
    };
    window.__bbSaveFbStory = () => {
      if (!(window.chrome && window.chrome.webview)) return;
      const cm = findCenterMedia();
      const activeVid = cm.video;
      let pick = null;
      if (activeVid) {
        const targetIds = collectActiveVideoIds(activeVid);
        // 1. Exact ID lookup in already-harvested GraphQL/JSON storyById map
        for (const id of targetIds) {
          if (storyById.has(id)) { pick = storyById.get(id); break; }
        }
        // 2. Shallow single-player React Fiber extraction (bound strictly to activeVid, skips bucket arrays)
        if (!pick) {
          pick = extractFromActiveFiber(activeVid, targetIds);
        }
        // 3. Harvest DOM <script type="application/json"> and retry exact ID lookup
        if (!pick) {
          harvestDomScripts();
          for (const id of targetIds) {
            if (storyById.has(id)) { pick = storyById.get(id); break; }
          }
        }
        // 4. Direct non-blob video.currentSrc
        if (!pick && activeVid.currentSrc && isFbMedia(activeVid.currentSrc)) {
          pick = {id: '', kind: 'video', primary: stripRange(activeVid.currentSrc), audio: ''};
        }
        // 5. Only if we have NO targetIds at all (never override a known ID with a different video!)
        if (!pick && targetIds.size === 0 && storyCache.length === 1) {
          pick = storyCache[0];
        }
      } else if (cm.photoUrl) {
        pick = {id: '', kind: 'photo', primary: cm.photoUrl, audio: ''};
      }
      if (!pick || !pick.primary) {
        window.chrome.webview.postMessage('__bb_fbstory_none:' + NONCE);
        return;
      }
      const fname = makeStoryName(pick.kind === 'photo', pick.id || '');
      window.chrome.webview.postMessage('__bb_fbstory:' + NONCE + '|' + pick.kind + '|' + pick.primary + '|' + (pick.audio || '') + '|' + fname);
    };
    const syncFbStoryBtn = () => {
      const onStory = /\/stories(\/|$)/i.test(location.pathname || '');
      let btn = document.getElementById('bb-fb-story-save-btn');
      if (!onStory) { if (btn) btn.remove(); return; }
      if (!document.body || btn) return;
      btn = document.createElement('button');
      btn.id = 'bb-fb-story-save-btn';
      btn.type = 'button';
      btn.textContent = 'Save Story';
      btn.title = 'Download this Facebook Story with BrowseBai (matches exact active story)';
      btn.style.cssText = 'position:fixed;bottom:22px;right:22px;z-index:2147483645;padding:9px 16px;border-radius:999px;border:1px solid #38bdf8;background:rgba(15,23,42,.92);color:#f8fafc;font:600 13px "Segoe UI",system-ui,sans-serif;cursor:pointer;box-shadow:0 10px 26px rgba(0,0,0,.55);backdrop-filter:blur(8px);';
      btn.onclick = () => {
        btn.textContent = 'Saving...';
        window.__bbSaveFbStory();
        setTimeout(() => { if (btn && btn.isConnected) btn.textContent = 'Save Story'; }, 2400);
      };
      document.body.appendChild(btn);
    };
    let fbObs = null;
    let fbObsActive = false;
    const updateFbObserver = () => {
      const onStory = /\/stories(\/|$)/i.test(location.pathname || '');
      if (onStory && !fbObsActive && document.body) {
        if (!fbObs) {
          fbObs = new MutationObserver(() => {
            if (/\/stories(\/|$)/i.test(location.pathname || '') && !document.getElementById('bb-fb-story-save-btn')) {
              scheduleFbSync();
            }
          });
        }
        fbObs.observe(document.body, {childList: true, subtree: true});
        fbObsActive = true;
      } else if (!onStory && fbObsActive && fbObs) {
        fbObs.disconnect();
        fbObsActive = false;
      }
    };
    const scheduleFbSync = () => {
      if (window.__bbFbSyncT) return;
      window.__bbFbSyncT = setTimeout(() => {
        window.__bbFbSyncT = 0;
        syncFbStoryBtn();
        updateFbObserver();
      }, 220);
    };
    const hookHistory = (fnName) => {
      const orig = history[fnName];
      if (typeof orig === 'function' && !orig.__bbWrappedFb) {
        const wrapped = function() { const r = orig.apply(this, arguments); scheduleFbSync(); return r; };
        wrapped.__bbWrappedFb = true;
        history[fnName] = wrapped;
      }
    };
    hookHistory('pushState');
    hookHistory('replaceState');
    updateFbObserver();
    if (Array.isArray(window.__bbFbPendingTexts)) {
      const q = window.__bbFbPendingTexts;
      window.__bbFbPendingTexts = [];
      for (let i = 0; i < q.length; ++i) window.__bbHarvestFbText(q[i]);
    }
    window.addEventListener('popstate', scheduleFbSync);
    syncFbStoryBtn();
  }

)JS" +
        (trigger_save ? L"if (window.__bbSaveFbStory) window.__bbSaveFbStory(); })();" : L"})();");
    tab.webview->ExecuteScript(script.c_str(), nullptr);
}

void TabManager::EnsureTranslatorScriptOnTab(BrowserTab& tab, bool run_immediately, bool manual) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    const std::wstring lang_w = Utf8ToWide(NormalizeTranslateLangCode(m_config.translate_target_lang));
    const std::wstring tail = manual
        ? L"if (window.__bbTrToggle) window.__bbTrToggle(); })();"
        : (run_immediately ? L"setTimeout(() => { if (window.__bbTrRun) window.__bbTrRun(false); }, 450); })();" : L"})();");
    const std::wstring script =
        L"(() => { if (window !== window.top) return; const NONCE = '" + Utf8ToWide(m_previewNonce) +
        L"'; window.__bbTrAuto = " + std::wstring(m_config.auto_translate_english ? L"true" : L"false") +
        L"; window.__bbTrLang = '" + lang_w + L"';\n" +
        LR"JS(
  if (!window.__bbTrInstalled) {
    window.__bbTrInstalled = true;
    const SKIP = new Set(['SCRIPT','STYLE','NOSCRIPT','CODE','PRE','TEXTAREA','INPUT','SELECT','OPTION','SVG','MATH','CANVAS','IFRAME']);
    const origMap = new WeakMap();
    const translatedNodes = [];
    const pending = new Map();
    let nextId = 1, active = false, translated = false, runTimer = 0, mutObs = null, mutTimer = 0;
    const stopTrObs = () => { if (mutObs) { mutObs.disconnect(); mutObs = null; } if (mutTimer) { clearTimeout(mutTimer); mutTimer = 0; } };
    const startTrObs = () => {
      if (mutObs || !document.body) return;
      mutObs = new MutationObserver((muts) => {
        if (!translated || active) return;
        let hasNew = false;
        for (let i = 0; i < muts.length; ++i) { if (muts[i].addedNodes && muts[i].addedNodes.length) { hasNew = true; break; } }
        if (!hasNew) return;
        if (mutTimer) clearTimeout(mutTimer);
        mutTimer = setTimeout(() => { mutTimer = 0; if (translated && !active) window.__bbTrRun(true); }, 750);
      });
      mutObs.observe(document.body, {subtree: true, childList: true});
    };
    const hasNonLatin = (s) => /[\u0400-\u052F\u0590-\u06FF\u0900-\u097F\u0E00-\u0E7F\u1100-\u11FF\u3040-\u30FF\u3130-\u318F\u3400-\u4DBF\u4E00-\u9FFF\uAC00-\uD7AF]/.test(s);
    const hasAccentOrExtLatin = (s) => /[\u00C0-\u024F\u1E00-\u1EFF]/.test(s);
    const isLikelyEnglishNode = (s) => {
      if (hasNonLatin(s) || hasAccentOrExtLatin(s)) return false;
      const w = s.trim();
      if (w.length <= 2) return true;
      return /^[A-Za-z0-9\s.,:;!?'"()\[\]{}\-_\/\\@#$%^&*+=<>|~`]+$/.test(w);
    };
    const getContentSample = () => {
      const mainEl = document.querySelector('article.markdown-body, .markdown-body, article, main, [role="main"]');
      const mainTxt = mainEl ? (mainEl.innerText || '').slice(0, 3000) : '';
      const bodyTxt = document.body ? (document.body.innerText || '').slice(0, 2000) : '';
      return mainTxt.length >= 40 ? mainTxt : (mainTxt + ' ' + bodyTxt);
    };
    const pageNeedsTranslation = () => {
      const sample = getContentSample();
      if (sample.trim().length < 12) return false;
      if (hasNonLatin(sample)) return true;
      const lang = (document.documentElement.lang || '').toLowerCase();
      if (lang && !lang.startsWith('en')) return true;
      let nonAscii = 0, letters = 0;
      for (let i = 0; i < sample.length; ++i) {
        const c = sample.charCodeAt(i);
        if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122)) { ++letters; }
        else if (c >= 192) { ++nonAscii; ++letters; }
      }
      if (letters > 20 && (nonAscii / letters) >= 0.06) return true;
      if (!lang.startsWith('en') && !/\b(the|and|for|with|that|this|from|have|your|about|more)\b/i.test(sample)) return true;
      return false;
    };
    const isVisibleEl = (el) => {
      if (!el || el === document.body) return true;
      if (el.hidden || el.getAttribute('aria-hidden') === 'true') return false;
      if (el.offsetParent === null) {
        try { const st = getComputedStyle(el); if (st.display === 'none' || st.visibility === 'hidden') return false; } catch {}
      }
      return true;
    };
    const collectFromRoot = (root, out, seenSet, maxNodes) => {
      if (!root) return;
      const tw = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, null);
      let n;
      while ((n = tw.nextNode()) && out.length < maxNodes) {
        if (seenSet.has(n) || origMap.has(n)) continue;
        const v = n.nodeValue;
        if (!v) continue;
        const tr = v.trim();
        if (tr.length < 2 || /^[\d\s.,:%$€£¥+\-\/()\[\]#@!?•·]+$/.test(tr)) continue;
        let p = n.parentElement, skip = false;
        while (p && p !== document.body) {
          if (SKIP.has(p.tagName) || p.isContentEditable || p.getAttribute('translate') === 'no' ||
              (p.classList && p.classList.contains('notranslate')) || !isVisibleEl(p)) {
            skip = true; break;
          }
          p = p.parentElement;
        }
        if (!skip) { seenSet.add(n); out.push(n); }
      }
    };
    const collectNodes = () => {
      if (!document.body) return [];
      const out = [];
      const seenSet = new Set();
      // Prioritize primary content (e.g. GitHub README / article / main) before navbar/sidebar chrome
      const roots = document.querySelectorAll('article.markdown-body, .markdown-body, article, main, [role="main"]');
      for (let i = 0; i < roots.length; ++i) collectFromRoot(roots[i], out, seenSet, 1600);
      collectFromRoot(document.body, out, seenSet, 1600);
      // On mixed-language pages (like GitHub with English UI + non-Latin README), translate non-Latin nodes first
      const hasMixedNonLatin = out.some(n => hasNonLatin(n.nodeValue || ''));
      if (hasMixedNonLatin && (window.__bbTrLang || 'en') === 'en') {
        const nonLatinOnly = out.filter(n => !isLikelyEnglishNode(n.nodeValue || ''));
        if (nonLatinOnly.length > 0) return nonLatinOnly;
      }
      return out;
    };
    window.__bbTrApply = (rid, ok, text) => {
      const nodes = pending.get(rid);
      pending.delete(rid);
      if (pending.size === 0) { active = false; if (runTimer) { clearTimeout(runTimer); runTimer = 0; } if (translated) startTrObs(); }
      if (!ok || !nodes || !text) return;
      const applyAt = (idx, rep) => {
        if (idx < 0 || idx >= nodes.length || !rep) return;
        const node = nodes[idx];
        const clean = rep.trim();
        if (!node || !node.parentNode || !clean) return;
        if (!origMap.has(node)) { origMap.set(node, node.nodeValue); translatedNodes.push(node); }
        const orig = node.nodeValue || '';
        const lead = orig.match(/^\s*/)[0], trail = orig.match(/\s*$/)[0];
        node.nodeValue = lead + clean + trail;
        translated = true;
      };
      if (nodes.length === 1) {
        applyAt(0, text.replace(/^\s*\[\s*\[\s*0\s*\]\s*\]\s*/, ''));
        return;
      }
      // Tolerant ID-keyed extraction for [[0]], [[1]], ... markers (survives spaces/line-merges from Google Translate)
      const re = /\[\s*\[\s*(\d+)\s*\]\s*\]/g;
      const hits = [];
      let m;
      while ((m = re.exec(text)) !== null) {
        hits.push({id: parseInt(m[1], 10), start: m.index, end: re.lastIndex});
      }
      if (hits.length > 0) {
        for (let i = 0; i < hits.length; ++i) {
          const sliceEnd = (i + 1 < hits.length) ? hits[i + 1].start : text.length;
          applyAt(hits[i].id, text.slice(hits[i].end, sliceEnd));
        }
        return;
      }
      // Fallback: newline split if markers were stripped
      const lines = text.split('\n').filter(x => x.trim().length > 0);
      if (lines.length === nodes.length) {
        for (let i = 0; i < nodes.length; ++i) applyAt(i, lines[i]);
      }
    };
    window.__bbTrReset = () => {
      stopTrObs();
      pending.clear(); active = false; translated = false; translatedNodes.length = 0;
      if (runTimer) { clearTimeout(runTimer); runTimer = 0; }
    };
    window.__bbTrRestore = () => {
      stopTrObs();
      pending.clear(); active = false;
      if (runTimer) { clearTimeout(runTimer); runTimer = 0; }
      for (let i = 0; i < translatedNodes.length; ++i) {
        const n = translatedNodes[i];
        if (n && origMap.has(n)) { n.nodeValue = origMap.get(n); origMap.delete(n); }
      }
      translatedNodes.length = 0;
      translated = false;
    };
    window.__bbTrSetLang = (lang, autoOn) => {
      const changed = (window.__bbTrLang !== lang);
      const wasTr = translated;
      window.__bbTrLang = lang || 'en';
      window.__bbTrAuto = !!autoOn;
      if (wasTr && changed) { window.__bbTrRestore(); window.__bbTrRun(true); }
      else if (!autoOn && !changed && wasTr) { window.__bbTrRestore(); }
      else if (autoOn && !wasTr) { window.__bbTrRun(false); }
    };
    window.__bbTrRun = (manual) => {
      if (active || !(window.chrome && window.chrome.webview)) return;
      const tgt = window.__bbTrLang || 'en';
      if (!manual && (!window.__bbTrAuto || (tgt === 'en' && !pageNeedsTranslation()))) return;
      const nodes = collectNodes();
      if (!nodes.length) return;
      active = true;
      const batches = [];
      let cur = [], curLen = 0;
      const pushCur = () => {
        if (!cur.length || batches.length >= 48) return;
        batches.push(cur);
        cur = []; curLen = 0;
      };
      for (let i = 0; i < nodes.length; ++i) {
        const t = nodes[i].nodeValue.trim();
        if (curLen + t.length + 10 > 950 && cur.length) pushCur();
        if (t.length <= 950) { cur.push(nodes[i]); curLen += t.length + 10; }
      }
      pushCur();
      if (!batches.length) { active = false; return; }
      if (runTimer) clearTimeout(runTimer);
      runTimer = setTimeout(() => { pending.clear(); active = false; runTimer = 0; }, 15000);
      batches.forEach((b, bIdx) => {
        const rid = nextId++;
        const payload = (b.length === 1)
          ? b[0].nodeValue.trim()
          : b.map((n, idx) => '[[' + idx + ']] ' + n.nodeValue.trim()).join('\n');
        pending.set(rid, b);
        setTimeout(() => {
          if (pending.has(rid) && window.chrome && window.chrome.webview) {
            window.chrome.webview.postMessage('__bb_tr:' + NONCE + '|' + rid + '|' + payload);
          }
        }, bIdx * 45);
      });
    };
    window.__bbTrToggle = () => {
      if (translated) { window.__bbTrRestore(); } else { window.__bbTrRun(true); }
    };
  }

)JS" + tail;
    tab.webview->ExecuteScript(script.c_str(), nullptr);
}

void TabManager::InjectHostSpecificScriptsOnTab(BrowserTab& tab) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    const std::string host = TabHostUtf8(tab);
    if (host.empty()) return;
    if (IsFacebookStoryHost(host)) {
        EnsureFbStoryScriptOnTab(tab, false);
        return;
    }
    if (IsExtensionStoreHost(host)) {
        const std::wstring store_js =
            L"(() => { if (window !== window.top || window.__bbStoreHelperInstalled) return; window.__bbStoreHelperInstalled = true; const NONCE = '" +
            Utf8ToWide(m_previewNonce) + LR"JS(';
  const host = (location.hostname || '').toLowerCase();
  const isEdgeStore = host === 'microsoftedge.microsoft.com';
  let lastHref = '';
  const extractId = (p) => {
    const parts = String(p || '').split('/').filter(Boolean);
    for (let i = parts.length - 1; i >= 0; --i) { if (/^[a-p]{32}$/i.test(parts[i])) return parts[i].toLowerCase(); }
    return '';
  };
  const syncBtn = () => {
    if (location.href === lastHref && document.getElementById('bb-store-install-btn')) return;
    lastHref = location.href;
    const p = (location.pathname || '').toLowerCase();
    const isDetail = isEdgeStore ? p.includes('/addons/detail/') : p.includes('/detail/');
    const extId = isDetail ? extractId(p) : '';
    let btn = document.getElementById('bb-store-install-btn');
    if (!extId) { if (btn) btn.remove(); return; }
    if (!document.body) return;
    if (!btn) {
      btn = document.createElement('button');
      btn.id = 'bb-store-install-btn';
      btn.type = 'button';
      btn.style.cssText = 'position:fixed;bottom:20px;right:20px;z-index:2147483647;display:inline-flex;align-items:center;gap:8px;padding:10px 18px;border-radius:999px;border:1px solid #38bdf8;background:#131b29;color:#f8fafc;font:600 13px Segoe UI,system-ui,sans-serif;cursor:pointer;box-shadow:0 10px 28px rgba(0,0,0,.55);transition:transform .12s,background .12s';
      btn.onmouseenter = () => { btn.style.background = '#1e293b'; btn.style.transform = 'translateY(-1px)'; };
      btn.onmouseleave = () => { btn.style.background = '#131b29'; btn.style.transform = 'none'; };
      btn.onclick = () => {
        const curId = btn.dataset.extId || '';
        if (!curId || !(window.chrome && window.chrome.webview)) return;
        btn.textContent = 'Installing to BrowseBai...';
        btn.style.borderColor = '#fbbf24'; btn.style.color = '#fde68a';
        window.chrome.webview.postMessage('__bb_store_install:' + NONCE + '|' + (isEdgeStore ? 'edge' : 'chrome') + '|' + curId);
      };
      document.body.appendChild(btn);
    }
    if (btn.dataset.extId !== extId) {
      btn.dataset.extId = extId;
      btn.textContent = '+ Add to BrowseBai';
      btn.style.borderColor = '#38bdf8'; btn.style.color = '#f8fafc';
    }
  };
  let stT = 0;
  const sched = () => { if (stT) return; stT = setTimeout(() => { stT = 0; syncBtn(); }, 200); };
  for (const fn of ['pushState', 'replaceState']) {
    const orig = history[fn];
    if (typeof orig === 'function' && !orig.__bbWrappedSt) {
      const w = function() { const r = orig.apply(this, arguments); sched(); return r; };
      w.__bbWrappedSt = true; history[fn] = w;
    }
  }
  window.addEventListener('popstate', sched);
  window.addEventListener('hashchange', sched);
  if (document.body) {
    new MutationObserver(() => { if (location.href !== lastHref || !document.getElementById('bb-store-install-btn')) sched(); }).observe(document.body, {childList: true, subtree: true});
  }
  syncBtn();
})();)JS";
        tab.webview->ExecuteScript(store_js.c_str(), nullptr);
    }
}

} // namespace browsebai
