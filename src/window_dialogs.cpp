#include "window_dialogs.hpp"
#include "core_logic.hpp"
#include "config.hpp"
#include <shellapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace browsebai {

DefaultBrowserStatus QueryDefaultBrowserStatus() {
    DefaultBrowserStatus st{};
    auto read_hkcu_str = [](const wchar_t* subkey, const wchar_t* val_name) -> std::wstring {
        wchar_t buf[512]{};
        DWORD cb = sizeof(buf);
        DWORD type = 0;
        if (RegGetValueW(HKEY_CURRENT_USER, subkey, val_name, RRF_RT_REG_SZ, &type, buf, &cb) == ERROR_SUCCESS) {
            return std::wstring(buf);
        }
        return {};
    };

    const std::wstring reg_app = read_hkcu_str(L"Software\\RegisteredApplications", L"BrowseBai");
    st.registered = !reg_app.empty();

    const std::wstring https_prog = read_hkcu_str(
        L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice", L"ProgId");
    const std::wstring http_prog = read_hkcu_str(
        L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\http\\UserChoice", L"ProgId");
    st.is_default_https = IsBrowseBaiDefaultProgId(WideToUtf8(https_prog));
    st.is_default_http = IsBrowseBaiDefaultProgId(WideToUtf8(http_prog));
    return st;
}

bool RegisterDefaultBrowserUser(bool open_settings) {
    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    const std::wstring exe(exe_buf);
    const std::wstring open_cmd = L"\"" + exe + L"\" \"%1\"";
    const std::wstring launch_cmd = L"\"" + exe + L"\"";
    const std::wstring icon_val = exe + L",0";

    bool all_ok = true;
    auto set_reg_str = [&all_ok](const wchar_t* subkey, const wchar_t* val_name, const std::wstring& val) {
        HKEY hk = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            const LONG rc = RegSetValueExW(hk, val_name, 0, REG_SZ,
                                           reinterpret_cast<const BYTE*>(val.c_str()),
                                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
            if (rc != ERROR_SUCCESS) all_ok = false;
            RegCloseKey(hk);
        } else {
            all_ok = false;
        }
    };

    // URL ProgID (http / https)
    set_reg_str(L"Software\\Classes\\BrowseBaiURL", nullptr, L"BrowseBai URL");
    set_reg_str(L"Software\\Classes\\BrowseBaiURL", L"URL Protocol", L"");
    set_reg_str(L"Software\\Classes\\BrowseBaiURL\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Classes\\BrowseBaiURL\\shell\\open\\command", nullptr, open_cmd);

    // HTML / Web Document ProgID
    set_reg_str(L"Software\\Classes\\BrowseBaiHTML", nullptr, L"BrowseBai HTML Document");
    set_reg_str(L"Software\\Classes\\BrowseBaiHTML\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Classes\\BrowseBaiHTML\\shell\\open\\command", nullptr, open_cmd);

    // PDF Document ProgID
    set_reg_str(L"Software\\Classes\\BrowseBaiPDF", nullptr, L"BrowseBai PDF Document");
    set_reg_str(L"Software\\Classes\\BrowseBaiPDF\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Classes\\BrowseBaiPDF\\shell\\open\\command", nullptr, open_cmd);

    // StartMenuInternet & Capabilities
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai", nullptr, L"BrowseBai");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\shell\\open\\command", nullptr, launch_cmd);
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities", L"ApplicationName", L"BrowseBai");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities", L"ApplicationDescription",
                L"Ultra-light native C++20 Windows browser built with Direct3D 11 and WebView2.");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities", L"ApplicationIcon", icon_val);
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\URLAssociations", L"http", L"BrowseBaiURL");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\URLAssociations", L"https", L"BrowseBaiURL");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".htm", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".html", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".shtml", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".xhtml", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".svg", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".webp", L"BrowseBaiHTML");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\FileAssociations", L".pdf", L"BrowseBaiPDF");

    set_reg_str(L"Software\\RegisteredApplications", L"BrowseBai",
                L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities");

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);

    if (open_settings) {
        const HINSTANCE h = ShellExecuteW(
            nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=BrowseBai", nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(h) <= 32) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    return all_ok;
}

bool UnregisterDefaultBrowserUser() {
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\BrowseBaiURL");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\BrowseBaiHTML");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\BrowseBaiPDF");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Clients\\StartMenuInternet\\BrowseBai");
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
        RegDeleteValueW(hk, L"BrowseBai");
        RegCloseKey(hk);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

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


