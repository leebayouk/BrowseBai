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
    CreateControllerForProfile(
        popup_hwnd, false,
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
                                         act == "open_find_bar" ||
                                         act == "trigger_pip" || act == "print_page" || act == "translate_active_tab" ||
                                         act == "save_pdf" ||
                                         act == "open_read_later" ||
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
    const std::string accent_hex = std::string(GetAccentPalette(ResolveProfileAccentId(m_profileName, m_config.accent_color, m_config.profile_accents)).hex);
    const std::string fallback_html = BuildExtensionFallbackPopupHtml(
        WideToUtf8(ext_name), WideToUtf8(ext_id), ext_enabled, accent_hex);

    CreateControllerForProfile(
        popup_hwnd, false,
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
                                    if (IsRestorableTabUrl(nu)) {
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


} // namespace browsebai