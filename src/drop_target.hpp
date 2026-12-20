#pragma once

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "config.hpp"
#include "core_logic.hpp"

namespace browsebai {

class BrowserDropTarget final : public IDropTarget {
public:
    struct Callbacks {
        std::function<void(POINT screen_pt, bool has_url_or_file)> on_drag_over;
        std::function<void()> on_drag_leave;
        std::function<void(const std::wstring& url, POINT screen_pt)> on_drop_url;
        std::function<void(const std::vector<std::wstring>& paths, POINT screen_pt)> on_drop_files;
    };

    explicit BrowserDropTarget(Callbacks cb) : m_cb(std::move(cb)) {
        m_cfUrlW = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"UniformResourceLocatorW"));
        m_cfUrlA = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"UniformResourceLocator"));
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppvObject = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG next = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(next);
    }

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD, POINTL pt, DWORD* pdwEffect) override {
        m_canAccept = HasSupportedPayload(pDataObj);
        if (pdwEffect) *pdwEffect = m_canAccept ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (m_cb.on_drag_over) m_cb.on_drag_over(POINT{pt.x, pt.y}, m_canAccept);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* pdwEffect) override {
        if (pdwEffect) *pdwEffect = m_canAccept ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (m_cb.on_drag_over) m_cb.on_drag_over(POINT{pt.x, pt.y}, m_canAccept);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        m_canAccept = false;
        if (m_cb.on_drag_leave) m_cb.on_drag_leave();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD, POINTL pt, DWORD* pdwEffect) override {
        const POINT spt{pt.x, pt.y};
        m_canAccept = false;
        if (m_cb.on_drag_leave) m_cb.on_drag_leave();

        bool handled = false;
        if (pDataObj) {
            std::wstring url = ExtractUrl(pDataObj);
            if (!url.empty()) {
                if (m_cb.on_drop_url) m_cb.on_drop_url(url, spt);
                handled = true;
            } else {
                auto files = ExtractFiles(pDataObj);
                if (!files.empty()) {
                    if (m_cb.on_drop_files) m_cb.on_drop_files(files, spt);
                    handled = true;
                }
            }
        }
        if (pdwEffect) *pdwEffect = handled ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }

private:
    bool HasSupportedPayload(IDataObject* obj) const {
        if (!obj) return false;
        auto check_fmt = [&](CLIPFORMAT cf) {
            if (cf == 0) return false;
            FORMATETC fe{cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            return obj->QueryGetData(&fe) == S_OK;
        };
        return check_fmt(m_cfUrlW) || check_fmt(m_cfUrlA) || check_fmt(CF_UNICODETEXT) || check_fmt(CF_HDROP);
    }

    std::wstring ReadWideHGlobal(IDataObject* obj, CLIPFORMAT cf) const {
        if (!obj || cf == 0) return {};
        FORMATETC fe{cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (FAILED(obj->GetData(&fe, &stg)) || !stg.hGlobal) return {};
        std::wstring out;
        if (const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(stg.hGlobal))) {
            const size_t max_chars = GlobalSize(stg.hGlobal) / sizeof(wchar_t);
            size_t len = 0;
            while (len < max_chars && ptr[len] != L'\0') ++len;
            out.assign(ptr, len);
            GlobalUnlock(stg.hGlobal);
        }
        ReleaseStgMedium(&stg);
        return out;
    }

    std::string ReadAnsiHGlobal(IDataObject* obj, CLIPFORMAT cf) const {
        if (!obj || cf == 0) return {};
        FORMATETC fe{cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (FAILED(obj->GetData(&fe, &stg)) || !stg.hGlobal) return {};
        std::string out;
        if (const char* ptr = static_cast<const char*>(GlobalLock(stg.hGlobal))) {
            const size_t max_chars = GlobalSize(stg.hGlobal);
            size_t len = 0;
            while (len < max_chars && ptr[len] != '\0') ++len;
            out.assign(ptr, len);
            GlobalUnlock(stg.hGlobal);
        }
        ReleaseStgMedium(&stg);
        return out;
    }

    std::wstring ExtractUrl(IDataObject* obj) const {
        if (const std::wstring w = ReadWideHGlobal(obj, m_cfUrlW); !w.empty()) {
            const std::string clean = ExtractDroppedWebUrl(WideToUtf8(w));
            if (!clean.empty()) return Utf8ToWide(clean);
        }
        if (const std::string a = ReadAnsiHGlobal(obj, m_cfUrlA); !a.empty()) {
            const std::string clean = ExtractDroppedWebUrl(a);
            if (!clean.empty()) return Utf8ToWide(clean);
        }
        if (const std::wstring t = ReadWideHGlobal(obj, CF_UNICODETEXT); !t.empty()) {
            const std::string clean = ExtractDroppedWebUrl(WideToUtf8(t));
            if (!clean.empty()) return Utf8ToWide(clean);
        }
        return {};
    }

    std::vector<std::wstring> ExtractFiles(IDataObject* obj) const {
        std::vector<std::wstring> out;
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (FAILED(obj->GetData(&fe, &stg)) || !stg.hGlobal) return out;
        HDROP hDrop = static_cast<HDROP>(stg.hGlobal);
        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        for (UINT i = 0; i < count && out.size() < 8; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring path(len, L'\0');
            DragQueryFileW(hDrop, i, path.data(), len + 1);
            out.push_back(std::move(path));
        }
        ReleaseStgMedium(&stg);
        return out;
    }

    std::atomic<LONG> m_refCount{1};
    Callbacks m_cb;
    CLIPFORMAT m_cfUrlW = 0;
    CLIPFORMAT m_cfUrlA = 0;
    bool m_canAccept = false;
};

} // namespace browsebai
