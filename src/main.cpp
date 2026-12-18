#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "adblock_engine.hpp"
#include "config.hpp"
#include "tab_manager.hpp"
#include "updater.hpp"
#include "version.hpp"

using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {

constexpr int kTabBarHeight = 38;
constexpr int kNavBarHeight = 40;
constexpr int kChromeHeight = kTabBarHeight + kNavBarHeight;
constexpr int kWinBtnWidth = 44;
constexpr int kTabMaxWidth = 210;
constexpr int kTabMinWidth = 96;
constexpr UINT_PTR kSuspendTimerId = 1;
constexpr int kUrlEditId = 2001;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_FILTER_RESULT = WM_APP + 11;

enum class HitKind {
    None,
    Tab,
    TabClose,
    NewTab,
    Minimize,
    Maximize,
    Close,
    Back,
    Forward,
    Reload,
    Shield,
    Bookmark,
    Menu,
};

struct HitRegion {
    HitKind kind = HitKind::None;
    int index = -1;
    D2D1_RECT_F rect{};
};

} // namespace

class BrowserWindow {
public:
    bool Create(HINSTANCE hInst) {
        m_hInst = hInst;
        m_config = LoadConfig();
        m_adblock = std::make_shared<AdblockEngine>();
        m_adblock->LoadFromDisk();

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"BrowseBaiMainWindow";
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            0, wc.lpszClassName, L"BrowseBai",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1280, 820,
            nullptr, nullptr, hInst, this);
        if (!m_hwnd) return false;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

