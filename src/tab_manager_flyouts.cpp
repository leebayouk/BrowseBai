#include "tab_manager.hpp"
#include "chrome_layout.hpp"
#include "core_logic.hpp"
#include "core_ui_math.hpp"
#include "window_dialogs.hpp"
#include "extension_store.hpp"
#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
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

} // namespace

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
    m_extPopupPendingOpenUrl.clear();
    m_extPopupIsFlyout = false;
    m_flyoutHidden = false;
    m_flyoutLoaded = false;
    m_flyoutAutoPeek = false;
    m_flyoutAutoHideMs = 0;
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
            KillTimer(m_extPopupHwnd, 91);
            KillTimer(m_extPopupHwnd, 94);
            m_flyoutAutoPeek = false;
            m_flyoutAutoHideMs = 0;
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
                    !m_extPopupHwnd || m_extPopupHwnd != target_hwnd ||
                    (is_flyout && m_flyoutHidden) || !IsWindowVisible(m_extPopupHwnd)) return S_OK;
                std::wstring s(res_json);
                if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') s = s.substr(1, s.size() - 2);
                const size_t x = s.find(L'x');
                if (x == std::wstring::npos) return S_OK;
                try {
                    const float sc = std::clamp(m_extPopupScale, 1.0f, 3.0f);
                    const int min_w = static_cast<int>(std::lround((is_flyout ? 296.0f : 330.0f) * sc));
                    const int max_w = static_cast<int>(std::lround((is_flyout ? 316.0f : 460.0f) * sc));
                    const int min_h = static_cast<int>(std::lround((is_flyout ? 96.0f : 240.0f) * sc));
                    const int max_h = static_cast<int>(std::lround((is_flyout ? 596.0f : 580.0f) * sc));
                    int pw = std::clamp(static_cast<int>(std::lround(std::stoi(s.substr(0, x)) * sc)) + 2, min_w, max_w);
                    int ph = std::clamp(static_cast<int>(std::lround(std::stoi(s.substr(x + 1)) * sc)) + 2, min_h, max_h);
                    POINT anchor{m_extPopupAnchorX, m_extPopupAnchorY};
                    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{sizeof(mi)};
                    int left = m_extPopupAnchorX - pw;
                    int top = m_extPopupAnchorY;
                    if (GetMonitorInfoW(mon, &mi)) {
                        const auto cl = ClampPopupRectToWorkArea(
                            left, top, pw, ph,
                            mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom, 8);
                        left = cl.left;
                        top = cl.top;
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
        L"  const sb = document.getElementById('bb-store-install-btn');"
        L"  if (sb) { sb.textContent = '\\u2713 Installed in BrowseBai'; sb.style.borderColor = '#10b981'; sb.style.color = '#6ee7b7'; }"
        L"  setTimeout(() => { if (b && b.parentNode) b.remove(); }, 5000);"
        L"})();";
    tab->webview->ExecuteScript(script.c_str(), nullptr);
}

void TabManager::OpenToolbarFlyout(HINSTANCE hInst, int anchor_right_x, int anchor_top_y,
                                   const std::string& flyout_kind, float dpi_scale,
                                   bool auto_peek, uint64_t auto_hide_ms) {
    const std::wstring fly_id = L"__flyout:" + Utf8ToWide(flyout_kind);
    if (auto_peek) {
        if (IsExtensionPopupOpenFor(fly_id) && !m_flyoutHidden) {
            PushSnapshotToInternalTabs(true);
            ResizeExtPopupToContent();
            if (m_flyoutAutoPeek && m_extPopupHwnd && auto_hide_ms > 0) {
                m_flyoutAutoHideMs = auto_hide_ms;
                SetTimer(m_extPopupHwnd, 94, static_cast<UINT>(auto_hide_ms), nullptr);
            }
            return;
        }
        if (m_extPopupHwnd && IsWindowVisible(m_extPopupHwnd) && !m_flyoutHidden) {
            return;
        }
    } else {
        if (IsExtensionPopupOpenFor(fly_id) && !m_flyoutHidden) {
            if (m_flyoutAutoPeek && m_extPopupHwnd) {
                KillTimer(m_extPopupHwnd, 94);
                m_flyoutAutoPeek = false;
                m_flyoutAutoHideMs = 0;
                SetForegroundWindow(m_extPopupHwnd);
                if (m_extPopupCtrl) m_extPopupCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                return;
            }
            CloseExtensionPopup();
            return;
        }
        if (WasPopupClosedRecentlyFor(fly_id, 260)) {
            m_lastClosedPopupId.clear();
            m_lastClosedPopupMs = 0;
            return;
        }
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
            const auto cl = ClampPopupRectToWorkArea(
                left, top, init_w, init_h,
                mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom, 8);
            left = cl.left;
            top = cl.top;
        }
        m_flyoutAutoPeek = auto_peek;
        m_flyoutAutoHideMs = auto_peek ? auto_hide_ms : 0;
        KillTimer(m_extPopupHwnd, 94);
        SetWindowPos(m_extPopupHwnd, HWND_TOPMOST, left, top, init_w, init_h,
                     auto_peek ? (SWP_SHOWWINDOW | SWP_NOACTIVATE) : SWP_SHOWWINDOW);
        RECT rc{};
        GetClientRect(m_extPopupHwnd, &rc);
        RECT inner{1, 1, std::max<LONG>(2, rc.right - 1), std::max<LONG>(2, rc.bottom - 1)};
        m_extPopupCtrl->put_Bounds(inner);
        m_extPopupCtrl->put_IsVisible(TRUE);
        if (!auto_peek) {
            SetForegroundWindow(m_extPopupHwnd);
            m_extPopupCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        } else if (auto_hide_ms > 0) {
            SetTimer(m_extPopupHwnd, 94, static_cast<UINT>(auto_hide_ms), nullptr);
        }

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
        if (!auto_peek) {
            m_pendingExtPopup = {true, hInst, anchor_right_x, anchor_top_y, fly_id, L"", true, L"", flyout_kind, dpi_scale};
        }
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
        const auto cl = ClampPopupRectToWorkArea(
            left, top, init_w, init_h,
            mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom, 8);
        left = cl.left;
        top = cl.top;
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
    m_flyoutAutoPeek = auto_peek;
    m_flyoutAutoHideMs = auto_peek ? auto_hide_ms : 0;
    ShowWindow(m_extPopupHwnd, auto_peek ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!auto_peek) {
        SetForegroundWindow(m_extPopupHwnd);
    } else if (auto_hide_ms > 0) {
        SetTimer(m_extPopupHwnd, 94, static_cast<UINT>(auto_hide_ms), nullptr);
    }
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
                if (FAILED(hr) || !ctrl) {
                    DestroyPooledFlyout();
                    return S_OK;
                }
                m_extPopupCtrl = ctrl;
                ctrl->get_CoreWebView2(&m_extPopupWebView);
                if (!m_extPopupWebView) {
                    DestroyPooledFlyout();
                    return S_OK;
                }

                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    const uint32_t rgb = ResolveWebViewBgRgb(m_config.chrome_theme, true);
                    COREWEBVIEW2_COLOR dark_bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
                    ctrl2->put_DefaultBackgroundColor(dark_bg);
                }

                RECT rc{};
                GetClientRect(popup_hwnd, &rc);
                RECT inner{1, 1, std::max<LONG>(2, rc.right - 1), std::max<LONG>(2, rc.bottom - 1)};
                ctrl->put_Bounds(inner);
                ctrl->put_IsVisible(TRUE);
                if (!m_flyoutAutoPeek) {
                    ctrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                }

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
                                    if (act == "resize_flyout") {
                                        ResizeExtPopupToContent();
                                        return S_OK;
                                    }
                                    const bool should_close =
                                        (act == "nav" || act == "open_url" || act == "open_internal" ||
                                         act == "open_ext_popup" || act == "import_bookmarks" ||
                                         act == "jump_tab" || act == "reopen_tab" || act == "pick_download_dir" ||
                                         act == "open_find_bar" || act == "toggle_split_view" ||
                                         act == "trigger_pip" || act == "print_page" || act == "translate_active_tab" ||
                                         act == "copy_screenshot" || act == "save_screenshot" || act == "save_pdf" ||
                                         act == "toggle_reader_mode" || act == "open_read_later" ||
                                         act == "save_fb_story");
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
                            if (m_extPopupHwnd) {
                                SetTimer(m_extPopupHwnd, 91, 140, nullptr);
                                if (m_flyoutAutoPeek && m_flyoutAutoHideMs > 0) {
                                    SetTimer(m_extPopupHwnd, 94, static_cast<UINT>(m_flyoutAutoHideMs), nullptr);
                                }
                            }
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
        const auto cl = ClampPopupRectToWorkArea(
            left, top, init_w, init_h,
            mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom, 8);
        left = cl.left;
        top = cl.top;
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
                if (FAILED(hr) || !ctrl) {
                    DestroyPooledFlyout();
                    return S_OK;
                }
                m_extPopupCtrl = ctrl;
                ctrl->get_CoreWebView2(&m_extPopupWebView);
                if (!m_extPopupWebView) {
                    DestroyPooledFlyout();
                    return S_OK;
                }

                ComPtr<ICoreWebView2Controller2> ctrl2;
                if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                    const uint32_t rgb = ResolveWebViewBgRgb(m_config.chrome_theme, true);
                    COREWEBVIEW2_COLOR dark_bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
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
                                } else if (msg == "ext_tabs_reload") {
                                    ReloadOrStop();
                                } else if (msg.starts_with("ext_tabs_create:")) {
                                    const std::string nu = msg.substr(16);
                                    if (IsPreviewableLinkUrl(nu)) {
                                        CreateTab(Utf8ToWide(nu), true, false);
                                    }
                                } else if (msg.starts_with("ext_popup_mgr:") && m_onInternalAction) {
                                    CloseExtensionPopup();
                                    m_onInternalAction("open_internal", std::string(kExtensionsUrl));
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

                // Links opened from inside the extension popup open in a new BrowseBai tab (deferred out of COM dispatch)
                m_extPopupWebView->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                        [this, alive, popup_hwnd](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || m_extPopupHwnd != popup_hwnd || !args) return S_OK;
                            LPWSTR uri_raw = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                                std::wstring target(uri_raw);
                                CoTaskMemFree(uri_raw);
                                if (IsAllowedExtPopupNewWindowUrl(WideToUtf8(target))) {
                                    args->put_Handled(TRUE);
                                    m_extPopupPendingOpenUrl = std::move(target);
                                    PostMessageW(popup_hwnd, WM_APP + 78, 0, 0);
                                }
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
                    const BrowserTab* act_t = ActiveTab();
                    const std::wstring act_url = (act_t && !act_t->is_native_start) ? act_t->url : L"https://example.com/";
                    const std::wstring act_title = (act_t && !act_t->title.empty()) ? act_t->title : L"Tab";
                    const int act_tid = act_t ? std::max<int>(1, act_t->id) : 1;
                    const std::wstring tabs_shim =
                        L"(() => {"
                        L"  if (location.protocol !== 'chrome-extension:' && location.protocol !== 'extension:') return;"
                        L"  try {"
                        L"    const fakeTab = {id:" + std::to_wstring(act_tid) + L",windowId:1,index:0,active:true,highlighted:true,selected:true,pinned:false,incognito:false,status:'complete',url:'" + JsEscapeW(act_url) + L"',title:'" + JsEscapeW(act_title) + L"'};"
                        L"    const c = window.chrome = window.chrome || {};"
                        L"    const t = c.tabs || (c.tabs = {});"
                        L"    const origQuery = typeof t.query === 'function' ? t.query.bind(t) : null;"
                        L"    t.query = function(info, cb) {"
                        L"      const deliver = (arr) => {"
                        L"        const out = (Array.isArray(arr) && arr.length > 0) ? arr : [fakeTab];"
                        L"        if (typeof cb === 'function') { try { cb(out); } catch {} return; }"
                        L"        return Promise.resolve(out);"
                        L"      };"
                        L"      if (origQuery) {"
                        L"        try {"
                        L"          if (typeof cb === 'function') { origQuery(info || {}, (res) => deliver(res)); return; }"
                        L"          const p = origQuery(info || {});"
                        L"          if (p && typeof p.then === 'function') return p.then(deliver, () => [fakeTab]);"
                        L"        } catch {}"
                        L"      }"
                        L"      return deliver([fakeTab]);"
                        L"    };"
                        L"    if (typeof t.reload !== 'function') {"
                        L"      t.reload = function(_tid, _props, cb) {"
                        L"        if (c.webview) c.webview.postMessage('ext_tabs_reload');"
                        L"        if (typeof cb === 'function') cb(); return Promise.resolve();"
                        L"      };"
                        L"    }"
                        L"    if (typeof t.create !== 'function') {"
                        L"      t.create = function(props, cb) {"
                        L"        if (props && props.url && c.webview) c.webview.postMessage('ext_tabs_create:' + props.url);"
                        L"        if (typeof cb === 'function') cb(fakeTab); return Promise.resolve(fakeTab);"
                        L"      };"
                        L"    }"
                        L"  } catch {}"
                        L"})();";
                    m_extPopupWebView->AddScriptToExecuteOnDocumentCreated(tabs_shim.c_str(), nullptr);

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
            const ThemeTokens ft = GetChromeThemeTokens(self ? self->m_config.chrome_theme : "oled");
            SetDCBrushColor(dc, RGB((ft.bar_bg >> 16) & 0xFFu, (ft.bar_bg >> 8) & 0xFFu, ft.bar_bg & 0xFFu));
            FillRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetDCBrushColor(dc, RGB((ft.border >> 16) & 0xFFu, (ft.border >> 8) & 0xFFu, ft.border & 0xFFu));
            FrameRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            return 1;
        }
        case WM_TIMER:
            if (wp == 91) {
                KillTimer(hwnd, 91);
                self->ResizeExtPopupToContent();
                return 0;
            }
            if (wp == 94) {
                KillTimer(hwnd, 94);
                if (self->m_extPopupHwnd == hwnd && !self->m_flyoutHidden) {
                    POINT pt{};
                    RECT wr{};
                    const bool inside = GetCursorPos(&pt) && GetWindowRect(hwnd, &wr) && PtInRect(&wr, pt);
                    if (ShouldAutoHideDownloadFlyout(self->m_flyoutAutoPeek, inside)) {
                        self->CloseExtensionPopup();
                    } else if (self->m_flyoutAutoPeek) {
                        SetTimer(hwnd, 94, 900, nullptr);
                    }
                }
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
        case WM_APP + 78: {
            const std::wstring target = std::move(self->m_extPopupPendingOpenUrl);
            self->m_extPopupPendingOpenUrl.clear();
            self->CloseExtensionPopup();
            if (!target.empty()) {
                self->CreateTab(target, true, false);
            }
            return 0;
        }
        case WM_CLOSE:
            self->CloseExtensionPopup();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}


