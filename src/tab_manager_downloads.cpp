#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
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
        if (m_onConfigDirty) m_onConfigDirty();
        else SaveConfig(m_config);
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

void TabManager::CloseTabEntryUnnotified(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_tabs.size()) || !m_tabs[static_cast<size_t>(idx)]) return;
    auto& tab = m_tabs[static_cast<size_t>(idx)];
    const int cid = tab->id;
    if (cid == m_splitTabId) m_splitTabId = -1;
    if (!tab->is_private && !tab->is_internal_page && !tab->is_native_start &&
        IsRestorableTabUrl(WideToUtf8(tab->url))) {
        m_closedTabs.push_back(tab->url);
        if (m_closedTabs.size() > 30) m_closedTabs.erase(m_closedTabs.begin());
    }
    RecycleOrCloseController(*tab);
    std::erase(m_mruTabIds, cid);
    m_tabs.erase(m_tabs.begin() + idx);
    if (m_onTabClosed) m_onTabClosed(cid);
}

void TabManager::CloseOtherTabs(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int keep_id = m_tabs[static_cast<size_t>(index)]->id;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[static_cast<size_t>(i)]->id != keep_id && !m_tabs[static_cast<size_t>(i)]->is_pinned) {
            CloseTabEntryUnnotified(i);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)]->id == keep_id) { new_active = i; break; }
    }
    ActivateTab(new_active);
}

void TabManager::CloseTabsToRight(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i > index; --i) {
        if (!m_tabs[static_cast<size_t>(i)]->is_pinned) {
            CloseTabEntryUnnotified(i);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = std::min<int>(index, static_cast<int>(m_tabs.size()) - 1);
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)]->id == active_id) { new_active = i; break; }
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
    if (m_config.bookmarks.empty()) return false;
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start || tab->url.empty()) return false;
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
    if (m_onConfigDirty) m_onConfigDirty();
    else SaveConfig(m_config);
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
        if (tab && !tab->is_private && IsRestorableTabUrl(WideToUtf8(tab->url))) {
            SessionTabRecord rec;
            rec.url = WideToUtf8(tab->url);
            rec.pinned = tab->is_pinned;
            rec.group_name = WideToUtf8(tab->group_name);
            rec.group_color_rgb = tab->group_color;
            rec.group_collapsed = (!tab->group_name.empty() && IsGroupCollapsed(tab->group_name));
            const std::string encoded = SerializeSessionTabRecord(rec);
            if (!encoded.empty()) {
                m_config.session_tabs.push_back(Utf8ToWide(encoded));
            }
        }
    }
}

size_t TabManager::CloseDuplicateTabs() {
    if (m_tabs.size() <= 1) return 0;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    std::vector<std::string> urls;
    urls.reserve(m_tabs.size());
    for (const auto& t : m_tabs) {
        urls.push_back(t ? WideToUtf8(t->url) : std::string{});
    }
    const auto dup_indices = FindDuplicateTabIndices(urls, m_activeIndex);
    size_t closed = 0;
    for (auto it = dup_indices.rbegin(); it != dup_indices.rend(); ++it) {
        const int idx = *it;
        if (idx < 0 || idx >= static_cast<int>(m_tabs.size()) || m_tabs.size() <= 1) continue;
        if (m_tabs[static_cast<size_t>(idx)] && m_tabs[static_cast<size_t>(idx)]->is_pinned) continue;
        CloseTabEntryUnnotified(idx);
        ++closed;
    }
    if (closed > 0) {
        int new_active = std::clamp(m_activeIndex, 0, static_cast<int>(m_tabs.size()) - 1);
        for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
            if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->id == active_id) {
                new_active = i;
                break;
            }
        }
        ActivateTab(new_active);
    }
    return closed;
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
            [this, alive, on_done](HRESULT err) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                const bool ok = SUCCEEDED(err);
                if (ok) {
                    m_config.saved_downloads.clear();
                    m_downloads.erase(
                        std::remove_if(m_downloads.begin(), m_downloads.end(),
                                       [](const std::unique_ptr<DownloadItem>& d) {
                                           return !d || (d->status != DownloadStatus::InProgress && d->status != DownloadStatus::Paused);
                                       }),
                        m_downloads.end());
                    if (m_onConfigDirty) m_onConfigDirty();
                }
                if (on_done) on_done(ok);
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



} // namespace browsebai
