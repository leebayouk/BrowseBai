#include "browser_window.hpp"
#include <ole2.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>

using Microsoft::WRL::ComPtr;

namespace browsebai {

constexpr wchar_t kAppUserModelId[] = L"leebayouk.BrowseBai";

void ApplyWindowTaskbarIdentity(HWND hwnd) {
    if (!hwnd) return;
    ComPtr<IPropertyStore> pps;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&pps))) || !pps) return;

    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    const std::wstring exe_path = (len > 0 && len < MAX_PATH) ? std::wstring(exe_buf, len) : std::wstring{};

    auto set_str_prop = [&](const PROPERTYKEY& key, const std::wstring& val) {
        PROPVARIANT pv;
        if (SUCCEEDED(InitPropVariantFromString(val.c_str(), &pv))) {
            pps->SetValue(key, pv);
            PropVariantClear(&pv);
        }
    };
    set_str_prop(PKEY_AppUserModel_ID, kAppUserModelId);
    set_str_prop(PKEY_AppUserModel_RelaunchDisplayNameResource, L"BrowseBai");
    if (!exe_path.empty()) {
        set_str_prop(PKEY_AppUserModel_RelaunchCommand, L"\"" + exe_path + L"\"");
        set_str_prop(PKEY_AppUserModel_RelaunchIconResource, exe_path + L",0");
    }
    pps->Commit();
}

void ClearWindowTaskbarIdentity(HWND hwnd) {
    if (!hwnd) return;
    ComPtr<IPropertyStore> pps;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&pps))) || !pps) return;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    pps->SetValue(PKEY_AppUserModel_ID, pv);
    pps->SetValue(PKEY_AppUserModel_RelaunchCommand, pv);
    pps->SetValue(PKEY_AppUserModel_RelaunchDisplayNameResource, pv);
    pps->SetValue(PKEY_AppUserModel_RelaunchIconResource, pv);
    pps->Commit();
}

void RegisterTaskbarJumpList() {
    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    const std::wstring exe_path(exe_buf, len);

    ComPtr<ICustomDestinationList> pcdl;
    if (FAILED(CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pcdl))) || !pcdl) return;
    pcdl->SetAppID(kAppUserModelId);

    UINT max_slots = 0;
    ComPtr<IObjectArray> removed;
    if (FAILED(pcdl->BeginList(&max_slots, IID_PPV_ARGS(&removed)))) return;

    ComPtr<IObjectCollection> tasks;
    if (FAILED(CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tasks))) || !tasks) {
        pcdl->AbortList();
        return;
    }

    auto add_task = [&](const wchar_t* title, const wchar_t* args, int icon_res_id) {
        ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link) return;
        link->SetPath(exe_path.c_str());
        link->SetArguments(args);
        link->SetIconLocation(exe_path.c_str(), -icon_res_id);
        ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(link.As(&ps)) && ps) {
            PROPVARIANT pv;
            if (SUCCEEDED(InitPropVariantFromString(title, &pv))) {
                ps->SetValue(PKEY_Title, pv);
                PropVariantClear(&pv);
            }
            ps->Commit();
        }
        tasks->AddObject(link.Get());
    };

    add_task(L"New tab", L"--new-tab", 102);
    add_task(L"New private tab", L"--new-private-tab", 103);
    add_task(L"BrowseBai Task Manager", L"--tasks", 104);
    add_task(L"Settings", L"--settings", 105);

    ComPtr<IObjectArray> tasks_arr;
    if (SUCCEEDED(tasks.As(&tasks_arr)) && tasks_arr) {
        if (SUCCEEDED(pcdl->AddUserTasks(tasks_arr.Get()))) {
            pcdl->CommitList();
            return;
        }
    }
    pcdl->AbortList();
}

