#pragma once

#include <windows.h>

namespace browsebai {

struct DibBackBuffer {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old_bmp = nullptr;
    int w = 0;
    int h = 0;

    DibBackBuffer() = default;
    ~DibBackBuffer() { Release(); }

    DibBackBuffer(const DibBackBuffer&) = delete;
    DibBackBuffer& operator=(const DibBackBuffer&) = delete;

    bool Ensure(HDC ref_dc, int nw, int nh) {
        if (nw <= 0 || nh <= 0) return false;
        if (dc && bmp && w == nw && h == nh) return true;
        Release();
        dc = CreateCompatibleDC(ref_dc);
        if (!dc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = nw;
        bmi.bmiHeader.biHeight = -nh;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) {
            DeleteDC(dc);
            dc = nullptr;
            return false;
        }
        old_bmp = SelectObject(dc, bmp);
        w = nw;
        h = nh;
        return true;
    }

    void Release() {
        if (dc) {
            if (old_bmp) SelectObject(dc, old_bmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = nullptr;
        bmp = nullptr;
        old_bmp = nullptr;
        w = 0;
        h = 0;
    }
};

} // namespace browsebai
