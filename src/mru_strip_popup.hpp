#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>
#include "popup_fade.hpp"
#include "dib_buffer.hpp"
#include "chrome_layout.hpp"

namespace browsebai {

struct MruTabEntry {
    int tab_index = 0;
    std::wstring title;
    std::wstring host;
    bool is_private = false;
    bool is_suspended = false;
};

class MruStripPopup {
public:
    MruStripPopup() = default;
    ~MruStripPopup();

    void ShowOrStep(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
                    std::vector<MruTabEntry> entries, bool reverse);
    void Step(bool reverse);
    int CommitAndHide();
    void Hide();
    void SetChromeTheme(std::string_view theme_id);
    void TrimResources() { ReleaseD2D(); }
    bool IsVisible() const;

private:
    bool EnsureD2D();
    void ReleaseD2D();
    void Paint(HDC paint_dc);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    PopupFadeAnimator m_fade;
    float m_scale = 1.0f;
    uint32_t m_accentRgb = 0x38BDF8u;
    ThemeTokens m_theme = kThemeTokens;
    int m_width = 460;
    int m_height = 240;
    int m_selected = 0;
    std::vector<MruTabEntry> m_entries;

    DibBackBuffer m_buf;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_hdrFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_subFmt;
};

} // namespace browsebai
