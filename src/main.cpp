#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "adblock_engine.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "tab_manager.hpp"
#include "updater.hpp"
#include "version.hpp"

using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {

constexpr int kTabBarHeight = 38;
constexpr int kNavBarHeight = 42;
constexpr int kChromeHeight = kTabBarHeight + kNavBarHeight;
constexpr int kFindBarHeight = 36;
constexpr int kDownloadBarHeight = 38;
constexpr int kWinBtnWidth = 46;
constexpr int kTabMaxWidth = 220;
constexpr int kTabMinWidth = 100;
constexpr UINT_PTR kSuspendTimerId = 1;
constexpr int kUrlEditId = 2001;
constexpr int kFindEditId = 2002;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_FILTER_RESULT = WM_APP + 11;

enum class HitKind {
    None,
    Tab,
    TabClose,
    TabMute,
    NewTab,
    Minimize,
    Maximize,
    Close,
    Back,
    Forward,
    Reload,
    ZoomReset,
    Shield,
    Bookmark,
    Menu,
    FindPrev,
    FindNext,
    FindClose,
    DlPauseResume,
    DlOpenFolder,
    DlDismiss,
};

struct HitRegion {
    HitKind kind = HitKind::None;
    int index = -1;
    D2D1_RECT_F rect{};
};

std::filesystem::path BrowseForPath(HWND owner, bool pick_folder) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    if (pick_folder) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Select Unpacked Extension Folder (containing manifest.json)");
    } else {
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
        dlg->SetTitle(L"Select Chromium Extension ZIP (e.g. Mister Download Manager)");
        static constexpr COMDLG_FILTERSPEC kFilters[] = {
            {L"Extension Archive (*.zip)", L"*.zip"},
            {L"All Files (*.*)", L"*.*"},
        };
        dlg->SetFileTypes(2, kFilters);
    }

    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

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
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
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
        MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(m_hwnd, &margins);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

        InitD2D();
        CreateEditControls();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config, *m_adblock);
        m_tabs->Initialize(
            [this](bool sync_url) {
                const bool dl_now = m_tabs->HasActiveDownloadBar();
                if (dl_now != m_lastDownloadBarVisible) {
                    m_lastDownloadBarVisible = dl_now;
                    LayoutControls();
                }
                if (sync_url) SyncUrlBarFromActiveTab();
                InvalidateAllChrome();
            },
            [this](bool is_fs) {
                SetFullscreenMode(is_fs);
            },
            [this](UINT vk, bool ctrl, bool shift) -> bool {
                return HandleAccelerator(vk, ctrl, shift);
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
            if (msg.message == WM_KEYDOWN) {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (HandleAccelerator(static_cast<UINT>(msg.wParam), ctrl, shift)) {
                    continue;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    int TopChromeTotalHeight() const {
        if (m_isFullscreen) return 0;
        return kChromeHeight + (m_findVisible ? kFindBarHeight : 0);
    }

    int BottomChromeHeight() const {
        if (m_isFullscreen) return 0;
        return (m_tabs && m_tabs->HasActiveDownloadBar()) ? kDownloadBarHeight : 0;
    }

    bool HandleAccelerator(UINT vk, bool ctrl, bool shift) {
        if (vk == VK_F11) {
            SetFullscreenMode(!m_isFullscreen);
            return true;
        }
        if (vk == VK_ESCAPE && m_findVisible) {
            SetFindBarVisible(false);
            return true;
        }
        if (!ctrl || !m_tabs) return false;

        if (vk == 'T' && shift) {
            return m_tabs->ReopenClosedTab();
        }
        if (vk == 'T' && !shift) {
            m_tabs->CreateTab(m_config.home_url, true);
            if (!m_isFullscreen && m_urlEdit) {
                SetFocus(m_urlEdit);
                SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            }
            return true;
        }
        if (vk == 'W' && !shift) {
            m_tabs->CloseTab(m_tabs->ActiveIndex());
            return true;
        }
        if (vk == 'L' && !m_isFullscreen && m_urlEdit) {
            SetFocus(m_urlEdit);
            SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            return true;
        }
        if (vk == 'F' && !m_isFullscreen) {
            SetFindBarVisible(true);
            return true;
        }
        if (vk == 'R') {
            m_tabs->ReloadOrStop();
            return true;
        }
        if (vk == VK_OEM_PLUS || vk == VK_ADD) {
            m_tabs->AdjustZoom(0.10);
            return true;
        }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
            m_tabs->AdjustZoom(-0.10);
            return true;
        }
        if (vk == '0' || vk == VK_NUMPAD0) {
            m_tabs->ResetZoom();
            return true;
        }
        if (vk == VK_TAB && m_tabs->Tabs().size() > 1) {
            const int count = static_cast<int>(m_tabs->Tabs().size());
            int next = (m_tabs->ActiveIndex() + (shift ? count - 1 : 1)) % count;
            m_tabs->ActivateTab(next);
            return true;
        }
        return false;
    }

    void SetFindBarVisible(bool visible) {
        if (m_findVisible == visible) {
            if (visible && m_findEdit) {
                SetFocus(m_findEdit);
                SendMessageW(m_findEdit, EM_SETSEL, 0, -1);
            }
            return;
        }
        m_findVisible = visible;
        if (m_findEdit) {
            ShowWindow(m_findEdit, visible ? SW_SHOW : SW_HIDE);
            if (visible) {
                SetFocus(m_findEdit);
                SendMessageW(m_findEdit, EM_SETSEL, 0, -1);
            }
        }
        LayoutControls();
        InvalidateAllChrome();
    }

    void TriggerFind(bool backwards) {
        if (!m_findEdit || !m_tabs) return;
        wchar_t buf[256]{};
        GetWindowTextW(m_findEdit, buf, 256);
        m_tabs->FindInActivePage(buf, backwards);
    }

    void SetFullscreenMode(bool fullscreen) {
        if (m_isFullscreen == fullscreen) return;
        m_isFullscreen = fullscreen;

        if (m_isFullscreen) {
            m_savedStyle = GetWindowLongW(m_hwnd, GWL_STYLE);
            m_savedPlacement.length = sizeof(m_savedPlacement);
            GetWindowPlacement(m_hwnd, &m_savedPlacement);

            if (m_urlEdit) ShowWindow(m_urlEdit, SW_HIDE);
            if (m_findEdit) ShowWindow(m_findEdit, SW_HIDE);

            DWORD corner = 1 /*DWMWCP_DONOTROUND*/;
            DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

            SetWindowLongW(m_hwnd, GWL_STYLE, m_savedStyle & ~WS_OVERLAPPEDWINDOW);
            HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                SetWindowPos(
                    m_hwnd, HWND_TOP,
                    mi.rcMonitor.left, mi.rcMonitor.top,
                    mi.rcMonitor.right - mi.rcMonitor.left,
                    mi.rcMonitor.bottom - mi.rcMonitor.top,
                    SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            }
        } else {
            SetWindowLongW(m_hwnd, GWL_STYLE, m_savedStyle);
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
            SetWindowPlacement(m_hwnd, &m_savedPlacement);
            SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            if (m_urlEdit) ShowWindow(m_urlEdit, SW_SHOW);
            if (m_findEdit && m_findVisible) ShowWindow(m_findEdit, SW_SHOW);
        }

        LayoutControls();
        InvalidateAllChrome();
    }

    void InvalidateAllChrome() {
        if (!m_hwnd || m_isFullscreen) return;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RECT top_rc{0, 0, rc.right, TopChromeTotalHeight()};
        InvalidateRect(m_hwnd, &top_rc, FALSE);
        const int bot_h = BottomChromeHeight();
        if (bot_h > 0) {
            RECT bot_rc{0, rc.bottom - bot_h, rc.right, rc.bottom};
            InvalidateRect(m_hwnd, &bot_rc, FALSE);
        }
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
                                       11.0f, L"en-us", m_badgeFormat.GetAddressOf());
            if (m_badgeFormat) {
                m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    void ReleaseD2DResources() {
        m_brNav.Reset();
        m_brTabActive.Reset();
        m_brTabHover.Reset();
        m_brPill.Reset();
        m_brPillBorder.Reset();
        m_brAccent.Reset();
        m_brText.Reset();
        m_brMuted.Reset();
        m_brDanger.Reset();
        m_brOk.Reset();
        m_dcTarget.Reset();
    }

    bool EnsureDCRenderTarget() {
        if (m_dcTarget) return true;
        if (!m_d2dFactory) return false;

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) || !m_dcTarget) {
            return false;
        }

        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x141A24), m_brNav.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1E2738), m_brTabActive.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x182030), m_brTabHover.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1C222E), m_brPill.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x2B3548), m_brPillBorder.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), m_brAccent.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), m_brDanger.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
        return true;
    }

    void CreateEditControls() {
        m_editBgBrush = CreateSolidBrush(RGB(28, 34, 46));
        m_editFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        m_urlEdit = CreateWindowExW(
            0, L"EDIT", m_config.home_url.c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            130, kTabBarHeight + 11, 600, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));

        m_findEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            100, kChromeHeight + 8, 220, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFindEditId)), m_hInst, nullptr);
        SendMessageW(m_findEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_findEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origFindProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_findEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(FindEditProc)));
    }

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
        }
    }

    bool ShowZoomPill() const {
        return m_tabs && std::abs(m_tabs->ActiveZoomFactor() - 1.0) > 0.01;
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        if (m_isFullscreen) {
            if (m_tabs) {
                RECT vp{0, 0, w, h};
                m_tabs->ResizeViewport(vp);
            }
            return;
        }

        const int left_controls = 118;
        const int right_controls = ShowZoomPill() ? 226 : 172;
        const int edit_w = std::max<int>(120, w - left_controls - right_controls);
        if (m_urlEdit) {
            MoveWindow(m_urlEdit, left_controls + 14, kTabBarHeight + 11, edit_w - 28, 20, TRUE);
        }

        if (m_findEdit && m_findVisible) {
            const int fx = std::max<int>(16, w - 340);
            MoveWindow(m_findEdit, fx + 10, kChromeHeight + 8, 210, 20, TRUE);
        }

        const int top_h = TopChromeTotalHeight();
        const int bot_h = BottomChromeHeight();
        if (m_tabs) {
            RECT vp{0, top_h, w, std::max<int>(top_h + 1, h - bot_h)};
            m_tabs->ResizeViewport(vp);
        }
        RebuildHitRegions(w, h);
    }

    void RebuildHitRegions(int w, int h) {
        m_hits.clear();
        if (m_isFullscreen) return;

        // Window controls
        m_hits.push_back({HitKind::Close, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth), 0, static_cast<float>(w), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Maximize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 2), 0, static_cast<float>(w - kWinBtnWidth), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Minimize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 3), 0, static_cast<float>(w - kWinBtnWidth * 2), static_cast<float>(kTabBarHeight))});

        // Horizontal tabs
        const int tab_count = m_tabs ? static_cast<int>(m_tabs->Tabs().size()) : 0;
        const int avail_w = std::max<int>(120, w - kWinBtnWidth * 3 - 48);
        const int tab_w = tab_count > 0
                              ? std::clamp(avail_w / tab_count, kTabMinWidth, kTabMaxWidth)
                              : kTabMaxWidth;
        float x = 8.0f;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = m_tabs->Tabs()[i];
            D2D1_RECT_F tr = D2D1::RectF(x, 6.0f, x + static_cast<float>(tab_w) - 4.0f, static_cast<float>(kTabBarHeight));
            D2D1_RECT_F cr = D2D1::RectF(tr.right - 22.0f, 13.0f, tr.right - 6.0f, 29.0f);
            m_hits.push_back({HitKind::TabClose, i, cr});
            if (tab->is_playing_audio || tab->is_muted) {
                D2D1_RECT_F mr = D2D1::RectF(tr.right - 42.0f, 13.0f, tr.right - 24.0f, 29.0f);
                m_hits.push_back({HitKind::TabMute, i, mr});
            }
            m_hits.push_back({HitKind::Tab, i, tr});
            x += static_cast<float>(tab_w);
        }
        m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(x + 4.0f, 8.0f, x + 32.0f, 34.0f)});

        // Nav controls
        const float ny1 = static_cast<float>(kTabBarHeight + 6);
        const float ny2 = static_cast<float>(kChromeHeight - 6);
        m_hits.push_back({HitKind::Back, -1, D2D1::RectF(10, ny1, 42, ny2)});
        m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(44, ny1, 76, ny2)});
        m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(78, ny1, 110, ny2)});

        if (ShowZoomPill()) {
            m_hits.push_back({HitKind::ZoomReset, -1, D2D1::RectF(static_cast<float>(w - 218), ny1, static_cast<float>(w - 168), ny2)});
        }
        m_hits.push_back({HitKind::Shield, -1, D2D1::RectF(static_cast<float>(w - 162), ny1, static_cast<float>(w - 86), ny2)});
        m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(static_cast<float>(w - 80), ny1, static_cast<float>(w - 48), ny2)});
        m_hits.push_back({HitKind::Menu, -1, D2D1::RectF(static_cast<float>(w - 42), ny1, static_cast<float>(w - 10), ny2)});

        // Find bar buttons
        if (m_findVisible) {
            const float fy1 = static_cast<float>(kChromeHeight + 5);
            const float fy2 = static_cast<float>(kChromeHeight + kFindBarHeight - 5);
            m_hits.push_back({HitKind::FindPrev, -1, D2D1::RectF(static_cast<float>(w - 110), fy1, static_cast<float>(w - 80), fy2)});
            m_hits.push_back({HitKind::FindNext, -1, D2D1::RectF(static_cast<float>(w - 76), fy1, static_cast<float>(w - 46), fy2)});
            m_hits.push_back({HitKind::FindClose, -1, D2D1::RectF(static_cast<float>(w - 40), fy1, static_cast<float>(w - 12), fy2)});
        }

        // Bottom download bar buttons
        if (m_tabs && m_tabs->HasActiveDownloadBar()) {
            const float dy1 = static_cast<float>(h - kDownloadBarHeight + 6);
            const float dy2 = static_cast<float>(h - 6);
            m_hits.push_back({HitKind::DlPauseResume, -1, D2D1::RectF(static_cast<float>(w - 210), dy1, static_cast<float>(w - 134), dy2)});
            m_hits.push_back({HitKind::DlOpenFolder, -1, D2D1::RectF(static_cast<float>(w - 128), dy1, static_cast<float>(w - 48), dy2)});
            m_hits.push_back({HitKind::DlDismiss, -1, D2D1::RectF(static_cast<float>(w - 42), dy1, static_cast<float>(w - 12), dy2)});
        }
    }

    HitRegion HitTestPoint(float px, float py) const {
        for (const auto& h : m_hits) {
            if (px >= h.rect.left && px <= h.rect.right && py >= h.rect.top && py <= h.rect.bottom) {
                return h;
            }
        }
        return {};
    }

    void DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush) {
        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        if (kind == HitKind::Back || kind == HitKind::FindPrev) {
            m_dcTarget->DrawLine({cx + 3.0f, cy - 5.0f}, {cx - 3.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx - 3.0f, cy}, {cx + 3.0f, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::Forward || kind == HitKind::FindNext) {
            m_dcTarget->DrawLine({cx - 3.0f, cy - 5.0f}, {cx + 3.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx + 3.0f, cy}, {cx - 3.0f, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::Reload) {
            const bool loading = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
            if (loading) {
                m_dcTarget->DrawLine({cx - 4.0f, cy - 4.0f}, {cx + 4.0f, cy + 4.0f}, brush, 1.6f);
                m_dcTarget->DrawLine({cx + 4.0f, cy - 4.0f}, {cx - 4.0f, cy + 4.0f}, brush, 1.6f);
            } else {
                m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.5f, 5.5f), brush, 1.5f);
                m_dcTarget->DrawLine({cx + 3.0f, cy - 6.0f}, {cx + 6.0f, cy - 2.0f}, brush, 1.5f);
            }
        } else if (kind == HitKind::NewTab) {
            m_dcTarget->DrawLine({cx - 5.0f, cy}, {cx + 5.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx, cy - 5.0f}, {cx, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::TabClose || kind == HitKind::FindClose || kind == HitKind::DlDismiss) {
            m_dcTarget->DrawLine({cx - 3.5f, cy - 3.5f}, {cx + 3.5f, cy + 3.5f}, brush, 1.4f);
            m_dcTarget->DrawLine({cx + 3.5f, cy - 3.5f}, {cx - 3.5f, cy + 3.5f}, brush, 1.4f);
        } else if (kind == HitKind::Minimize) {
            m_dcTarget->DrawLine({cx - 5.0f, cy}, {cx + 5.0f, cy}, brush, 1.4f);
        } else if (kind == HitKind::Maximize) {
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f), brush, 1.4f);
        } else if (kind == HitKind::Close) {
            m_dcTarget->DrawLine({cx - 4.5f, cy - 4.5f}, {cx + 4.5f, cy + 4.5f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx + 4.5f, cy - 4.5f}, {cx - 4.5f, cy + 4.5f}, brush, 1.5f);
        } else if (kind == HitKind::Bookmark) {
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), brush, 1.4f);
            m_dcTarget->DrawLine({cx - 4.5f, cy + 5.5f}, {cx, cy + 2.0f}, brush, 1.4f);
            m_dcTarget->DrawLine({cx, cy + 2.0f}, {cx + 4.5f, cy + 5.5f}, brush, 1.4f);
        } else if (kind == HitKind::Menu) {
            m_dcTarget->DrawLine({cx - 6.0f, cy - 4.0f}, {cx + 6.0f, cy - 4.0f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx - 6.0f, cy}, {cx + 6.0f, cy}, brush, 1.5f);
            m_dcTarget->DrawLine({cx - 6.0f, cy + 4.0f}, {cx + 6.0f, cy + 4.0f}, brush, 1.5f);
        }
    }

    void PaintStrip(HDC paint_dc, int dest_y, int w, int strip_h, std::function<void()> draw_fn) {
        if (strip_h <= 0 || !EnsureDCRenderTarget()) return;
        HDC mem_dc = CreateCompatibleDC(paint_dc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -strip_h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(paint_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib) {
            DeleteDC(mem_dc);
            return;
        }
        HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

        RECT bind_rc{0, 0, w, strip_h};
        if (SUCCEEDED(m_dcTarget->BindDC(mem_dc, &bind_rc))) {
            m_dcTarget->BeginDraw();
            draw_fn();
            const HRESULT hr = m_dcTarget->EndDraw();
            if (hr == D2DERR_RECREATE_TARGET) {
                ReleaseD2DResources();
            }
        }
        BitBlt(paint_dc, 0, dest_y, w, strip_h, mem_dc, 0, 0, SRCCOPY);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(dib);
        DeleteDC(mem_dc);
    }

    void PaintAll(HDC paint_dc) {
        if (m_isFullscreen) return;

        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);
        RebuildHitRegions(w, h);

        const int top_h = TopChromeTotalHeight();
        PaintStrip(paint_dc, 0, w, top_h, [&]() {
            m_dcTarget->Clear(D2D1::ColorF(0x0E121A));
            const float wf = static_cast<float>(w);

            m_dcTarget->FillRectangle(
                D2D1::RectF(0, static_cast<float>(kTabBarHeight), wf, static_cast<float>(kChromeHeight)),
                m_brNav.Get());
            m_dcTarget->DrawLine(
                {0, static_cast<float>(kChromeHeight) - 0.5f},
                {wf, static_cast<float>(kChromeHeight) - 0.5f},
                m_brPillBorder.Get(), 1.0f);

            const float pill_right = ShowZoomPill() ? (wf - 226.0f) : (wf - 172.0f);
            const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                D2D1::RectF(118.0f, static_cast<float>(kTabBarHeight + 6), pill_right, static_cast<float>(kChromeHeight - 6)),
                14.0f, 14.0f);
            m_dcTarget->FillRoundedRectangle(pill, m_brPill.Get());
            m_dcTarget->DrawRoundedRectangle(pill, m_brPillBorder.Get(), 1.0f);

            if (m_findVisible) {
                m_dcTarget->FillRectangle(
                    D2D1::RectF(0, static_cast<float>(kChromeHeight), wf, static_cast<float>(top_h)),
                    m_brNav.Get());
                m_dcTarget->DrawLine(
                    {0, static_cast<float>(top_h) - 0.5f},
                    {wf, static_cast<float>(top_h) - 0.5f},
                    m_brPillBorder.Get(), 1.0f);
                const float fx = static_cast<float>(std::max<int>(16, w - 340));
                const D2D1_ROUNDED_RECT fpill = D2D1::RoundedRect(
                    D2D1::RectF(fx, static_cast<float>(kChromeHeight + 5), static_cast<float>(w - 116), static_cast<float>(top_h - 5)),
                    8.0f, 8.0f);
                m_dcTarget->FillRoundedRectangle(fpill, m_brPill.Get());
                m_dcTarget->DrawRoundedRectangle(fpill, m_brAccent.Get(), 1.0f);
                if (m_textFormat) {
                    D2D1_RECT_F lbl{14.0f, static_cast<float>(kChromeHeight), fx - 12.0f, static_cast<float>(top_h)};
                    m_dcTarget->DrawTextW(L"Find in page (Enter: next, Shift+Enter: prev, Esc: close)", 55,
                                          m_textFormat.Get(), lbl, m_brMuted.Get());
                }
            }

            const int active_idx = m_tabs ? m_tabs->ActiveIndex() : -1;
            const auto* active_tab = m_tabs ? m_tabs->ActiveTab() : nullptr;

            // Pass 1: tabs + toolbar + find bar
            for (const auto& hreg : m_hits) {
                if (hreg.kind == HitKind::TabClose || hreg.kind == HitKind::TabMute ||
                    hreg.kind == HitKind::DlPauseResume || hreg.kind == HitKind::DlOpenFolder ||
                    hreg.kind == HitKind::DlDismiss) continue;

                const bool hovered = (hreg.kind == m_hover.kind && hreg.index == m_hover.index);

                if (hreg.kind == HitKind::Tab && m_tabs && hreg.index >= 0 && hreg.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hreg.index];
                    const bool active = (hreg.index == active_idx);
                    const bool tab_hovered = hovered ||
                        ((m_hover.kind == HitKind::TabClose || m_hover.kind == HitKind::TabMute) && m_hover.index == hreg.index);
                    if (active || tab_hovered) {
                        m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                         active ? m_brTabActive.Get() : m_brTabHover.Get());
                    }
                    if (active) {
                        m_dcTarget->FillRectangle(
                            D2D1::RectF(hreg.rect.left + 12.0f, hreg.rect.top, hreg.rect.right - 12.0f, hreg.rect.top + 2.0f),
                            m_brAccent.Get());
                    }
                    const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 46.0f : 26.0f;
                    D2D1_RECT_F text_rc = D2D1::RectF(hreg.rect.left + 10.0f, hreg.rect.top, hreg.rect.right - right_pad, hreg.rect.bottom);
                    std::wstring label = tab->is_suspended ? (L"[zZ] " + tab->title) : tab->title;
                    if (m_textFormat) {
                        m_dcTarget->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_textFormat.Get(),
                                              text_rc, active ? m_brText.Get() : m_brMuted.Get());
                    }
                } else if (hreg.kind == HitKind::NewTab) {
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f, 6.0f), m_brTabHover.Get());
                    DrawGlyph(hreg.kind, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::Minimize || hreg.kind == HitKind::Maximize || hreg.kind == HitKind::Close) {
                    if (hovered) {
                        m_dcTarget->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
                    }
                    DrawGlyph(hreg.kind, hreg.rect, m_brText.Get());
                } else if (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward || hreg.kind == HitKind::Reload ||
                           hreg.kind == HitKind::Bookmark || hreg.kind == HitKind::Menu ||
                           hreg.kind == HitKind::FindPrev || hreg.kind == HitKind::FindNext || hreg.kind == HitKind::FindClose) {
                    const bool enabled = (hreg.kind == HitKind::Back) ? (active_tab && active_tab->can_go_back)
                                       : (hreg.kind == HitKind::Forward) ? (active_tab && active_tab->can_go_forward)
                                       : true;
                    if (hovered && enabled) {
                        m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f, 6.0f),
                                                         hreg.kind == HitKind::FindClose ? m_brDanger.Get() : m_brTabActive.Get());
                    }
                    DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::ZoomReset) {
                    m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                     hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f), m_brPillBorder.Get(), 1.0f);
                    const int pct = static_cast<int>(std::lround(m_tabs->ActiveZoomFactor() * 100.0));
                    std::wstring zlbl = std::to_wstring(pct) + L"%";
                    if (m_badgeFormat) {
                        m_dcTarget->DrawTextW(zlbl.c_str(), static_cast<UINT32>(zlbl.size()), m_badgeFormat.Get(),
                                              hreg.rect, m_brAccent.Get());
                    }
                } else if (hreg.kind == HitKind::Shield) {
                    const bool on = m_tabs ? m_tabs->IsCurrentSiteShielded() : true;
                    m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                     hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                     on ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
                    uint32_t blocked = active_tab ? active_tab->blocked_count.load(std::memory_order_relaxed) : 0;
                    std::wstring label = on ? (L"SHD " + std::to_wstring(blocked)) : L"OFF";
                    if (m_badgeFormat) {
                        m_dcTarget->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_badgeFormat.Get(),
                                              hreg.rect, on ? m_brOk.Get() : m_brMuted.Get());
                    }
                }
            }

            // Pass 2: Tab close and Tab mute overlays
            for (const auto& hreg : m_hits) {
                const bool hovered = (hreg.kind == m_hover.kind && hreg.index == m_hover.index);
                if (hreg.kind == HitKind::TabClose) {
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 4.0f, 4.0f), m_brDanger.Get());
                    DrawGlyph(HitKind::TabClose, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::TabMute && m_tabs && hreg.index >= 0 && hreg.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hreg.index];
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 4.0f, 4.0f), m_brTabHover.Get());
                    const wchar_t* lbl = tab->is_muted ? L"M" : L"A";
                    if (m_badgeFormat) {
                        m_dcTarget->DrawTextW(lbl, 1, m_badgeFormat.Get(), hreg.rect,
                                              tab->is_muted ? m_brDanger.Get() : m_brAccent.Get());
                    }
                }
            }
        });

        // Bottom Download Bar strip
        const int bot_h = BottomChromeHeight();
        if (bot_h > 0 && m_tabs && m_tabs->LatestDownload()) {
            const auto* dl = m_tabs->LatestDownload();
            const int bot_y = h - bot_h;
            PaintStrip(paint_dc, bot_y, w, bot_h, [&]() {
                m_dcTarget->Clear(D2D1::ColorF(0x141A24));
                const float wf = static_cast<float>(w);
                m_dcTarget->DrawLine({0, 0.5f}, {wf, 0.5f}, m_brPillBorder.Get(), 1.0f);

                // Progress bar background & fill
                const float prog_w = std::max<float>(120.0f, wf - 230.0f);
                const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(
                    D2D1::RectF(12.0f, 6.0f, 12.0f + prog_w, static_cast<float>(bot_h - 6)), 6.0f, 6.0f);
                m_dcTarget->FillRoundedRectangle(track, m_brPill.Get());

                float frac = 0.0f;
                if (dl->status == DownloadStatus::Completed || dl->status == DownloadStatus::HandedOff) {
                    frac = 1.0f;
                } else if (dl->total_bytes > 0) {
                    frac = std::clamp(static_cast<float>(dl->bytes_received) / static_cast<float>(dl->total_bytes), 0.0f, 1.0f);
                }
                if (frac > 0.0f) {
                    const D2D1_ROUNDED_RECT fill = D2D1::RoundedRect(
                        D2D1::RectF(12.0f, 6.0f, 12.0f + prog_w * frac, static_cast<float>(bot_h - 6)), 6.0f, 6.0f);
                    m_dcTarget->FillRoundedRectangle(
                        fill, dl->status == DownloadStatus::Completed ? m_brOk.Get() : m_brTabActive.Get());
                }

                std::wstring status_txt = dl->filename + L"  -  ";
                if (dl->status == DownloadStatus::Completed) {
                    status_txt += L"Done (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
                } else if (dl->status == DownloadStatus::HandedOff) {
                    status_txt += L"Sent to External Download Manager";
                } else if (dl->status == DownloadStatus::Paused) {
                    status_txt += L"Paused (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
                } else if (dl->status == DownloadStatus::Interrupted) {
                    status_txt += L"Interrupted";
                } else {
                    status_txt += Utf8ToWide(FormatBytes(dl->bytes_received));
                    if (dl->total_bytes > 0) {
                        status_txt += L" / " + Utf8ToWide(FormatBytes(dl->total_bytes));
                    }
                }
                if (m_textFormat) {
                    D2D1_RECT_F tr{22.0f, 6.0f, 12.0f + prog_w - 10.0f, static_cast<float>(bot_h - 6)};
                    m_dcTarget->DrawTextW(status_txt.c_str(), static_cast<UINT32>(status_txt.size()),
                                          m_textFormat.Get(), tr, m_brText.Get());
                }

                for (const auto& hreg : m_hits) {
                    if (hreg.kind != HitKind::DlPauseResume && hreg.kind != HitKind::DlOpenFolder &&
                        hreg.kind != HitKind::DlDismiss) continue;
                    D2D1_RECT_F local = hreg.rect;
                    local.top -= static_cast<float>(bot_y);
                    local.bottom -= static_cast<float>(bot_y);
                    const bool hovered = (hreg.kind == m_hover.kind);
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(local, 6.0f, 6.0f),
                        hovered ? (hreg.kind == HitKind::DlDismiss ? m_brDanger.Get() : m_brTabActive.Get()) : m_brPill.Get());
                    if (hreg.kind == HitKind::DlDismiss) {
                        DrawGlyph(HitKind::DlDismiss, local, m_brText.Get());
                    } else if (m_badgeFormat) {
                        const wchar_t* lbl = (hreg.kind == HitKind::DlOpenFolder)
                            ? L"Folder"
                            : (dl->status == DownloadStatus::Paused ? L"Resume" : L"Pause");
                        m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(), local, m_brText.Get());
                    }
                }
            });
        }
    }

    void ApplySearchEngine(const std::string& engine_id) {
        m_config.search_engine = engine_id;
        SaveConfig(m_config);
        if (auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && tab->url == kNewTabUrlW) {
            m_tabs->ReloadOrStop();
        }
        std::wstring msg = L"Default search engine set to " +
                           Utf8ToWide(std::string(GetSearchEngineName(engine_id))) + L".";
        MessageBoxW(m_hwnd, msg.c_str(), L"BrowseBai", MB_OK | MB_ICONINFORMATION);
    }

    void ShowBrowserMenu(int screen_x, int screen_y) {
        HMENU menu = CreatePopupMenu();

        // Search Engine submenu
        HMENU search_sub = CreatePopupMenu();
        auto add_se = [&](UINT id, const char* key, const wchar_t* label) {
            UINT flags = MF_STRING | (m_config.search_engine == key ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(search_sub, flags, id, label);
        };
        add_se(301, "duckduckgo", L"DuckDuckGo");
        add_se(302, "google", L"Google");
        add_se(303, "brave", L"Brave Search");
        add_se(304, "bing", L"Bing");
        add_se(305, "startpage", L"Startpage");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(search_sub), L"Search Engine");

        // Extensions submenu
        HMENU ext_sub = CreatePopupMenu();
        AppendMenuW(ext_sub, MF_STRING, 401, L"Install Extension from .zip (e.g. Mister Download Manager)...");
        AppendMenuW(ext_sub, MF_STRING, 402, L"Install Unpacked Extension Folder...");
        AppendMenuW(ext_sub, MF_STRING, 403, L"Manage / Remove Installed Extensions...");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(ext_sub), L"Extensions");

        // Settings & Privacy submenu
        HMENU set_sub = CreatePopupMenu();
        AppendMenuW(set_sub, MF_STRING | (m_config.idle_suspend_minutes == 5 ? MF_CHECKED : MF_UNCHECKED), 601, L"RAM Guard: Sleep Tabs After 5 min");
        AppendMenuW(set_sub, MF_STRING | (m_config.idle_suspend_minutes == 10 ? MF_CHECKED : MF_UNCHECKED), 602, L"RAM Guard: Sleep Tabs After 10 min");
        AppendMenuW(set_sub, MF_STRING | (m_config.idle_suspend_minutes == 30 ? MF_CHECKED : MF_UNCHECKED), 603, L"RAM Guard: Sleep Tabs After 30 min");
        AppendMenuW(set_sub, MF_STRING | (m_config.idle_suspend_minutes == 0 ? MF_CHECKED : MF_UNCHECKED), 604, L"RAM Guard: Off");
        AppendMenuW(set_sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(set_sub, MF_STRING | (m_config.restore_session ? MF_CHECKED : MF_UNCHECKED), 605, L"Restore Open Tabs on Startup");
        AppendMenuW(set_sub, MF_STRING | (m_config.clear_on_exit ? MF_CHECKED : MF_UNCHECKED), 606, L"Clear Cache & Cookies on Exit");
        AppendMenuW(set_sub, MF_STRING | (m_config.external_downloader_handoff ? MF_CHECKED : MF_UNCHECKED), 607, L"Auto-Handoff Downloads to IDM");
        AppendMenuW(set_sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(set_sub, MF_STRING, 608, L"Clear Browsing Data Now");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(set_sub), L"Settings & Privacy");

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 610, L"Find in Page (Ctrl+F)");
        AppendMenuW(menu, MF_STRING, 611, L"Reopen Closed Tab (Ctrl+Shift+T)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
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

        if (cmd == 301) ApplySearchEngine("duckduckgo");
        else if (cmd == 302) ApplySearchEngine("google");
        else if (cmd == 303) ApplySearchEngine("brave");
        else if (cmd == 304) ApplySearchEngine("bing");
        else if (cmd == 305) ApplySearchEngine("startpage");
        else if (cmd == 601) { m_config.idle_suspend_minutes = 5; SaveConfig(m_config); }
        else if (cmd == 602) { m_config.idle_suspend_minutes = 10; SaveConfig(m_config); }
        else if (cmd == 603) { m_config.idle_suspend_minutes = 30; SaveConfig(m_config); }
        else if (cmd == 604) { m_config.idle_suspend_minutes = 0; SaveConfig(m_config); }
        else if (cmd == 605) { m_config.restore_session = !m_config.restore_session; SaveConfig(m_config); }
        else if (cmd == 606) { m_config.clear_on_exit = !m_config.clear_on_exit; SaveConfig(m_config); }
        else if (cmd == 607) { m_config.external_downloader_handoff = !m_config.external_downloader_handoff; SaveConfig(m_config); }
        else if (cmd == 608 && m_tabs) {
            m_tabs->ClearBrowsingDataNow([hwnd = m_hwnd](bool ok) {
                MessageBoxW(hwnd, ok ? L"Cookies, cache, and site storage cleared." : L"Could not clear browsing data.",
                            L"BrowseBai Privacy", MB_OK | MB_ICONINFORMATION);
            });
        } else if (cmd == 610) {
            SetFindBarVisible(true);
        } else if (cmd == 611 && m_tabs) {
            m_tabs->ReopenClosedTab();
        } else if (cmd == 401 && m_tabs) {
            const auto zip_path = BrowseForPath(m_hwnd, false);
            if (!zip_path.empty()) {
                m_tabs->InstallExtensionFromZip(zip_path, [hwnd = m_hwnd](bool ok, const std::wstring& msg) {
                    MessageBoxW(hwnd, msg.c_str(), L"BrowseBai Extensions",
                                MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
                });
            }
        } else if (cmd == 402 && m_tabs) {
            const auto folder_path = BrowseForPath(m_hwnd, true);
            if (!folder_path.empty()) {
                m_tabs->InstallExtensionFromFolder(folder_path, [hwnd = m_hwnd](bool ok, const std::wstring& msg) {
                    MessageBoxW(hwnd, msg.c_str(), L"BrowseBai Extensions",
                                MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
                });
            }
        } else if (cmd == 403 && m_tabs) {
            m_tabs->GetInstalledExtensions([this, screen_x, screen_y](std::vector<ExtensionInfo> exts) {
                if (exts.empty()) {
                    MessageBoxW(m_hwnd,
                                L"No extensions installed yet.\nUse Extensions -> Install Extension from .zip or Folder.",
                                L"BrowseBai Extensions", MB_OK | MB_ICONINFORMATION);
                    return;
                }
                HMENU emenu = CreatePopupMenu();
                for (size_t i = 0; i < exts.size(); ++i) {
                    std::wstring item = L"Remove: " + (exts[i].name.empty() ? exts[i].id : exts[i].name);
                    AppendMenuW(emenu, MF_STRING, 500 + i, item.c_str());
                }
                const int pick = TrackPopupMenu(emenu, TPM_RETURNCMD | TPM_RIGHTALIGN, screen_x, screen_y, 0, m_hwnd, nullptr);
                DestroyMenu(emenu);
                if (pick >= 500 && static_cast<size_t>(pick - 500) < exts.size()) {
                    const auto& target = exts[static_cast<size_t>(pick - 500)];
                    m_tabs->RemoveExtensionById(target.id, [hwnd = m_hwnd](bool ok, const std::wstring& msg) {
                        MessageBoxW(hwnd, msg.c_str(), L"BrowseBai Extensions",
                                    MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
                    });
                }
            });
        } else if (cmd == 1) {
            std::thread([hwnd = m_hwnd, adblock = m_adblock, custom_url = m_config.custom_filter_url]() {
                auto* msg = new std::wstring();
                adblock->SyncOnlineLists(*msg, custom_url);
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
                MessageBoxW(m_hwnd, L"No bookmarks yet. Click the bookmark icon next to the shield to save a page.", L"Bookmarks", MB_OK);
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
                                L"\nSearch Engine: " + Utf8ToWide(std::string(GetSearchEngineName(m_config.search_engine))) +
                                L"\nAdblock Core: Brave adblock-rust (" +
                                std::to_wstring(m_adblock->LoadedRuleLines()) + L" rules, " +
                                std::to_wstring(m_config.total_ads_blocked) + L" ads blocked)" +
                                L"\nGitHub: https://github.com/leebayouk/BrowseBai";
            MessageBoxW(m_hwnd, info.c_str(), L"About BrowseBai", MB_OK | MB_ICONINFORMATION);
        }
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

            case WM_NCCALCSIZE:
                if (wp == TRUE) {
                    if (m_isFullscreen) return 0;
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
                if (m_isFullscreen) return HTCLIENT;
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
                InvalidateAllChrome();
                return 0;

            case WM_MOUSEMOVE: {
                if (m_isFullscreen) return 0;
                if (!m_trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingMouse = true;
                }
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                    m_hover = hit;
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                if (m_hover.kind != HitKind::None) {
                    m_hover = {};
                    InvalidateAllChrome();
                }
                return 0;

            case WM_LBUTTONUP: {
                if (m_isFullscreen) return 0;
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Minimize) ShowWindow(m_hwnd, SW_MINIMIZE);
                else if (hit.kind == HitKind::Maximize) ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (hit.kind == HitKind::Close) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true);
                else if (hit.kind == HitKind::TabClose && m_tabs) m_tabs->CloseTab(hit.index);
                else if (hit.kind == HitKind::TabMute && m_tabs) m_tabs->ToggleTabMute(hit.index);
                else if (hit.kind == HitKind::Tab && m_tabs) m_tabs->ActivateTab(hit.index);
                else if (hit.kind == HitKind::Back && m_tabs) m_tabs->GoBack();
                else if (hit.kind == HitKind::Forward && m_tabs) m_tabs->GoForward();
                else if (hit.kind == HitKind::Reload && m_tabs) m_tabs->ReloadOrStop();
                else if (hit.kind == HitKind::ZoomReset && m_tabs) { m_tabs->ResetZoom(); LayoutControls(); }
                else if (hit.kind == HitKind::Shield && m_tabs) m_tabs->ToggleSiteShield();
                else if (hit.kind == HitKind::FindPrev) TriggerFind(true);
                else if (hit.kind == HitKind::FindNext) TriggerFind(false);
                else if (hit.kind == HitKind::FindClose) SetFindBarVisible(false);
                else if (hit.kind == HitKind::DlPauseResume && m_tabs) m_tabs->ToggleLatestDownloadPause();
                else if (hit.kind == HitKind::DlOpenFolder && m_tabs) m_tabs->OpenLatestDownloadFolder();
                else if (hit.kind == HitKind::DlDismiss && m_tabs) {
                    m_tabs->CancelOrDismissLatestDownload();
                    m_lastDownloadBarVisible = m_tabs->HasActiveDownloadBar();
                    LayoutControls();
                    InvalidateAllChrome();
                } else if (hit.kind == HitKind::Bookmark && m_tabs) {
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
                HDC dc = BeginPaint(m_hwnd, &ps);
                PaintAll(dc);
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_CLOSE:
                if (m_tabs) {
                    m_tabs->SaveSessionTabs();
                    if (m_config.clear_on_exit && !m_clearingBeforeExit) {
                        m_clearingBeforeExit = true;
                        m_tabs->ClearBrowsingDataNow([hwnd = m_hwnd](bool) {
                            DestroyWindow(hwnd);
                        });
                        return 0;
                    }
                }
                DestroyWindow(m_hwnd);
                return 0;

            case WM_DESTROY:
                KillTimer(m_hwnd, kSuspendTimerId);
                m_tabs.reset();
                ReleaseD2DResources();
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

    static LRESULT CALLBACK FindEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                self->TriggerFind(shift);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->SetFindBarVisible(false);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origFindProc, hwnd, msg, wp, lp);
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
    HWND m_findEdit = nullptr;
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origFindProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HFONT m_editFont = nullptr;
    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_findVisible = false;
    bool m_lastDownloadBarVisible = false;
    bool m_clearingBeforeExit = false;
    LONG m_savedStyle = 0;
    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};

    ComPtr<ID2D1Factory> m_d2dFactory;
    ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    ComPtr<IDWriteFactory> m_dwrite;
    ComPtr<IDWriteTextFormat> m_textFormat;
    ComPtr<IDWriteTextFormat> m_badgeFormat;

    ComPtr<ID2D1SolidColorBrush> m_brNav;
    ComPtr<ID2D1SolidColorBrush> m_brTabActive;
    ComPtr<ID2D1SolidColorBrush> m_brTabHover;
    ComPtr<ID2D1SolidColorBrush> m_brPill;
    ComPtr<ID2D1SolidColorBrush> m_brPillBorder;
    ComPtr<ID2D1SolidColorBrush> m_brAccent;
    ComPtr<ID2D1SolidColorBrush> m_brText;
    ComPtr<ID2D1SolidColorBrush> m_brMuted;
    ComPtr<ID2D1SolidColorBrush> m_brDanger;
    ComPtr<ID2D1SolidColorBrush> m_brOk;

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