bool TabManager::IsLinkPreviewOpen() const {
    return m_previewHwnd && IsWindowVisible(m_previewHwnd);
}

void TabManager::CloseLinkPreviewModal() {
    if (m_previewWebView) {
        if (m_previewTitleTok.value) m_previewWebView->remove_DocumentTitleChanged(m_previewTitleTok);
        if (m_previewSrcTok.value) m_previewWebView->remove_SourceChanged(m_previewSrcTok);
        if (m_previewHistTok.value) m_previewWebView->remove_HistoryChanged(m_previewHistTok);
        if (m_previewNewWinTok.value) m_previewWebView->remove_NewWindowRequested(m_previewNewWinTok);
        if (m_previewWebResTok.value) m_previewWebView->remove_WebResourceRequested(m_previewWebResTok);
    }
    if (m_previewCtrl) {
        if (m_previewAccelTok.value) m_previewCtrl->remove_AcceleratorKeyPressed(m_previewAccelTok);
        m_previewCtrl->Close();
        m_previewCtrl.Reset();
    }
    m_previewAccelTok = {};
    m_previewTitleTok = {};
    m_previewSrcTok = {};
    m_previewHistTok = {};
    m_previewNewWinTok = {};
    m_previewWebResTok = {};
    m_previewWebView.Reset();
    if (m_previewHwnd) {
        KillTimer(m_previewHwnd, 95);
        DestroyWindow(m_previewHwnd);
        m_previewHwnd = nullptr;
    }
    m_previewHeaderBuf.Release();
    if (m_previewFont) {
        DeleteObject(m_previewFont);
        m_previewFont = nullptr;
    }
    if (m_previewSubFont) {
        DeleteObject(m_previewSubFont);
        m_previewSubFont = nullptr;
    }
    m_previewUrl.clear();
    m_previewTitle.clear();
    m_previewPendingOpenUrl.clear();
    m_previewCanGoBack = false;
    m_previewCanGoForward = false;
    m_previewCopiedUntilMs = 0;
    m_previewHoverBtn = 0;
    m_previewTrackingMouse = false;
}

