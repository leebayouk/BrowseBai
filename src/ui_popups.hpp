#pragma once

#include "core_logic.hpp"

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


class QuickNotesPopup {
public:
    QuickNotesPopup() = default;
    ~QuickNotesPopup();

    void Toggle(HINSTANCE hInst, HWND owner, float dpi_scale,
                const std::wstring& initial_text,
                std::function<void(const std::wstring&)> on_change);
    void Hide();
    bool IsVisible() const;

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    HWND m_edit = nullptr;
    HWND m_btnCopy = nullptr;
    HWND m_btnClear = nullptr;
    HWND m_lblCount = nullptr;
    HFONT m_font = nullptr;
    HFONT m_uiFont = nullptr;
    HBRUSH m_bgBrush = nullptr;
    HBRUSH m_barBrush = nullptr;
    float m_scale = 1.0f;
    bool m_suppressChange = false;
    std::function<void(const std::wstring&)> m_onChange;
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


class FindBarPopup {
public:
    FindBarPopup() = default;
    ~FindBarPopup();

    void Show(HINSTANCE hInst, HWND owner, int anchor_right_x, int anchor_top_y,
              float dpi_scale, uint32_t accent_rgb,
              std::function<void(const std::wstring& query, bool forward)> on_find,
              std::function<void()> on_close);
    void Reposition(int anchor_right_x, int anchor_top_y, float dpi_scale);
    void SetMatchCounts(int current, int total);
    void Hide();
    bool IsVisible() const;

private:
    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);
    void TriggerFind(bool forward);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    HWND m_edit = nullptr;
    WNDPROC m_origEditProc = nullptr;
    HFONT m_font = nullptr;
    HBRUSH m_editBrush = nullptr;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    int m_width = 336;
    int m_height = 40;
    int m_current = 0;
    int m_total = 0;
    int m_hoverBtn = -1;
    bool m_tracking = false;

    std::function<void(const std::wstring&, bool)> m_onFind;
    std::function<void()> m_onClose;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeFmt;
};

} // namespace browsebai
