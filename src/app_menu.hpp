#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <string>
#include <vector>

namespace browsebai {

enum class AppMenuCommand {
    None,
    NewTab,
    NewWindow,
    NewPrivateTab,
    ReopenClosedTab,
    ToggleBookmarksBarOn,
    ToggleBookmarksBarOff,
    History,
    Bookmarks,
    Downloads,
    Extensions,
    ClearBrowsingData,
    ZoomOut,
    ZoomReset,
    ZoomIn,
    ToggleFullscreen,
    Print,
    FindInPage,
    ToggleReaderMode,
    ToggleQuickNotes,
    TaskManager,
    SavePage,
    SplitView,
    ToggleVerticalTabs,
    ToggleCompactMode,
    CycleWorkspace,
    SleepBackgroundTabs,
    PictureInPicture,
    ToggleMuteAll,
    DevTools,
    ViewSource,
    Settings,
    CheckUpdates,
    CheckDependencies,
    Exit,
};

struct AppMenuState {
    bool bookmarks_bar_visible = false;
    bool update_available = false;
    bool has_audible_tab = false;
    bool all_audible_muted = false;
    bool split_view_active = false;
    bool vertical_tabs_enabled = false;
    bool compact_mode = false;
    std::wstring active_workspace;
    int64_t combined_ram_bytes = 0;
    int zoom_percent = 100;
    int default_zoom_percent = 100;
    float dpi_scale = 1.0f;
    uint32_t accent_rgb = 0x38BDF8u;
};

class AppMenuPopup {
public:
    AppMenuPopup() = default;
    ~AppMenuPopup();

    void Show(HINSTANCE hInst, HWND owner, int anchor_right_screen_x, int anchor_top_screen_y,
              const AppMenuState& state, std::function<void(AppMenuCommand)> on_command);
    void Hide();
    bool IsVisible() const;

private:
    enum class RowKind {
        QuickTiles,
        SectionHeader,
        Action,
        Separator,
        BookmarksBarToggle,
        ZoomRow,
        Footer,
    };

    enum class IconKind {
        None,
        NewTab,
        NewWindow,
        PrivateEye,
        ReopenTab,
        BookmarksBar,
        HistoryClock,
        BookmarkRibbon,
        DownloadsTray,
        ExtensionsTiles,
        ClearSweep,
        ZoomLens,
        PrintDoc,
        FindPage,
        SavePage,
        TabStack,
        SplitPane,
        SleepMoon,
        PipWindow,
        AudioMute,
        DevCode,
        ViewSource,
        SettingsGear,
        UpdateSpark,
        ExitDoor,
        VerticalRail,
        WorkspaceCards,
        ShieldCheck,
        ReaderBook,
        NotesPad,
        TaskPulse,
    };

    struct QuickTile {
        AppMenuCommand cmd = AppMenuCommand::None;
        IconKind icon = IconKind::None;
        std::wstring label;
        D2D1_RECT_F rect{};
    };

    struct MenuRow {
        RowKind kind = RowKind::Action;
        AppMenuCommand cmd = AppMenuCommand::None;
        IconKind icon = IconKind::None;
        std::wstring label;
        std::wstring shortcut;
        float top = 0.0f;
        float bottom = 0.0f;
    };

    struct SubHit {
        AppMenuCommand cmd = AppMenuCommand::None;
        D2D1_RECT_F rect{};
        bool close_on_click = true;
    };

    struct CachedBuffer {
        HDC dc = nullptr;
        HBITMAP bmp = nullptr;
        HGDIOBJ old_bmp = nullptr;
        int w = 0;
        int h = 0;

        bool Ensure(HDC ref_dc, int nw, int nh);
        void Release();
        ~CachedBuffer() { Release(); }
    };

    void BuildRows();
    void EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC dc);
    void DrawOriginalIcon(IconKind icon, const D2D1_RECT_F& r, ID2D1Brush* brush, bool accent_dot = false);
    SubHit HitTest(float x, float y) const;
    void StepKeyboardSelection(int delta);
    void InvokeCommand(AppMenuCommand cmd, bool close_on_click);

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    HWND m_owner = nullptr;
    AppMenuState m_state{};
    std::function<void(AppMenuCommand)> m_onCommand;
    std::vector<QuickTile> m_quickTiles;
    std::vector<MenuRow> m_rows;
    std::vector<SubHit> m_subHits;
    AppMenuCommand m_hoverCmd = AppMenuCommand::None;
    int m_width = 278;
    int m_height = 468;
    bool m_tracking = false;
    float m_textFmtScale = 0.0f;
    CachedBuffer m_buffer;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_roundStroke;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_labelFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_shortcutFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_centerFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_sectionFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_tileFmt;

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brBg;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brBorder;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDangerHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDanger;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brPill;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brAccent;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brOk;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brText;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brMuted;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brSep;
};

} // namespace browsebai