void TabManager::OpenLinkPreviewModal(const std::wstring& url, bool is_private) {
    if (url.empty() || !IsPreviewableLinkUrl(WideToUtf8(url))) return;
    CloseExtensionPopup();

    // If modal is already open with the same privacy mode, navigate in-place cleanly
    if (m_previewHwnd && m_previewWebView && m_previewPrivate == is_private) {
        m_previewUrl = url;
        const std::string host = ExtractHost(WideToUtf8(url));
        m_previewTitle = host.empty() ? url : Utf8ToWide(host);
        m_previewOpenedMs = GetTickCount64();
        m_previewCopiedUntilMs = 0;
        m_previewWebView->Navigate(url.c_str());
        ShowWindow(m_previewHwnd, SW_SHOW);
        SetForegroundWindow(m_previewHwnd);
        RECT hrc{0, 0, 4096, m_previewHeaderH};
        InvalidateRect(m_previewHwnd, &hrc, FALSE);
        return;
    }

    CloseLinkPreviewModal();
    EnsureEnvironmentInitialized();
    if (!m_env) {
        CreateTab(url, true, is_private);
        return;
    }

    static bool s_previewClassReg = false;
    if (!s_previewClassReg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = LinkPreviewWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"BrowseBaiLinkPreview";
        RegisterClassExW(&wc);
        s_previewClassReg = true;
    }

    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi == 0) dpi = 96;
    m_previewScale = std::clamp(static_cast<float>(dpi) / 96.0f, 1.0f, 3.0f);
    m_previewHeaderH = std::max<int>(34, static_cast<int>(std::lround(38.0f * m_previewScale)));
    m_previewUrl = url;
    const std::string host = ExtractHost(WideToUtf8(url));
    m_previewTitle = host.empty() ? url : Utf8ToWide(host);
    m_previewPrivate = is_private;
    m_previewCanGoBack = false;
    m_previewCanGoForward = false;
    m_previewCopiedUntilMs = 0;
    m_previewHoverBtn = 0;
    m_previewTrackingMouse = false;
    m_previewOpenedMs = GetTickCount64();

    RECT own_rc{};
    if (m_hwnd) GetWindowRect(m_hwnd, &own_rc);
    HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT work_rc{0, 0, 1920, 1040};
    if (GetMonitorInfoW(mon, &mi)) {
        work_rc = mi.rcWork;
    }
    const auto mr = ComputeLinkPreviewModalRect(
        own_rc.left, own_rc.top, own_rc.right, own_rc.bottom,
        work_rc.left, work_rc.top, work_rc.right, work_rc.bottom,
        m_previewScale);

    m_previewFont = CreateFontW(-static_cast<int>(std::lround(13.0f * m_previewScale)), 0, 0, 0, FW_SEMIBOLD,
                                FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    m_previewSubFont = CreateFontW(-static_cast<int>(std::lround(11.5f * m_previewScale)), 0, 0, 0, FW_NORMAL,
                                   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    m_previewHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        L"BrowseBaiLinkPreview", L"Link Preview",
        WS_POPUP | WS_CLIPCHILDREN,
        mr.left, mr.top, mr.width, mr.height,
        m_hwnd, nullptr, GetModuleHandleW(nullptr), this);
    if (!m_previewHwnd) {
        CloseLinkPreviewModal();
        return;
    }

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_previewHwnd, 20, &dark, sizeof(dark));
    DWORD corner = 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(m_previewHwnd, 33, &corner, sizeof(corner));
    ShowWindow(m_previewHwnd, SW_SHOW);
    SetForegroundWindow(m_previewHwnd);
    InvalidateRect(m_previewHwnd, nullptr, FALSE);

    auto alive = m_alive;
    HWND target_hwnd = m_previewHwnd;
    std::wstring nav_url = url;
    auto on_ctrl = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [this, alive, target_hwnd, nav_url](HRESULT hr, ICoreWebView2Controller* ctrl) -> HRESULT {
            if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd) {
                if (ctrl) ctrl->Close();
                return S_OK;
            }
            if (FAILED(hr) || !ctrl) {
                CloseLinkPreviewModal();
                return S_OK;
            }
            m_previewCtrl = ctrl;
            ctrl->get_CoreWebView2(&m_previewWebView);
            if (!m_previewWebView) {
                CloseLinkPreviewModal();
                return S_OK;
            }

            RECT rc{};
            GetClientRect(target_hwnd, &rc);
            RECT inner{1, m_previewHeaderH, std::max<LONG>(2, rc.right - 1), std::max<LONG>(m_previewHeaderH + 1, rc.bottom - 1)};
            ctrl->put_Bounds(inner);
            ctrl->put_IsVisible(TRUE);

            ComPtr<ICoreWebView2Controller2> ctrl2;
            if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                const uint32_t rgb = ResolveWebViewBgRgb(m_config.chrome_theme, false);
                COREWEBVIEW2_COLOR bg{255, static_cast<BYTE>((rgb >> 16) & 0xFFu), static_cast<BYTE>((rgb >> 8) & 0xFFu), static_cast<BYTE>(rgb & 0xFFu)};
                ctrl2->put_DefaultBackgroundColor(bg);
            }

            ctrl->add_AcceleratorKeyPressed(
                Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                    [this, alive, target_hwnd](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd || !args) return S_OK;
                        COREWEBVIEW2_KEY_EVENT_KIND kind{};
                        UINT vk = 0;
                        args->get_KeyEventKind(&kind);
                        args->get_VirtualKey(&vk);
                        if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && vk == VK_ESCAPE) {
                            args->put_Handled(TRUE);
                            PostMessageW(target_hwnd, WM_CLOSE, 0, 0);
                        }
                        return S_OK;
                    }).Get(), &m_previewAccelTok);

            if (m_previewWebView) {
                if (!m_profilePrefsApplied || m_previewPrivate) {
                    ApplyProfileSettingsToTab(m_previewWebView.Get());
                    if (!m_previewPrivate) m_profilePrefsApplied = true;
                }
                ComPtr<ICoreWebView2Settings> settings;
                if (SUCCEEDED(m_previewWebView->get_Settings(&settings)) && settings) {
                    settings->put_IsStatusBarEnabled(FALSE);
                    settings->put_AreDefaultContextMenusEnabled(TRUE);
                    ComPtr<ICoreWebView2Settings6> settings6;
                    if (SUCCEEDED(settings.As(&settings6)) && settings6) {
                        settings6->put_IsSwipeNavigationEnabled(FALSE);
                    }
                }

                m_previewWebView->add_DocumentTitleChanged(
                    Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                        [this, alive, target_hwnd](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd) return S_OK;
                            LPWSTR t_raw = nullptr;
                            if (SUCCEEDED(sender->get_DocumentTitle(&t_raw)) && t_raw) {
                                if (t_raw[0]) m_previewTitle = t_raw;
                                CoTaskMemFree(t_raw);
                                RECT hrc{0, 0, 4096, m_previewHeaderH};
                                InvalidateRect(target_hwnd, &hrc, FALSE);
                            }
                            return S_OK;
                        }).Get(), &m_previewTitleTok);

                m_previewWebView->add_SourceChanged(
                    Callback<ICoreWebView2SourceChangedEventHandler>(
                        [this, alive, target_hwnd](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd) return S_OK;
                            LPWSTR s_raw = nullptr;
                            if (SUCCEEDED(sender->get_Source(&s_raw)) && s_raw) {
                                if (s_raw[0] && wcscmp(s_raw, L"about:blank") != 0) {
                                    m_previewUrl = s_raw;
                                }
                                CoTaskMemFree(s_raw);
                            }
                            BOOL cb = FALSE, cf = FALSE;
                            sender->get_CanGoBack(&cb);
                            sender->get_CanGoForward(&cf);
                            m_previewCanGoBack = (cb == TRUE);
                            m_previewCanGoForward = (cf == TRUE);
                            RECT hrc{0, 0, 4096, m_previewHeaderH};
                            InvalidateRect(target_hwnd, &hrc, FALSE);
                            return S_OK;
                        }).Get(), &m_previewSrcTok);

                m_previewWebView->add_HistoryChanged(
                    Callback<ICoreWebView2HistoryChangedEventHandler>(
                        [this, alive, target_hwnd](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd) return S_OK;
                            BOOL cb = FALSE, cf = FALSE;
                            sender->get_CanGoBack(&cb);
                            sender->get_CanGoForward(&cf);
                            if (m_previewCanGoBack != (cb == TRUE) || m_previewCanGoForward != (cf == TRUE)) {
                                m_previewCanGoBack = (cb == TRUE);
                                m_previewCanGoForward = (cf == TRUE);
                                RECT hrc{0, 0, 4096, m_previewHeaderH};
                                InvalidateRect(target_hwnd, &hrc, FALSE);
                            }
                            return S_OK;
                        }).Get(), &m_previewHistTok);

                // Deferred open-in-tab via PostMessageW to avoid re-entrant controller teardown during COM dispatch
                m_previewWebView->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                        [this, alive, target_hwnd](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            if (!alive->load(std::memory_order_acquire) || m_previewHwnd != target_hwnd || !args) return S_OK;
                            LPWSTR uri_raw = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri_raw)) && uri_raw) {
                                std::wstring nu(uri_raw);
                                CoTaskMemFree(uri_raw);
                                if (IsPreviewableLinkUrl(WideToUtf8(nu))) {
                                    args->put_Handled(TRUE);
                                    m_previewPendingOpenUrl = std::move(nu);
                                    PostMessageW(target_hwnd, WM_APP + 77, 0, 0);
                                }
                            }
                            return S_OK;
                        }).Get(), &m_previewNewWinTok);

                m_previewWebView->Navigate(nav_url.c_str());
            }
            return S_OK;
        });

    if (is_private) {
        ComPtr<ICoreWebView2Environment10> env10;
        if (SUCCEEDED(m_env.As(&env10)) && env10) {
            ComPtr<ICoreWebView2ControllerOptions> opts;
            if (SUCCEEDED(env10->CreateCoreWebView2ControllerOptions(&opts)) && opts) {
                opts->put_IsInPrivateModeEnabled(TRUE);
                env10->CreateCoreWebView2ControllerWithOptions(target_hwnd, opts.Get(), on_ctrl.Get());
                return;
            }
        }
    }
    m_env->CreateCoreWebView2Controller(target_hwnd, on_ctrl.Get());
}