std::filesystem::path BrowseSaveHtml(HWND owner, const wchar_t* title, const wchar_t* default_name) {
    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    dlg->SetTitle(title);
    dlg->SetFileName(default_name);
    dlg->SetDefaultExtension(L"html");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"HTML Document (*.html)", L"*.html;*.htm"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseSaveBackup(HWND owner) {
    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Export BrowseBai Settings Backup");
    dlg->SetFileName(L"BrowseBai-Backup.bbbackup");
    dlg->SetDefaultExtension(L"bbbackup");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"BrowseBai Backup (*.bbbackup;*.ini)", L"*.bbbackup;*.ini"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenBackup(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Import BrowseBai Settings Backup");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"BrowseBai Backup (*.bbbackup;*.ini)", L"*.bbbackup;*.ini"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenHtml(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dlg->SetTitle(L"Import Bookmarks HTML (Chrome / Edge / Brave / BrowseBai)");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"HTML Bookmarks (*.html;*.htm)", L"*.html;*.htm"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenImage(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dlg->SetTitle(L"Select Start Page Wallpaper Image");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"Images (*.png;*.jpg;*.jpeg;*.webp;*.bmp)", L"*.png;*.jpg;*.jpeg;*.webp;*.bmp"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseSelectFolder(HWND owner, const wchar_t* title) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(title ? title : L"Select Folder");
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}


void SetHostEcoQoS(bool enable) {
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    const ULONG mask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    pts.ControlMask = mask;
    pts.StateMask = enable ? mask : 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pts, sizeof(pts));

    MEMORY_PRIORITY_INFORMATION mpi{};
    mpi.MemoryPriority = enable ? MEMORY_PRIORITY_VERY_LOW : MEMORY_PRIORITY_NORMAL;
    SetProcessInformation(GetCurrentProcess(), ProcessMemoryPriority, &mpi, sizeof(mpi));
}

void TrimHostWorkingSet() {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

void CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty() || !OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            std::memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}


std::filesystem::path BrowseSaveFile(HWND owner, const wchar_t* title, const wchar_t* default_name,
                                     const wchar_t* filter_label, const wchar_t* filter_spec, const wchar_t* def_ext) {
    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    dlg->SetTitle(title);
    dlg->SetFileName(default_name);
    dlg->SetDefaultExtension(def_ext);
    const COMDLG_FILTERSPEC filters[] = {
        {filter_label, filter_spec},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, filters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

bool CopyPngBytesToClipboard(HWND owner, const std::vector<uint8_t>& png_bytes) {
    if (png_bytes.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(png_bytes.data()), static_cast<DWORD>(png_bytes.size())))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 8192 || h > 8192) return false;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    const size_t stride = static_cast<size_t>(w) * 4u;
    const size_t img_bytes = stride * static_cast<size_t>(h);
    std::vector<uint8_t> top_down(img_bytes);
    if (FAILED(conv->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(img_bytes), top_down.data()))) {
        return false;
    }
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + img_bytes);
    if (!hMem) return false;
    uint8_t* ptr = static_cast<uint8_t*>(GlobalLock(hMem));
    if (!ptr) {
        GlobalFree(hMem);
        return false;
    }
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = static_cast<LONG>(w);
    bih.biHeight = static_cast<LONG>(h);
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = static_cast<DWORD>(img_bytes);
    std::memcpy(ptr, &bih, sizeof(bih));
    uint8_t* dst = ptr + sizeof(bih);
    for (UINT row = 0; row < h; ++row) {
        std::memcpy(dst + static_cast<size_t>(h - 1 - row) * stride,
                    top_down.data() + static_cast<size_t>(row) * stride, stride);
    }
    GlobalUnlock(hMem);
    if (!OpenClipboard(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

} // namespace browsebai
