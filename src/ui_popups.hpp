#pragma once

#include "core_logic.hpp"
#include "popup_fade.hpp"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace browsebai {

struct AutocompletePopupRow {
    std::wstring title;
    std::wstring url;
    std::string kind; // "opentab", "bookmark", "url", "search"
    int open_tab_index = -1;
};

class AutocompletePopup {
public:
    AutocompletePopup() = default;
    ~AutocompletePopup();

    void Show(HINSTANCE hInst, HWND owner, int left_screen_x, int top_screen_y, int width_px,
              float dpi_scale, uint32_t accent_rgb,
              std::vector<AutocompletePopupRow> rows,
              std::function<void(int index)> on_select);
    void Hide();
    bool IsVisible() const;
    int Count() const { return static_cast<int>(m_rows.size()); }
    int SelectedIndex() const { return m_selectedIndex; }
    void MoveSelection(int delta);
    void SetAccentRgb(uint32_t rgb);

private:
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

    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);
    int HitTestRow(float py) const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 400;
    int m_height = 120;
    int m_rowHeight = 42;
    int m_padY = 6;
    int m_selectedIndex = -1;
    int m_hoverIndex = -1;
    bool m_trackingMouse = false;
    std::vector<AutocompletePopupRow> m_rows;
    std::function<void(int)> m_onSelect;

    CachedBuffer m_buffer;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_subFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeFmt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
};

struct TabHoverCardData {
    std::wstring title;
    std::wstring host;
    std::wstring status_label;
    uint32_t status_rgb = 0x38BDF8u;
    bool is_private = false;
    bool is_protected = false;
};

class TabHoverCardPopup {
public:
    TabHoverCardPopup() = default;
    ~TabHoverCardPopup();

    void Show(HINSTANCE hInst, HWND owner, int anchor_left_x, int anchor_top_y,
              float dpi_scale, uint32_t accent_rgb, const TabHoverCardData& data);
    void Hide();
    bool IsVisible() const;

private:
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

    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 276;
    int m_height = 84;
    TabHoverCardData m_data;

    CachedBuffer m_buffer;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_hostFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_pillFmt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
};


class ToastPopup {
public:
    ToastPopup() = default;
    ~ToastPopup();

    void Show(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
              const std::wstring& message, int bottom_offset_px = 18);
    void Hide();
    bool IsVisible() const;

private:
    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 280;
    int m_height = 40;
    std::wstring m_message;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_textFmt;
};



struct DarkContextMenuItem {
    int id = 0;
    std::wstring label;
    std::wstring shortcut;
    bool is_separator = false;
    bool is_checked = false;
    bool is_danger = false;
    bool is_header = false;
};

class DarkContextMenuPopup {
public:
    DarkContextMenuPopup() = default;
    ~DarkContextMenuPopup();

    void Show(HINSTANCE hInst, HWND owner, int screen_x, int screen_y,
              bool align_right, float dpi_scale, uint32_t accent_rgb,
              std::vector<DarkContextMenuItem> items,
              std::function<void(int cmd_id)> on_select);
    void Hide();
    bool IsVisible() const;

private:
    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);
    int HitRow(float y) const;
    void StepSelection(int delta);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    struct RowLayout {
        int item_index = -1;
        float top = 0.0f;
        float bottom = 0.0f;
    };

    struct OffscreenBuf {
        HDC dc = nullptr;
        HBITMAP bmp = nullptr;
        HGDIOBJ old_bmp = nullptr;
        int w = 0;
        int h = 0;
        bool Ensure(HDC ref_dc, int nw, int nh);
        void Release();
        ~OffscreenBuf() { Release(); }
    };
    OffscreenBuf m_buf;
    HWND m_hwnd = nullptr;
    PopupFadeAnimator m_fade;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 210;
    int m_height = 100;
    int m_hoverRow = -1;
    bool m_tracking = false;
    std::vector<DarkContextMenuItem> m_items;
    std::vector<RowLayout> m_rows;
    std::function<void(int)> m_onSelect;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_labelFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_scFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_hdrFmt;
};


struct QuickSwitcherRow {
    std::wstring title;
    std::wstring subtitle;
    std::wstring badge;
    int payload_id = 0;
    int kind = 0; // 0=tab, 1=closed, 2=bookmark, 3=command
};

class QuickSwitcherPopup {
public:
    QuickSwitcherPopup() = default;
    ~QuickSwitcherPopup();

    void Show(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
              std::function<std::vector<QuickSwitcherRow>(const std::wstring& query)> on_query,
              std::function<void(const QuickSwitcherRow& row)> on_select);
    void Hide();
    bool IsVisible() const;

private:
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

    bool EnsureD2D();
    void ReleaseD2D();
    void RefreshRows();
    void Paint(HDC paint_dc);
    int HitRow(float y) const;
    void MoveSelection(int delta);
    void AcceptSelected();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    HWND m_edit = nullptr;
    PopupFadeAnimator m_fade;
    WNDPROC m_origEditProc = nullptr;
    HFONT m_editFont = nullptr;
    HBRUSH m_editBg = nullptr;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 500;
    int m_height = 360;
    int m_selected = 0;
    int m_hover = -1;
    bool m_tracking = false;
    std::vector<QuickSwitcherRow> m_rows;
    std::function<std::vector<QuickSwitcherRow>(const std::wstring&)> m_onQuery;
    std::function<void(const QuickSwitcherRow&)> m_onSelect;

    CachedBuffer m_buf;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_subFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeFmt;
};

} // namespace browsebai