void SyncPinnedTaskbarShortcuts() {
    wchar_t* appdata = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata)) || !appdata) return;
    std::filesystem::path pinned_dir = std::filesystem::path(appdata) / L"Microsoft" / L"Internet Explorer" / L"Quick Launch" / L"User Pinned" / L"TaskBar";
    CoTaskMemFree(appdata);

    std::error_code ec;
    if (!std::filesystem::exists(pinned_dir, ec)) return;

    wchar_t exe_buf[MAX_PATH]{};
    const DWORD exe_len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (exe_len == 0 || exe_len >= MAX_PATH) return;
    const std::wstring my_exe(exe_buf, exe_len);

    for (const auto& entry : std::filesystem::directory_iterator(pinned_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::wstring ext = entry.path().extension().wstring();
        for (auto& ch : ext) ch = static_cast<wchar_t>(towlower(ch));
        if (ext != L".lnk") continue;

        ComPtr<IShellLinkW> sl;
        ComPtr<IPersistFile> pf;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))) || !sl) continue;
        if (FAILED(sl.As(&pf)) || !pf) continue;
        if (FAILED(pf->Load(entry.path().c_str(), STGM_READWRITE))) continue;

        wchar_t target[MAX_PATH]{};
        if (FAILED(sl->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) continue;
        if (_wcsicmp(target, my_exe.c_str()) != 0) continue;

        ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(sl.As(&ps)) && ps) {
            PROPVARIANT cur;
            PropVariantInit(&cur);
            bool already_matches = false;
            if (SUCCEEDED(ps->GetValue(PKEY_AppUserModel_ID, &cur))) {
                if (cur.vt == VT_LPWSTR && cur.pwszVal && wcscmp(cur.pwszVal, kAppUserModelId) == 0) {
                    already_matches = true;
                }
                PropVariantClear(&cur);
            }
            if (!already_matches) {
                PROPVARIANT pv;
                if (SUCCEEDED(InitPropVariantFromString(kAppUserModelId, &pv))) {
                    if (SUCCEEDED(ps->SetValue(PKEY_AppUserModel_ID, pv)) && SUCCEEDED(ps->Commit())) {
                        pf->Save(entry.path().c_str(), TRUE);
                    }
                    PropVariantClear(&pv);
                }
            }
        }
    }
}

HANDLE g_appJob = nullptr;
HANDLE g_singleInstanceMutex = nullptr;

void ReleaseSingleInstanceMutex() {
    if (g_singleInstanceMutex) {
        CloseHandle(g_singleInstanceMutex);
        g_singleInstanceMutex = nullptr;
    }
}

void DisableJobKillOnCloseForUpdate() {
    if (!g_appJob) return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    DWORD ret = 0;
    if (QueryInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info), &ret)) {
        info.BasicLimitInformation.LimitFlags &= ~JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info));
    } else {
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
}

void CleanupOldUpdateFiles() {
    std::error_code ec;
    const auto dir = GetExeDir();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == L".old") {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

int64_t QueryCombinedJobRamBytes() {
    auto read_proc_ws = [](HANDLE hProc) -> int64_t {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (K32GetProcessMemoryInfo(hProc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            return static_cast<int64_t>(pmc.WorkingSetSize);
        }
        return 0;
    };

    if (!g_appJob) {
        return read_proc_ws(GetCurrentProcess());
    }

    uint32_t cap = 64u;
    std::vector<uint8_t> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + sizeof(ULONG_PTR) * cap);
    DWORD ret_len = 0;
    if (!QueryInformationJobObject(g_appJob, JobObjectBasicProcessIdList, buf.data(),
                                   static_cast<DWORD>(buf.size()), &ret_len)) {
        if (GetLastError() == ERROR_MORE_DATA) {
            const auto* partial = reinterpret_cast<const JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
            cap = ComputeJobPidListCapacity(partial->NumberOfAssignedProcesses);
            buf.assign(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + sizeof(ULONG_PTR) * cap, 0);
            if (!QueryInformationJobObject(g_appJob, JobObjectBasicProcessIdList, buf.data(),
                                           static_cast<DWORD>(buf.size()), &ret_len)) {
                return read_proc_ws(GetCurrentProcess());
            }
        } else {
            return read_proc_ws(GetCurrentProcess());
        }
    }
    const auto* list = reinterpret_cast<const JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
    int64_t total = 0;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        const DWORD pid = static_cast<DWORD>(list->ProcessIdList[i]);
        if (pid == GetCurrentProcessId()) {
            total += read_proc_ws(GetCurrentProcess());
            continue;
        }
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (hp) {
            total += read_proc_ws(hp);
            CloseHandle(hp);
        }
    }
    return total > 0 ? total : read_proc_ws(GetCurrentProcess());
}


namespace {

std::unique_ptr<AppConfig> g_sharedConfig;
std::vector<std::unique_ptr<BrowserWindow>> g_windows;
std::vector<std::unique_ptr<BrowserWindow>> g_retiredWindows;

BrowserWindow* FindBrowserWindowByHwnd(HWND hwnd) {
    if (!hwnd) return nullptr;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    for (auto& w : g_windows) {
        if (w && (w->Hwnd() == hwnd || w->Hwnd() == root)) return w.get();
    }
    return nullptr;
}

} // namespace

BrowserWindow* OpenInProcessWindow(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
                                   bool initial_private, std::unique_ptr<BrowserTab> adopted_tab,
                                   const POINT* spawn_screen_pt, const std::string& profile_name) {
    if (!g_sharedConfig) {
        g_sharedConfig = std::make_unique<AppConfig>(LoadConfig());
    }
    auto win = std::make_unique<BrowserWindow>(*g_sharedConfig);
    if (!win->Create(hInst, startup_url, skip_auto_update, initial_private, std::move(adopted_tab), spawn_screen_pt, profile_name)) {
        return nullptr;
    }
    BrowserWindow* raw = win.get();
    g_windows.push_back(std::move(win));
    return raw;
}