LRESULT CALLBACK TabManager::LinkPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TabManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<TabManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TabManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    auto layout_buttons = [&](int w) {
        const float s = self->m_previewScale;
        const int pad = static_cast<int>(std::lround(8.0f * s));
        const int btn_h = static_cast<int>(std::lround(24.0f * s));
        const int btn_y = (self->m_previewHeaderH - btn_h) / 2;
        const int nav_w = static_cast<int>(std::lround(24.0f * s));
        const int gap = static_cast<int>(std::lround(5.0f * s));

        int lx = pad;
        self->m_previewBtnBack = {lx, btn_y, lx + nav_w, btn_y + btn_h};
        lx += nav_w + gap;
        self->m_previewBtnFwd = {lx, btn_y, lx + nav_w, btn_y + btn_h};

        const int close_w = static_cast<int>(std::lround(28.0f * s));
        const int open_w = static_cast<int>(std::lround(72.0f * s));
        const int split_w = static_cast<int>(std::lround(72.0f * s));
        const int copy_w = static_cast<int>(std::lround(54.0f * s));
        int rx = w - pad;
        self->m_previewBtnClose = {rx - close_w, btn_y, rx, btn_y + btn_h};
        rx -= (close_w + gap);
        self->m_previewBtnOpen = {rx - open_w, btn_y, rx, btn_y + btn_h};
        rx -= (open_w + gap);
        self->m_previewBtnSplit = {rx - split_w, btn_y, rx, btn_y + btn_h};
        rx -= (split_w + gap);
        self->m_previewBtnCopy = {rx - copy_w, btn_y, rx, btn_y + btn_h};
    };

    auto hit_btn = [&](int x, int y) -> int {
        POINT pt{x, y};
        if (PtInRect(&self->m_previewBtnClose, pt)) return 3;
        if (PtInRect(&self->m_previewBtnOpen, pt)) return 2;
        if (PtInRect(&self->m_previewBtnSplit, pt)) return 1;
        if (PtInRect(&self->m_previewBtnCopy, pt)) return 6;
        if (PtInRect(&self->m_previewBtnBack, pt)) return 4;
        if (PtInRect(&self->m_previewBtnFwd, pt)) return 5;
        return 0;
    };

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_TIMER:
            if (wp == 95) {
                KillTimer(hwnd, 95);
                self->m_previewCopiedUntilMs = 0;
                RECT hrc{0, 0, 4096, self->m_previewHeaderH};
                InvalidateRect(hwnd, &hrc, FALSE);
                return 0;
            }
            break;

        case WM_APP + 77: {
            const std::wstring target = std::move(self->m_previewPendingOpenUrl);
            const bool priv = self->m_previewPrivate;
            self->m_previewPendingOpenUrl.clear();
            self->CloseLinkPreviewModal();
            if (!target.empty()) {
                self->CreateTab(target, true, priv);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC paint_dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = std::max<int>(1, rc.right - rc.left);
            const int h = std::max<int>(1, rc.bottom - rc.top);
            layout_buttons(w);

            const ThemeTokens pt = GetChromeThemeTokens(self ? self->m_config.chrome_theme : "oled");

            // Paint outer body background (outside header) + crisp 1px border
            if (ps.rcPaint.bottom > self->m_previewHeaderH) {
                RECT body{0, self->m_previewHeaderH, w, h};
                SetDCBrushColor(paint_dc, RGB((pt.base_bg >> 16) & 0xFFu, (pt.base_bg >> 8) & 0xFFu, pt.base_bg & 0xFFu));
                FillRect(paint_dc, &body, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }

            // Flicker-free double-buffered header with stock DC_BRUSH / DC_PEN (zero GDI allocations/paint)
            if (self->m_previewHeaderBuf.Ensure(paint_dc, w, self->m_previewHeaderH)) {
                HDC dc = self->m_previewHeaderBuf.dc;
                RECT hdr{0, 0, w, self->m_previewHeaderH};
                SetDCBrushColor(dc, RGB((pt.bar_bg >> 16) & 0xFFu, (pt.bar_bg >> 8) & 0xFFu, pt.bar_bg & 0xFFu));
                FillRect(dc, &hdr, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

                RECT div{0, self->m_previewHeaderH - 1, w, self->m_previewHeaderH};
                SetDCBrushColor(dc, RGB((pt.border >> 16) & 0xFFu, (pt.border >> 8) & 0xFFu, pt.border & 0xFFu));
                FillRect(dc, &div, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

                const float s = self->m_previewScale;
                SetBkMode(dc, TRANSPARENT);
                const int txt_l = self->m_previewBtnFwd.right + static_cast<int>(std::lround(10.0f * s));
                const int txt_r = std::max<int>(txt_l + 40, self->m_previewBtnCopy.left - static_cast<int>(std::lround(10.0f * s)));
                const std::string host_u8 = ExtractHost(WideToUtf8(self->m_previewUrl));
                std::wstring label = self->m_previewTitle.empty() ? L"Link Preview" : self->m_previewTitle;
                if (!host_u8.empty()) {
                    label += L"   \u2022   " + Utf8ToWide(host_u8);
                }
                HGDIOBJ old_f = self->m_previewFont ? SelectObject(dc, self->m_previewFont) : nullptr;
                SetTextColor(dc, RGB((pt.text >> 16) & 0xFFu, (pt.text >> 8) & 0xFFu, pt.text & 0xFFu));
                RECT trc{txt_l, 0, txt_r, self->m_previewHeaderH - 1};
                DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &trc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (old_f) SelectObject(dc, old_f);

                HGDIOBJ ob = SelectObject(dc, GetStockObject(DC_BRUSH));
                HGDIOBJ op = SelectObject(dc, GetStockObject(DC_PEN));
                const int rr = static_cast<int>(std::lround(10.0f * s));
                auto draw_pill = [&](const RECT& pr, const wchar_t* text, int id, bool accent, bool danger, bool enabled) {
                    const bool hov = enabled && (self->m_previewHoverBtn == id);
                    auto to_rgb = [](uint32_t c) -> COLORREF {
                        return RGB((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu);
                    };
                    COLORREF bg = danger ? (hov ? RGB(225, 29, 72) : to_rgb(pt.pill_bg))
                                : accent ? (hov ? RGB(125, 211, 252) : RGB(56, 189, 248))
                                         : (hov ? to_rgb(pt.hover_bg) : to_rgb(pt.pill_bg));
                    COLORREF bd = danger ? (hov ? RGB(244, 63, 94) : to_rgb(pt.border))
                                : accent ? RGB(56, 189, 248)
                                         : (hov ? RGB(56, 189, 248) : to_rgb(pt.border));
                    COLORREF fg = !enabled ? to_rgb(pt.muted)
                                : (accent && !danger) ? RGB(10, 13, 18)
                                                      : to_rgb(pt.text);
                    SetDCBrushColor(dc, bg);
                    SetDCPenColor(dc, bd);
                    RoundRect(dc, pr.left, pr.top, pr.right, pr.bottom, rr, rr);
                    HGDIOBJ bf = self->m_previewSubFont ? SelectObject(dc, self->m_previewSubFont) : nullptr;
                    SetTextColor(dc, fg);
                    RECT text_rc = pr;
                    DrawTextW(dc, text, -1, &text_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    if (bf) SelectObject(dc, bf);
                };

                const bool copied = (self->m_previewCopiedUntilMs > 0 && GetTickCount64() < self->m_previewCopiedUntilMs);
                draw_pill(self->m_previewBtnBack, L"\u2190", 4, false, false, self->m_previewCanGoBack);
                draw_pill(self->m_previewBtnFwd, L"\u2192", 5, false, false, self->m_previewCanGoForward);
                draw_pill(self->m_previewBtnCopy, copied ? L"Copied" : L"Copy", 6, copied, false, true);
                draw_pill(self->m_previewBtnSplit, L"Split View", 1, false, false, true);
                draw_pill(self->m_previewBtnOpen, L"Open Tab", 2, true, false, true);
                draw_pill(self->m_previewBtnClose, L"\u2715", 3, false, true, true);
                SelectObject(dc, ob);
                SelectObject(dc, op);

                BitBlt(paint_dc, 0, 0, w, self->m_previewHeaderH, dc, 0, 0, SRCCOPY);
            }

            SetDCBrushColor(paint_dc, RGB((pt.border >> 16) & 0xFFu, (pt.border >> 8) & 0xFFu, pt.border & 0xFFu));
            FrameRect(paint_dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                const int b = hit_btn(pt.x, pt.y);
                const bool clickable = (b == 1 || b == 2 || b == 3 || b == 6 ||
                                        (b == 4 && self->m_previewCanGoBack) ||
                                        (b == 5 && self->m_previewCanGoForward));
                if (clickable) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            break;
        }

        case WM_MOUSEMOVE: {
            if (!self->m_previewTrackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_previewTrackingMouse = true;
            }
            const int nb = hit_btn(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (nb != self->m_previewHoverBtn) {
                self->m_previewHoverBtn = nb;
                RECT hrc{0, 0, 4096, self->m_previewHeaderH};
                InvalidateRect(hwnd, &hrc, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE: {
            self->m_previewTrackingMouse = false;
            if (self->m_previewHoverBtn != 0) {
                self->m_previewHoverBtn = 0;
                RECT hrc{0, 0, 4096, self->m_previewHeaderH};
                InvalidateRect(hwnd, &hrc, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const int btn = hit_btn(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (btn == 4) {
                if (self->m_previewWebView && self->m_previewCanGoBack) self->m_previewWebView->GoBack();
                return 0;
            }
            if (btn == 5) {
                if (self->m_previewWebView && self->m_previewCanGoForward) self->m_previewWebView->GoForward();
                return 0;
            }
            if (btn == 6) {
                if (!self->m_previewUrl.empty()) {
                    CopyTextToClipboard(hwnd, self->m_previewUrl);
                    self->m_previewCopiedUntilMs = GetTickCount64() + 1200ULL;
                    SetTimer(hwnd, 95, 1250, nullptr);
                    RECT hrc{0, 0, 4096, self->m_previewHeaderH};
                    InvalidateRect(hwnd, &hrc, FALSE);
                }
                return 0;
            }
            if (btn == 1) {
                const std::wstring target = self->m_previewUrl;
                const bool priv = self->m_previewPrivate;
                self->CloseLinkPreviewModal();
                self->OpenLinkInSplitView(target, priv);
                return 0;
            }
            if (btn == 2) {
                const std::wstring target = self->m_previewUrl;
                const bool priv = self->m_previewPrivate;
                self->CloseLinkPreviewModal();
                self->CreateTab(target, true, priv);
                return 0;
            }
            if (btn == 3) {
                self->CloseLinkPreviewModal();
                return 0;
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                self->CloseLinkPreviewModal();
                return 0;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                HWND next_hwnd = reinterpret_cast<HWND>(lp);
                if (next_hwnd && (next_hwnd == hwnd || IsChild(hwnd, next_hwnd))) {
                    return 0;
                }
                const uint64_t now = GetTickCount64();
                if (now >= self->m_previewOpenedMs && (now - self->m_previewOpenedMs) < 250ULL) {
                    return 0;
                }
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;

        case WM_CLOSE:
            self->CloseLinkPreviewModal();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace browsebai