        InitD2D();
        CreateUrlBar();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config, *m_adblock);
        m_tabs->Initialize([this]() {
            SyncUrlBarFromActiveTab();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        });

        SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
        ShowWindow(m_hwnd, SW_SHOW);
        UpdateWindow(m_hwnd);
        LayoutControls();
        return true;
    }

    int RunLoop() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000)) {
                if (HandleShortcut(msg.wParam)) continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    bool HandleShortcut(WPARAM vk) {
        if (!m_tabs) return false;
        if (vk == 'T') {
            m_tabs->CreateTab(m_config.home_url, true);
            SetFocus(m_urlEdit);
            SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            return true;
        }
        if (vk == 'W') {
            m_tabs->CloseTab(m_tabs->ActiveIndex());
            return true;
        }
        if (vk == 'L') {
            SetFocus(m_urlEdit);
            SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            return true;
        }
        if (vk == 'R') {
            m_tabs->ReloadOrStop();
            return true;
        }
        if (vk == VK_TAB && m_tabs->Tabs().size() > 1) {
            const int count = static_cast<int>(m_tabs->Tabs().size());
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            int next = (m_tabs->ActiveIndex() + (shift ? count - 1 : 1)) % count;
            m_tabs->ActivateTab(next);
            return true;
        }
        return false;
    }

    void InitD2D() {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
        if (m_dwrite) {
            m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                       12.5f, L"en-us", m_textFormat.GetAddressOf());
            if (m_textFormat) {
                m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                m_textFormat->SetTrimming(&trim, nullptr);
            }
            m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                       11.5f, L"en-us", m_badgeFormat.GetAddressOf());
            if (m_badgeFormat) {
                m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    void EnsureRenderTarget() {
        if (m_rt || !m_d2dFactory) return;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
                                     static_cast<UINT32>(kChromeHeight));
        if (SUCCEEDED(m_d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(),
                D2D1::HwndRenderTargetProperties(m_hwnd, sz, D2D1_PRESENT_OPTIONS_NONE),
                m_rt.GetAddressOf())) && m_rt) {
            // Keep Direct2D in 1:1 physical pixels to match Win32 hit-testing at any DPI
            m_rt->SetDpi(96.0f, 96.0f);
        }
    }

    void CreateUrlBar() {
        m_editBgBrush = CreateSolidBrush(RGB(28, 34, 46));
        m_editFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        m_urlEdit = CreateWindowExW(
            0, L"EDIT", m_config.home_url.c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            120, kTabBarHeight + 9, 600, 22,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));
    }

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            SetWindowTextW(m_urlEdit, tab->url.c_str());
        }
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        if (m_rt) {
            m_rt->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(kChromeHeight)));
        }

        const int left_controls = 118;
        const int right_controls = 166;
        const int edit_w = std::max<int>(120, w - left_controls - right_controls);
        if (m_urlEdit) {
            MoveWindow(m_urlEdit, left_controls + 12, kTabBarHeight + 10, edit_w - 24, 20, TRUE);
        }

        if (m_tabs) {
            RECT vp{0, kChromeHeight, w, h};
            m_tabs->ResizeViewport(vp);
        }
        RebuildHitRegions(w);
    }

    void RebuildHitRegions(int w) {
        m_hits.clear();

        m_hits.push_back({HitKind::Close, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth), 0, static_cast<float>(w), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Maximize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 2), 0, static_cast<float>(w - kWinBtnWidth), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Minimize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 3), 0, static_cast<float>(w - kWinBtnWidth * 2), static_cast<float>(kTabBarHeight))});

        const int tab_count = m_tabs ? static_cast<int>(m_tabs->Tabs().size()) : 0;
        const int avail_w = std::max<int>(120, w - kWinBtnWidth * 3 - 44);
        const int tab_w = tab_count > 0
                              ? std::clamp(avail_w / tab_count, kTabMinWidth, kTabMaxWidth)
                              : kTabMaxWidth;
        float x = 8.0f;
        for (int i = 0; i < tab_count; ++i) {
            D2D1_RECT_F tr = D2D1::RectF(x, 6.0f, x + static_cast<float>(tab_w) - 4.0f, static_cast<float>(kTabBarHeight));
            D2D1_RECT_F cr = D2D1::RectF(tr.right - 22.0f, 12.0f, tr.right - 6.0f, 28.0f);
            // TabClose precedes Tab so hit-testing resolves close clicks first
            m_hits.push_back({HitKind::TabClose, i, cr});
            m_hits.push_back({HitKind::Tab, i, tr});
            x += static_cast<float>(tab_w);
        }
        m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(x + 2.0f, 8.0f, x + 30.0f, 34.0f)});

        const float ny1 = static_cast<float>(kTabBarHeight + 5);
        const float ny2 = static_cast<float>(kChromeHeight - 5);
        m_hits.push_back({HitKind::Back, -1, D2D1::RectF(10, ny1, 42, ny2)});
        m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(44, ny1, 76, ny2)});
        m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(78, ny1, 110, ny2)});

        m_hits.push_back({HitKind::Shield, -1, D2D1::RectF(static_cast<float>(w - 156), ny1, static_cast<float>(w - 84), ny2)});
        m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(static_cast<float>(w - 78), ny1, static_cast<float>(w - 46), ny2)});
        m_hits.push_back({HitKind::Menu, -1, D2D1::RectF(static_cast<float>(w - 42), ny1, static_cast<float>(w - 10), ny2)});
    }

    HitRegion HitTestPoint(float px, float py) const {
        for (const auto& h : m_hits) {
            if (px >= h.rect.left && px <= h.rect.right && py >= h.rect.top && py <= h.rect.bottom) {
                return h;
            }
        }
        return {};
    }

    void PaintChrome() {
        EnsureRenderTarget();
        if (!m_rt) return;

        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const float w = static_cast<float>(std::max<LONG>(320, rc.right - rc.left));
        RebuildHitRegions(static_cast<int>(w));

        m_rt->BeginDraw();
        m_rt->Clear(D2D1::ColorF(0x0E121A));

        ComPtr<ID2D1SolidColorBrush> br_nav, br_tab_active, br_tab_hover, br_pill, br_accent, br_text, br_muted, br_danger, br_ok;
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x141A24), br_nav.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x1C2433), br_tab_active.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x171E2B), br_tab_hover.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x1C222E), br_pill.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), br_accent.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), br_text.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), br_muted.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), br_danger.GetAddressOf());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0x10B981), br_ok.GetAddressOf());

        m_rt->FillRectangle(D2D1::RectF(0, static_cast<float>(kTabBarHeight), w, static_cast<float>(kChromeHeight)), br_nav.Get());

        const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
            D2D1::RectF(118.0f, static_cast<float>(kTabBarHeight + 5), w - 166.0f, static_cast<float>(kChromeHeight - 5)),
            12.0f, 12.0f);
        m_rt->FillRoundedRectangle(pill, br_pill.Get());
        m_rt->DrawRoundedRectangle(pill, br_tab_active.Get(), 1.0f);

        // Pass 1: Tabs and toolbar controls (skip TabClose so it renders on top of tab fills)
        const int active_idx = m_tabs ? m_tabs->ActiveIndex() : -1;
        for (const auto& h : m_hits) {
            if (h.kind == HitKind::TabClose) continue;
            const bool hovered = (h.kind == m_hover.kind && h.index == m_hover.index);
            if (h.kind == HitKind::Tab && m_tabs && h.index >= 0 && h.index < static_cast<int>(m_tabs->Tabs().size())) {
                const auto& tab = m_tabs->Tabs()[h.index];
                const bool active = (h.index == active_idx);
                const bool tab_hovered = hovered || (m_hover.kind == HitKind::TabClose && m_hover.index == h.index);
                if (active || tab_hovered) {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 8.0f, 8.0f),
                                               active ? br_tab_active.Get() : br_tab_hover.Get());
                }
                if (active) {
                    m_rt->FillRectangle(D2D1::RectF(h.rect.left + 10.0f, h.rect.top, h.rect.right - 10.0f, h.rect.top + 2.0f),
                                        br_accent.Get());
                }
                D2D1_RECT_F text_rc = D2D1::RectF(h.rect.left + 10.0f, h.rect.top, h.rect.right - 26.0f, h.rect.bottom);
                std::wstring label = tab->is_suspended ? (L"[zZ] " + tab->title) : tab->title;
                if (m_textFormat) {
                    m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_textFormat.Get(),
                                    text_rc, active ? br_text.Get() : br_muted.Get());
                }
            } else if (h.kind == HitKind::NewTab) {
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 6.0f, 6.0f), br_tab_hover.Get());
                if (m_badgeFormat) m_rt->DrawTextW(L"+", 1, m_badgeFormat.Get(), h.rect, br_text.Get());
            } else if (h.kind == HitKind::Minimize || h.kind == HitKind::Maximize || h.kind == HitKind::Close) {
                if (hovered) {
                    m_rt->FillRectangle(h.rect, h.kind == HitKind::Close ? br_danger.Get() : br_tab_hover.Get());
                }
                const wchar_t* sym = (h.kind == HitKind::Minimize) ? L"-" : (h.kind == HitKind::Maximize ? L"[]" : L"X");
                if (m_badgeFormat) {
                    m_rt->DrawTextW(sym, static_cast<UINT32>(wcslen(sym)), m_badgeFormat.Get(), h.rect, br_text.Get());
                }
            } else if (h.kind == HitKind::Back || h.kind == HitKind::Forward || h.kind == HitKind::Reload ||
                       h.kind == HitKind::Bookmark || h.kind == HitKind::Menu) {
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 6.0f, 6.0f), br_tab_active.Get());
                const wchar_t* sym = L"";
                if (h.kind == HitKind::Back) sym = L"<";
                else if (h.kind == HitKind::Forward) sym = L">";
                else if (h.kind == HitKind::Reload) sym = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading) ? L"X" : L"R";
                else if (h.kind == HitKind::Bookmark) sym = L"*";
                else if (h.kind == HitKind::Menu) sym = L"=";
                if (m_badgeFormat) {
                    m_rt->DrawTextW(sym, static_cast<UINT32>(wcslen(sym)), m_badgeFormat.Get(), h.rect, br_text.Get());
                }
            } else if (h.kind == HitKind::Shield) {
                const bool on = m_tabs ? m_tabs->IsCurrentSiteShielded() : true;
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 8.0f, 8.0f),
                                           hovered ? br_tab_active.Get() : br_pill.Get());
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(h.rect, 8.0f, 8.0f),
                                           on ? br_accent.Get() : br_muted.Get(), 1.0f);
                uint32_t blocked = (m_tabs && m_tabs->ActiveTab()) ? m_tabs->ActiveTab()->blocked_count.load() : 0;
                std::wstring label = on ? (L"SHD " + std::to_wstring(blocked)) : L"OFF";
                if (m_badgeFormat) {
                    m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_badgeFormat.Get(),
                                    h.rect, on ? br_ok.Get() : br_muted.Get());
                }
            }
        }

        // Pass 2: Draw TabClose buttons on top of tabs
        for (const auto& h : m_hits) {
            if (h.kind != HitKind::TabClose) continue;
            const bool hovered = (h.kind == m_hover.kind && h.index == m_hover.index);
            if (hovered) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 4.0f, 4.0f), br_danger.Get());
            }
            if (m_badgeFormat) {
                m_rt->DrawTextW(L"x", 1, m_badgeFormat.Get(), h.rect, hovered ? br_text.Get() : br_muted.Get());
            }
        }

        const HRESULT hr = m_rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            m_rt.Reset();
        }
    }

    void ShowBrowserMenu(int screen_x, int screen_y) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"Update Adblock Filter Lists (EasyList + uBO)");
        AppendMenuW(menu, MF_STRING, 2, L"Check for BrowseBai Update (GitHub SHA-256)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 3, L"View Bookmarks");
        AppendMenuW(menu, MF_STRING, 4, L"View Recent History");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        std::wstring ver = L"About BrowseBai v" + std::wstring(kAppVersion);
        AppendMenuW(menu, MF_STRING, 5, ver.c_str());

        const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, screen_x, screen_y, 0, m_hwnd, nullptr);
        DestroyMenu(menu);

        if (cmd == 1) {
            std::thread([hwnd = m_hwnd, adblock = m_adblock]() {
                auto* msg = new std::wstring();
                adblock->SyncOnlineLists(*msg);
                if (!PostMessageW(hwnd, WM_APP_FILTER_RESULT, 0, reinterpret_cast<LPARAM>(msg))) {
                    delete msg;
                }
            }).detach();
        } else if (cmd == 2) {
            std::thread([hwnd = m_hwnd]() {
                auto* res = new UpdateCheckResult(CheckForGitHubUpdate());
                if (!PostMessageW(hwnd, WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                    delete res;
                }
            }).detach();
        } else if (cmd == 3) {
            if (m_config.bookmarks.empty()) {
                MessageBoxW(m_hwnd, L"No bookmarks yet. Click * next to the shield to bookmark a page.", L"Bookmarks", MB_OK);
            } else {
                HMENU bm_menu = CreatePopupMenu();
                for (size_t i = 0; i < m_config.bookmarks.size(); ++i) {
                    AppendMenuW(bm_menu, MF_STRING, 100 + i, m_config.bookmarks[i].title.c_str());
                }
                const int pick = TrackPopupMenu(bm_menu, TPM_RETURNCMD | TPM_RIGHTALIGN, screen_x, screen_y, 0, m_hwnd, nullptr);
                DestroyMenu(bm_menu);
                if (pick >= 100 && static_cast<size_t>(pick - 100) < m_config.bookmarks.size()) {
                    m_tabs->NavigateActive(m_config.bookmarks[pick - 100].url);
                }
            }
        } else if (cmd == 4) {
            if (m_config.history.empty()) {
                MessageBoxW(m_hwnd, L"History is empty.", L"History", MB_OK);
            } else {
                HMENU h_menu = CreatePopupMenu();
                const size_t n = std::min<size_t>(15, m_config.history.size());
                for (size_t i = 0; i < n; ++i) {
                    const size_t idx = m_config.history.size() - 1 - i;
                    AppendMenuW(h_menu, MF_STRING, 200 + i, m_config.history[idx].url.c_str());
                }
                const int pick = TrackPopupMenu(h_menu, TPM_RETURNCMD | TPM_RIGHTALIGN, screen_x, screen_y, 0, m_hwnd, nullptr);
                DestroyMenu(h_menu);
                if (pick >= 200 && static_cast<size_t>(pick - 200) < n) {
                    const size_t idx = m_config.history.size() - 1 - static_cast<size_t>(pick - 200);
                    m_tabs->NavigateActive(m_config.history[idx].url);
                }
            }
        } else if (cmd == 5) {
            std::wstring info = L"BrowseBai v" + std::wstring(kAppVersion) +
                                L"\nUltra-light Win32 + Direct2D + WebView2 browser" +
                                L"\nAdblock Core: Brave adblock-rust (" +
                                std::to_wstring(m_adblock->LoadedRuleLines()) + L" rules loaded)" +
                                L"\nGitHub: https://github.com/leebayouk/BrowseBai";
            MessageBoxW(m_hwnd, info.c_str(), L"About BrowseBai", MB_OK | MB_ICONINFORMATION);
        }
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_NCCALCSIZE:
                if (wp == TRUE) {
                    if (IsZoomed(m_hwnd)) {
                        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
                        MONITORINFO mi{};
                        mi.cbSize = sizeof(mi);
                        if (GetMonitorInfoW(mon, &mi)) {
                            params->rgrc[0] = mi.rcWork;
                        }
                    }
                    return 0;
                }
                break;

            case WM_NCHITTEST: {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(m_hwnd, &pt);
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const int border = 6;
                if (!IsZoomed(m_hwnd)) {
                    const bool left = pt.x < border;
                    const bool right = pt.x >= rc.right - border;
                    const bool top = pt.y < border;
                    const bool bottom = pt.y >= rc.bottom - border;
                    if (top && left) return HTTOPLEFT;
                    if (top && right) return HTTOPRIGHT;
                    if (bottom && left) return HTBOTTOMLEFT;
                    if (bottom && right) return HTBOTTOMRIGHT;
                    if (left) return HTLEFT;
                    if (right) return HTRIGHT;
                    if (top) return HTTOP;
                    if (bottom) return HTBOTTOM;
                }
                if (pt.y < kTabBarHeight) {
                    const auto hit = HitTestPoint(static_cast<float>(pt.x), static_cast<float>(pt.y));
                    if (hit.kind == HitKind::None) return HTCAPTION;
                }
                return HTCLIENT;
            }

            case WM_SIZE:
                LayoutControls();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;

            case WM_MOUSEMOVE: {
                if (!m_trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingMouse = true;
                }
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                    m_hover = hit;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                if (m_hover.kind != HitKind::None) {
                    m_hover = {};
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;

            case WM_LBUTTONUP: {
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Minimize) ShowWindow(m_hwnd, SW_MINIMIZE);
                else if (hit.kind == HitKind::Maximize) ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (hit.kind == HitKind::Close) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true);
                else if (hit.kind == HitKind::TabClose && m_tabs) m_tabs->CloseTab(hit.index);
                else if (hit.kind == HitKind::Tab && m_tabs) m_tabs->ActivateTab(hit.index);
                else if (hit.kind == HitKind::Back && m_tabs) m_tabs->GoBack();
                else if (hit.kind == HitKind::Forward && m_tabs) m_tabs->GoForward();
                else if (hit.kind == HitKind::Reload && m_tabs) m_tabs->ReloadOrStop();
                else if (hit.kind == HitKind::Shield && m_tabs) m_tabs->ToggleSiteShield();
                else if (hit.kind == HitKind::Bookmark && m_tabs) {
                    if (const auto* tab = m_tabs->ActiveTab()) {
                        m_config.bookmarks.push_back({tab->title, tab->url});
                        SaveConfig(m_config);
                        MessageBoxW(m_hwnd, (L"Bookmarked: " + tab->title).c_str(), L"BrowseBai", MB_OK);
                    }
                } else if (hit.kind == HitKind::Menu) {
                    POINT pt{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom)};
                    ClientToScreen(m_hwnd, &pt);
                    ShowBrowserMenu(pt.x, pt.y);
                }
                return 0;
            }

            case WM_CTLCOLOREDIT: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(226, 232, 240));
                SetBkColor(hdc, RGB(28, 34, 46));
                return reinterpret_cast<LRESULT>(m_editBgBrush);
            }

            case WM_TIMER:
                if (wp == kSuspendTimerId && m_tabs) {
                    m_tabs->CheckIdleSuspension();
                }
                return 0;

            case WM_APP_FILTER_RESULT: {
                std::unique_ptr<std::wstring> msg_ptr(reinterpret_cast<std::wstring*>(lp));
                if (msg_ptr) {
                    MessageBoxW(m_hwnd, msg_ptr->c_str(), L"BrowseBai Shield", MB_OK | MB_ICONINFORMATION);
                }
                return 0;
            }

            case WM_APP_UPDATE_RESULT: {
                std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lp));
                if (res) {
                    if (res->update_available) {
                        const int ans = MessageBoxW(
                            m_hwnd,
                            (res->message + L"\n\nDownload, verify SHA-256, and update now?").c_str(),
                            L"BrowseBai Updater", MB_YESNO | MB_ICONQUESTION);
                        if (ans == IDYES) {
                            std::wstring status;
                            if (DownloadAndApplyUpdate(*res, status)) {
                                PostQuitMessage(0);
                            } else {
                                MessageBoxW(m_hwnd, status.c_str(), L"BrowseBai Updater", MB_OK | MB_ICONWARNING);
                            }
                        }
                    } else {
                        MessageBoxW(m_hwnd, res->message.c_str(), L"BrowseBai Updater", MB_OK | MB_ICONINFORMATION);
                    }
                }
                return 0;
            }

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(m_hwnd, &ps);
                PaintChrome();
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_DESTROY:
                KillTimer(m_hwnd, kSuspendTimerId);
                SaveConfig(m_config);
                if (m_editBgBrush) DeleteObject(m_editBgBrush);
                if (m_editFont) DeleteObject(m_editFont);
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN && self->m_tabs) {
                wchar_t buf[2048]{};
                GetWindowTextW(hwnd, buf, 2048);
                self->m_tabs->NavigateActive(buf);
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->m_hwnd = hwnd;
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_urlEdit = nullptr;
    WNDPROC m_origEditProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HFONT m_editFont = nullptr;
    bool m_trackingMouse = false;

    ComPtr<ID2D1Factory> m_d2dFactory;
    ComPtr<ID2D1HwndRenderTarget> m_rt;
    ComPtr<IDWriteFactory> m_dwrite;
    ComPtr<IDWriteTextFormat> m_textFormat;
    ComPtr<IDWriteTextFormat> m_badgeFormat;

    AppConfig m_config;
    std::shared_ptr<AdblockEngine> m_adblock;
    std::unique_ptr<TabManager> m_tabs;
    std::vector<HitRegion> m_hits;
    HitRegion m_hover{};
};

} // namespace browsebai

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    browsebai::BrowserWindow app;
    int code = 0;
    if (app.Create(hInst)) {
        code = app.RunLoop();
    }
    CoUninitialize();
    return code;
}