void CloseAllWindowsForUpdate() {
    std::vector<HWND> hwnds;
    hwnds.reserve(g_windows.size());
    for (const auto& w : g_windows) {
        if (w && w->Hwnd()) hwnds.push_back(w->Hwnd());
    }
    for (HWND hw : hwnds) {
        if (IsWindow(hw)) DestroyWindow(hw);
    }
}

void RetireBrowserWindow(BrowserWindow* win) {
    for (auto it = g_windows.begin(); it != g_windows.end(); ++it) {
        if (it->get() == win) {
            g_retiredWindows.push_back(std::move(*it));
            g_windows.erase(it);
            break;
        }
    }
    if (g_windows.empty()) {
        PostQuitMessage(0);
    }
}

size_t GetOpenWindowCount() {
    return std::max<size_t>(1, g_windows.size());
}


BrowserWindow* FindTabDropTargetWindow(const BrowserWindow* source, POINT screen_pt) {
    for (auto& w : g_windows) {
        if (!w || w.get() == source) continue;
        if (source && w->ProfileName() != source->ProfileName()) continue;
        HWND hw = w->Hwnd();
        if (!hw || !IsWindowVisible(hw) || IsIconic(hw)) continue;
        RECT rc{};
        if (!GetWindowRect(hw, &rc)) continue;
        if (IsPointInWindowTabDropZone(screen_pt.x, screen_pt.y,
                                       rc.left, rc.top, rc.right, rc.bottom,
                                       w->IsVerticalTabsEnabled(), w->TabDropStripExtentPx())) {
            return w.get();
        }
    }
    return nullptr;
}

std::vector<OpenWindowTabRef> CollectAllOpenWindowTabs(HWND exclude_hwnd) {
    std::vector<OpenWindowTabRef> out;
    for (const auto& w : g_windows) {
        if (!w || !w->Hwnd() || w->Hwnd() == exclude_hwnd || !w->Tabs()) continue;
        const auto& tabs = w->Tabs()->Tabs();
        const int ai = w->Tabs()->ActiveIndex();
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            const auto& t = tabs[static_cast<size_t>(i)];
            if (!t) continue;
            out.push_back({w->Hwnd(), i, w->ProfileName(), t->title, t->url,
                           i == ai, t->is_playing_audio, t->is_muted, t->is_suspended, t->is_discarded});
        }
    }
    return out;
}

bool FocusWindowAndTab(HWND target_hwnd, int tab_index) {
    if (!target_hwnd) return false;
    for (auto& w : g_windows) {
        if (w && w->Hwnd() == target_hwnd) {
            w->FocusTabByIndex(tab_index);
            return true;
        }
    }
    return false;
}

bool FocusProfileWindow(const std::string& profile_name) {
    const std::string target = ToLowerAscii(NormalizeProfileName(profile_name));
    for (auto& w : g_windows) {
        if (!w || !w->Hwnd()) continue;
        if (ToLowerAscii(w->ProfileName()) == target) {
            HWND hw = w->Hwnd();
            if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
            SetForegroundWindow(hw);
            return true;
        }
    }
    return false;
}

bool AllOtherWindowsClosed(const BrowserWindow* self) {
    size_t others = 0;
    for (const auto& w : g_windows) {
        if (w && w.get() != self) ++others;
    }
    return others == 0;
}

int RunAppMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (BrowserWindow* target = FindBrowserWindowByHwnd(msg.hwnd)) {
                if (target->HandleAccelerator(static_cast<UINT>(msg.wParam), ctrl, shift)) {
                    continue;
                }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (!g_retiredWindows.empty()) {
            g_retiredWindows.clear();
        }
    }
    g_retiredWindows.clear();
    g_windows.clear();
    g_sharedConfig.reset();
    return static_cast<int>(msg.wParam);
}

} // namespace browsebai

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmd_line, int) {
    SetCurrentProcessExplicitAppUserModelID(L"leebayouk.BrowseBai");

    bool force_new_window = false;
    bool initial_private = false;
    bool skip_auto_update = false;
    uint32_t updated_from_pid = 0;
    std::wstring startup_url;
    if (cmd_line && cmd_line[0]) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            for (int i = 1; i < argc; ++i) {
                std::wstring arg(argv[i]);
                const std::string jl_cmd = browsebai::ParseJumpListCommandArg(browsebai::WideToUtf8(arg));
                if (arg == L"--new-window") {
                    force_new_window = true;
                } else if (arg == L"--skip-auto-update") {
                    skip_auto_update = true;
                } else if (arg.starts_with(L"--updated-from-pid=")) {
                    updated_from_pid = browsebai::ParseUpdatedFromPidArg(browsebai::WideToUtf8(arg));
                } else if (jl_cmd == "new_tab") {
                    startup_url = browsebai::kNewTabUrlW;
                } else if (jl_cmd == "new_private_tab") {
                    initial_private = true;
                } else if (jl_cmd == "tasks") {
                    startup_url = browsebai::kTasksUrlW;
                } else if (jl_cmd == "settings") {
                    startup_url = browsebai::kSettingsUrlW;
                } else if (startup_url.empty() && !arg.starts_with(L"--")) {
                    const std::string norm = browsebai::NormalizeShellLaunchTarget(browsebai::WideToUtf8(arg));
                    startup_url = norm.empty() ? arg : browsebai::Utf8ToWide(norm);
                }
            }
            LocalFree(argv);
        }
    }

    // If relaunched right after an in-process self-update, wait for the old instance to finish exiting
    if (updated_from_pid != 0 && updated_from_pid != GetCurrentProcessId()) {
        HANDLE hOld = OpenProcess(SYNCHRONIZE, FALSE, updated_from_pid);
        if (hOld) {
            WaitForSingleObject(hOld, 15000);
            CloseHandle(hOld);
        }
    }

    // Single-instance handoff (even --new-window opens an in-process window sharing the WebView2 engine)
    {
        HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\BrowseBaiSingleInstanceMutex");
        if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"BrowseBaiMainWindow", nullptr);
            for (int attempt = 0; !existing && attempt < 25; ++attempt) {
                Sleep(40);
                existing = FindWindowW(L"BrowseBaiMainWindow", nullptr);
            }
            if (existing) {
                DWORD existing_pid = 0;
                GetWindowThreadProcessId(existing, &existing_pid);
                if (existing_pid != 0) {
                    AllowSetForegroundWindow(existing_pid);
                }
                if (force_new_window) {
                    COPYDATASTRUCT cds{};
                    cds.dwData = browsebai::kCopyDataNewWindowMagic;
                    cds.cbData = startup_url.empty() ? 0u : static_cast<DWORD>((startup_url.size() + 1) * sizeof(wchar_t));
                    cds.lpData = startup_url.empty() ? nullptr : const_cast<wchar_t*>(startup_url.c_str());
                    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 1500, nullptr);
                } else if (initial_private) {
                    COPYDATASTRUCT cds{};
                    cds.dwData = browsebai::kCopyDataPrivateTabMagic;
                    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 1500, nullptr);
                } else if (!startup_url.empty()) {
                    COPYDATASTRUCT cds{};
                    cds.dwData = browsebai::kCopyDataUrlMagic;
                    cds.cbData = static_cast<DWORD>((startup_url.size() + 1) * sizeof(wchar_t));
                    cds.lpData = const_cast<wchar_t*>(startup_url.c_str());
                    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 1500, nullptr);
                } else {
                    if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
                    SetForegroundWindow(existing);
                }
                CloseHandle(hMutex);
                return 0;
            }
        }
        browsebai::g_singleInstanceMutex = hMutex;
    }

    // Bind BrowseBai and all child WebView2 processes to a Job Object (with breakaway for updater & Ctrl+N)
    HANDLE hJob = CreateJobObjectW(nullptr, nullptr);
    bool assigned_to_job = false;
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        if (SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &info, sizeof(info)) &&
            AssignProcessToJobObject(hJob, GetCurrentProcess())) {
            browsebai::g_appJob = hJob;
            assigned_to_job = true;
        } else {
            CloseHandle(hJob);
            hJob = nullptr;
        }
    }

    const bool ole_ok = SUCCEEDED(OleInitialize(nullptr));
    int code = 0;
    if (browsebai::OpenInProcessWindow(hInst, startup_url, skip_auto_update, initial_private)) {
        browsebai::GlobalBgWorker().Enqueue([]() { browsebai::CleanupOldUpdateFiles(); });
        if (ole_ok) {
            browsebai::SyncPinnedTaskbarShortcuts();
            browsebai::RegisterTaskbarJumpList();
        }
        code = browsebai::RunAppMessageLoop();
    }
    browsebai::ShutdownGlobalWorkers();
    browsebai::TabManager::ReleaseSharedEnvironment();
    browsebai::ReleaseSharedD2DFactories();
    if (ole_ok) OleUninitialize();
    browsebai::ReleaseSingleInstanceMutex();
    browsebai::g_appJob = nullptr;
    // Keep assigned KILL_ON_JOB_CLOSE handle open so the kernel closes it after CRT teardown
    // instead of self-terminating the host process before atexit/static destructors run.
    if (hJob && !assigned_to_job) CloseHandle(hJob);
    return code;
}
