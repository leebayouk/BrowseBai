#pragma once

#include <windows.h>
#include <windowsx.h>
#include <timeapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <atomic>
#include "bg_worker.hpp"
#include "d2d_shared.hpp"
#include "window_dialogs.hpp"
#include "mru_strip_popup.hpp"
#include "app_menu.hpp"
#include "ui_popups.hpp"
#include "ui_sounds.hpp"
#include "runtime_check.hpp"
#include "chrome_renderer.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"
#include "internal_pages.hpp"
#include "tab_manager.hpp"
#include "updater.hpp"
#include "version.hpp"

namespace browsebai {

inline constexpr ULONG_PTR kCopyDataUrlMagic = 0x42425552u;       // "BBUR"
inline constexpr ULONG_PTR kCopyDataNewWindowMagic = 0x42424E57u; // "BBNW"
constexpr UINT_PTR kSuspendTimerId = 1;
constexpr UINT_PTR kLoadAnimTimerId = 2;
constexpr UINT_PTR kTabAnimTimerId = 3;
constexpr UINT_PTR kConfigSaveTimerId = 4;
constexpr UINT_PTR kSuggestTimerId = 5;
constexpr UINT_PTR kAutoRefreshTimerId = 6;
constexpr UINT_PTR kMruCtrlTimerId = 7;
constexpr int kUrlEditId = 2001;
constexpr int kVertFilterEditId = 2004;
constexpr int kQlTitleEditId = 2006;
constexpr int kQlUrlEditId = 2007;
constexpr int kQlSaveBtnId = 2008;
constexpr int kQlCancelBtnId = 2009;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_STORE_RESULT = WM_APP + 12;
constexpr UINT WM_APP_DETECT_RESULT = WM_APP + 13;
constexpr UINT WM_APP_INTERNAL_ACTION = WM_APP + 14;
constexpr UINT WM_APP_UPDATE_PROGRESS = WM_APP + 15;
constexpr UINT WM_APP_EXT_ICONS_READY = WM_APP + 16;
constexpr UINT WM_APP_QL_ICONS_READY = WM_APP + 17;
constexpr UINT WM_APP_SUGGEST_READY = WM_APP + 18;
constexpr UINT WM_APP_FAVICON_READY = WM_APP + 19;
constexpr UINT WM_APP_RUNTIME_RESULT = WM_APP + 20;

struct DecodedTabFaviconPayload {
    int tab_id = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct WebSuggestPayload {
    uint64_t gen = 0;
    std::string query;
    std::vector<std::string> suggestions;
};

struct DecodedQuickLinkIcon {
    std::string host;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct DecodedExtIcon {
    std::wstring id;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct PendingInternalAction {
    std::string action;
    std::string value;
};

struct RuntimeCheckResultPayload {
    RuntimeScanReport report;
    std::wstring notice;
    bool show_toast = false;
    bool open_system_tab = false;
};

void ReleaseSingleInstanceMutex();
void DisableJobKillOnCloseForUpdate();
void CleanupOldUpdateFiles();
int64_t QueryCombinedJobRamBytes();
inline bool IsClickableHit(HitKind k) { return k != HitKind::None; }

class BrowserWindow;
BrowserWindow* OpenInProcessWindow(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
                                   bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                                   const POINT* spawn_screen_pt = nullptr);
void RetireBrowserWindow(BrowserWindow* win);
size_t GetOpenWindowCount();
bool AllOtherWindowsClosed(const BrowserWindow* self);

class BrowserWindow {
public:
    explicit BrowserWindow(AppConfig& shared_config) : m_config(shared_config) {}

    HWND Hwnd() const { return m_hwnd; }

    bool Create(HINSTANCE hInst, const std::wstring& startup_url = L"", bool skip_auto_update = false,
                bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                const POINT* spawn_screen_pt = nullptr) {
        m_skipAutoUpdate = skip_auto_update;
        m_hInst = hInst;

        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&icc);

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

        WNDCLASSEXW hwc{};
        hwc.cbSize = sizeof(hwc);
        hwc.lpfnWndProc = HoverPreviewWndProc;
        hwc.hInstance = hInst;
        hwc.lpszClassName = L"BrowseBaiHoverPreview";
        RegisterClassExW(&hwc);

        WNDCLASSEXW qlwc{};
        qlwc.cbSize = sizeof(qlwc);
        qlwc.lpfnWndProc = QuickLinkAddWndProc;
        qlwc.hInstance = hInst;
        qlwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        qlwc.lpszClassName = L"BrowseBaiQuickLinkAdd";
        RegisterClassExW(&qlwc);

        const int init_x = spawn_screen_pt ? std::max<int>(0, spawn_screen_pt->x - 160) : CW_USEDEFAULT;
        const int init_y = spawn_screen_pt ? std::max<int>(0, spawn_screen_pt->y - 24) : CW_USEDEFAULT;
        m_hwnd = CreateWindowExW(
            0, wc.lpszClassName, L"BrowseBai",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            init_x, init_y, 1280, 820,
            nullptr, nullptr, hInst, this);
        if (!m_hwnd) return false;

        m_dpi = GetDpiForWindow(m_hwnd);
        if (m_dpi == 0) m_dpi = 96;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(m_hwnd, &margins);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        DragAcceptFiles(m_hwnd, TRUE);

        m_renderer.Initialize(m_hwnd, m_dpi);
        UpdateMonitorRefreshHz();
        m_sounds.SetEnabled(m_config.ui_sounds_enabled);
        m_sidebarAnimW = static_cast<float>(m_renderer.LeftChromeWidth(false, m_config.vertical_tabs_enabled, m_config.sidebar_collapsed, m_config.compact_mode));
        ApplyAccentColor();
        CreateChildControls();
        CreateTooltipControl();
        CreateHoverPreviewWindow();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config);
        m_tabs->Initialize(
            [this](bool sync_url) {
                const bool perm_now = (m_tabs->ActivePermissionPrompt() != nullptr);
                const bool aud_now = m_tabs->HasAnyAudibleTab();
                const size_t tab_n = m_tabs->Tabs().size();
                const bool blk_pos = (m_tabs->ActiveTabBlockedCount() > 0);
                const bool zoom_now = ShowZoomPill();
                if (perm_now != m_lastPermBannerVisible ||
                    aud_now != m_lastAudibleVisible || tab_n != m_lastTabCount ||
                    blk_pos != m_lastBlockedBadge || zoom_now != m_lastShowZoomPill) {
                    m_lastPermBannerVisible = perm_now;
                    m_lastAudibleVisible = aud_now;
                    m_lastTabCount = tab_n;
                    m_lastBlockedBadge = blk_pos;
                    m_lastShowZoomPill = zoom_now;
                    LayoutControls();
                    StartTabAnimTimer();
                } else {
                    m_renderer.MarkHitsDirty();
                }
                UpdateLoadingTimer();
                UpdateAutoRefreshTimer();
                if (sync_url) SyncUrlBarFromActiveTab();
                InvalidateAllChrome();
            },
            [this](bool is_fs) {
                SetFullscreenMode(is_fs);
            },
            [this](UINT vk, bool ctrl, bool shift) -> bool {
                return HandleAccelerator(vk, ctrl, shift);
            },
            [this](const std::string& action, const std::string& value) {
                auto* payload = new PendingInternalAction{action, value};
                if (!PostMessageW(m_hwnd, WM_APP_INTERNAL_ACTION, 0, reinterpret_cast<LPARAM>(payload))) {
                    delete payload;
                }
            },
            [this]() -> UiPageSnapshot {
                return BuildSnapshot();
            },
            [this]() {
                RefreshExtensionsAndMaybeDetect(m_config.auto_detect_extensions);
            },
            [this](const std::wstring& status_url) {
                UpdateHoverPreview(status_url);
            },
            [this](int closed_tab_id) {
                m_renderer.PruneTab(closed_tab_id);
                TrimHostWorkingSet();
            },
            [this]() {
                ScheduleConfigSave();
            },
            [this](const std::string& ext_id, ExtensionStoreKind store) {
                StartStoreExtensionInstall(ext_id, store, true);
            },
            startup_url,
            initial_private,
            std::move(adopted_tab),
            [alive = m_alive, hwnd = m_hwnd](int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra) {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* p = new DecodedTabFaviconPayload{tab_id, w, h, std::move(bgra)};
                if (!PostMessageW(hwnd, WM_APP_FAVICON_READY, 0, reinterpret_cast<LPARAM>(p))) {
                    delete p;
                }
            });

        SyncNativeMessagingHostsToEdge();
        RebuildPinnedExtensionBadges();
        RebuildQuickLinkIcons();
        m_updateErrorText = ConsumeLastUpdateErrorLog();
        if (!m_updateErrorText.empty()) {
            m_bannerNotice = L"Previous update failed: " + m_updateErrorText;
        }
        if (!m_skipAutoUpdate) StartUpdateCheckAsync(false);
        StartRuntimeScanAsync(false, false);

        m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
        SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
        ShowWindow(m_hwnd, spawn_screen_pt ? SW_SHOWNORMAL : SW_SHOWMAXIMIZED);
        UpdateWindow(m_hwnd);
        LayoutControls();
        return true;
    }



private:
    bool HasUpdateBanner() const {
        return !m_isFullscreen && (m_updateInProgress || (m_lastUpdate.update_available && !m_updateBannerDismissed));
    }

    bool HasPermissionBanner() const {
        return !m_isFullscreen && m_tabs && (m_tabs->ActivePermissionPrompt() != nullptr);
    }

    static double QueryNowSec() {
        static LARGE_INTEGER s_freq{};
        if (s_freq.QuadPart == 0) QueryPerformanceFrequency(&s_freq);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return (s_freq.QuadPart > 0) ? (static_cast<double>(now.QuadPart) / static_cast<double>(s_freq.QuadPart)) : 0.0;
    }

    void UpdateMonitorRefreshHz() {
        int hz = 60;
        DWM_TIMING_INFO ti{};
        ti.cbSize = sizeof(ti);
        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) &&
            ti.rateCompose.uiDenominator > 0 && ti.rateCompose.uiNumerator > 0) {
            const int dwm_hz = static_cast<int>(std::lround(
                static_cast<double>(ti.rateCompose.uiNumerator) / static_cast<double>(ti.rateCompose.uiDenominator)));
            if (dwm_hz >= 30 && dwm_hz <= 360) hz = dwm_hz;
        }
        m_monitorHz = hz;
    }

    void SyncAnimTimerPrecision() {
        const bool need = !m_isMinimized && (m_tabAnimActive || m_loadTimerActive || m_isDraggingTab || m_isDraggingQuickLink);
        if (need == m_dragTimerPrecisionActive) return;
        if (need) timeBeginPeriod(1);
        else timeEndPeriod(1);
        m_dragTimerPrecisionActive = need;
    }

    void SetDragTimerPrecision(bool enable) {
        if (enable) {
            if (!m_dragTimerPrecisionActive) {
                timeBeginPeriod(1);
                m_dragTimerPrecisionActive = true;
            }
        } else {
            SyncAnimTimerPrecision();
        }
    }

    void StartTabAnimTimer(UINT interval_ms = 0) {
        if (!m_isMinimized && m_hwnd) {
            const bool drag_hi = (interval_ms > 0 && interval_ms <= 10) || m_isDraggingTab || m_isDraggingQuickLink;
            const UINT eff_ms = (interval_ms == 0 || interval_ms == 16)
                ? static_cast<UINT>(ComputeAnimTimerIntervalMs(m_monitorHz, drag_hi))
                : std::max<UINT>(10u, interval_ms);
            if (!m_tabAnimActive || m_tabAnimIntervalMs != eff_ms) {
                if (!m_tabAnimActive) m_lastTabAnimSec = QueryNowSec();
                SetTimer(m_hwnd, kTabAnimTimerId, eff_ms, nullptr);
                m_tabAnimActive = true;
                m_tabAnimIntervalMs = eff_ms;
                SyncAnimTimerPrecision();
            }
        }
    }

    void StartUpdateDownloadAsync() {
        if (m_updateInProgress || !m_lastUpdate.update_available) return;
        m_config.last_update_attempt_tag = m_lastUpdate.latest_tag;
        SaveConfig(m_config);
        m_updateInProgress = true;
        m_updateBannerDismissed = false;
        m_updateErrorText.clear();
        m_hover = {};
        m_updatePercent = 1;
        m_updateAnimPercent = 1.0f;
        m_updateStageText = L"Starting BrowseBai " + Utf8ToWide(m_lastUpdate.latest_tag) + L" update...";
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

        auto info = m_lastUpdate;
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, info]() {
            if (!alive->load(std::memory_order_acquire)) return;
            std::wstring status;
            DownloadAndApplyUpdate(info, status, [alive, hwnd](const UpdateProgressInfo& p) {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* copy = new UpdateProgressInfo(p);
                if (!PostMessageW(hwnd, WM_APP_UPDATE_PROGRESS, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                }
            });
        });
    }

    bool HasExtensionPromptBar() const {
        return !m_isFullscreen && !m_detectedExtensions.empty();
    }

    static std::wstring MakeMonogram(const std::wstring& name) {
        std::wstring out;
        bool take = true;
        for (wchar_t ch : name) {
            if (std::iswalnum(ch)) {
                if (take) {
                    out.push_back(static_cast<wchar_t>(std::towupper(ch)));
                    if (out.size() == 2) break;
                    take = false;
                }
            } else {
                take = true;
            }
        }
        if (out.empty()) out = L"EX";
        return out;
    }

    void StartStoreExtensionInstall(const std::string& url_or_id, ExtensionStoreKind store, bool auto_pin) {
        m_autoPinNextExt = auto_pin;
        m_bannerNotice = L"Installing extension from " +
            std::wstring(store == ExtensionStoreKind::EdgeAddons ? L"Microsoft Edge Add-ons..." : L"Chrome Web Store...");
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, url_or_id, store]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* res = new StoreDownloadResult(DownloadExtensionFromStore(url_or_id, store));
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void RememberSavedExtensionFolder(const std::filesystem::path& folder_path) {
        if (folder_path.empty()) return;
        const auto clean = PrepareCleanExtensionFolder(FindManifestFolder(folder_path));
        if (clean.empty()) return;
        const std::wstring w = clean.wstring();
        const std::string wl = ToLowerAscii(WideToUtf8(w));
        for (const auto& existing : m_config.saved_extension_folders) {
            if (ToLowerAscii(WideToUtf8(existing)) == wl) return;
        }
        m_config.saved_extension_folders.push_back(w);
        ScheduleConfigSave();
        FlushConfigSave();
    }

    void ForgetSavedExtensionFolder(const std::string& ext_id, const std::string& ext_name) {
        const std::string id_l = ToLowerAscii(ext_id);
        const std::string name_l = ToLowerAscii(ext_name);
        bool changed = false;
        std::vector<std::wstring> kept;
        for (const auto& f : m_config.saved_extension_folders) {
            const std::string fl = ToLowerAscii(WideToUtf8(f));
            bool match = (!id_l.empty() && fl.find(id_l) != std::string::npos);
            if (!match && !name_l.empty()) {
                const auto meta = ResolveFolderExtensionMeta(std::filesystem::path(f));
                if (meta.found && ToLowerAscii(WideToUtf8(meta.display_name)) == name_l) {
                    match = true;
                }
            }
            if (match) {
                changed = true;
            } else {
                kept.push_back(f);
            }
        }
        if (changed) {
            m_config.saved_extension_folders = std::move(kept);
            ScheduleConfigSave();
            FlushConfigSave();
        }
    }

    void DeduplicateInstalledExtensions(const std::string& preferred_id = "") {
        if (!m_tabs || m_cachedExtensions.empty() || m_savedExtsRestoring > 0) return;

        // 1. Collect identities with disk manifest "key" status so official Store copies always win over old unpacked copies
        std::unordered_set<std::string> valid_ids;
        std::vector<ExtensionIdentity> identities;
        identities.reserve(m_cachedExtensions.size());
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            valid_ids.insert(eid);
            const auto meta = ResolveExtensionDiskMetadata(e.id, e.name);
            identities.push_back({eid, WideToUtf8(e.name), meta.has_key});
        }

        const auto dup_ids = FindDuplicateExtensionIds(identities, preferred_id);
        std::unordered_set<std::string> dup_set(dup_ids.begin(), dup_ids.end());

        // 2. Prune stale, missing, or duplicate IDs from pinned_extensions and preserve pin on the surviving copy
        std::unordered_set<std::string> pinned_dup_names;
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            if (dup_set.contains(eid) &&
                std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid) != m_config.pinned_extensions.end()) {
                pinned_dup_names.insert(ToLowerAscii(WideToUtf8(e.name)));
            }
        }

        bool pins_changed = false;
        std::vector<std::string> clean_pins;
        clean_pins.reserve(m_config.pinned_extensions.size());
        std::unordered_set<std::string> seen_pin_ids;
        for (const auto& pid : m_config.pinned_extensions) {
            if (!valid_ids.contains(pid) || dup_set.contains(pid) || seen_pin_ids.contains(pid)) {
                pins_changed = true;
                continue;
            }
            seen_pin_ids.insert(pid);
            clean_pins.push_back(pid);
        }
        // If a duplicate copy was pinned and the surviving official copy wasn't pinned yet, pin the surviving copy
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            const std::string ename = ToLowerAscii(WideToUtf8(e.name));
            if (!dup_set.contains(eid) && pinned_dup_names.contains(ename) && !seen_pin_ids.contains(eid)) {
                seen_pin_ids.insert(eid);
                clean_pins.push_back(eid);
                pins_changed = true;
            }
        }
        if (pins_changed) {
            m_config.pinned_extensions = std::move(clean_pins);
            ScheduleConfigSave();
        }

        // 3. Immediately strip duplicates from m_cachedExtensions and remove them from WebView2 profile
        if (!dup_ids.empty()) {
            m_cachedExtensions.erase(
                std::remove_if(m_cachedExtensions.begin(), m_cachedExtensions.end(),
                               [&](const ExtensionInfo& e) { return dup_set.contains(WideToUtf8(e.id)); }),
                m_cachedExtensions.end());

            for (const auto& dup_id : dup_ids) {
                const std::wstring dup_w = Utf8ToWide(dup_id);
                m_renderer.PruneExtensionIcon(dup_w);
                m_tabs->RemoveExtensionById(dup_w, [this, dup_id](bool ok, const std::wstring&) {
                    if (ok) {
                        PurgeStagedExtensionFiles(dup_id, "");
                    }
                });
            }
        }
    }

    void RebuildPinnedExtensionBadges() {
        std::vector<std::pair<std::wstring, std::wstring>> to_decode;
        std::vector<PinnedExtBadge> next;
        std::unordered_set<std::string> seen_ids;
        std::unordered_set<std::string> seen_names;
        for (const auto& pid : m_config.pinned_extensions) {
            if (seen_ids.contains(pid)) continue;
            seen_ids.insert(pid);
            const std::wstring pid_w = Utf8ToWide(pid);
            std::wstring label;
            bool enabled = true;
            bool matched = false;
            for (const auto& e : m_cachedExtensions) {
                if (e.id == pid_w) {
                    label = e.name.empty() ? e.id : e.name;
                    enabled = e.enabled;
                    matched = true;
                    break;
                }
            }
            if (!matched && !m_cachedExtensions.empty()) continue;
            bool disk_has_key = false;
            if (!matched) {
                const auto meta = ResolveExtensionDiskMetadata(pid_w);
                label = !meta.display_name.empty() ? meta.display_name : pid_w;
                disk_has_key = meta.has_key;
            }
            const std::string name_key = ToLowerAscii(WideToUtf8(label));
            if (!name_key.empty() && seen_names.contains(name_key)) {
                // On cold start, if this later entry is the official keyed copy, replace the earlier unkeyed badge
                if (disk_has_key) {
                    for (auto& existing : next) {
                        if (ToLowerAscii(WideToUtf8(existing.name)) == name_key) {
                            existing.id = pid_w;
                            existing.name = label;
                            existing.monogram = MakeMonogram(label);
                            break;
                        }
                    }
                }
                continue;
            }
            if (!name_key.empty()) seen_names.insert(name_key);

            PinnedExtBadge badge{pid_w, label, MakeMonogram(label), enabled};
            bool found_prev = false;
            for (const auto& old_b : m_pinnedBadges) {
                if (old_b.id == pid_w && !old_b.icon_bgra.empty()) {
                    badge.icon_w = old_b.icon_w;
                    badge.icon_h = old_b.icon_h;
                    badge.icon_gen = old_b.icon_gen;
                    badge.icon_bgra = old_b.icon_bgra;
                    found_prev = true;
                    break;
                }
            }
            if (!found_prev) {
                to_decode.push_back({pid_w, label});
            }
            next.push_back(std::move(badge));
        }
        m_pinnedBadges = std::move(next);
        m_renderer.MarkHitsDirty();

        if (!to_decode.empty()) {
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, items = std::move(to_decode)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* decoded = new std::vector<DecodedExtIcon>();
                for (const auto& [id, name] : items) {
                    if (!alive->load(std::memory_order_acquire)) break;
                    DecodedExtIcon d;
                    d.id = id;
                    if (LoadExtensionIconPbgra(id, name, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_EXT_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            });
        }
    }

    void RebuildQuickLinkIcons() {
        std::vector<std::string> to_fetch;
        std::vector<QuickLinkIconBadge> next;
        next.reserve(m_config.quick_links.size());

        for (const auto& ql : m_config.quick_links) {
            const std::string host = ExtractHost(WideToUtf8(ql.url));
            QuickLinkIconBadge badge;
            badge.host = host;
            bool found_prev = false;
            if (!host.empty()) {
                for (const auto& old_b : m_quickLinkIcons) {
                    if (old_b.host == host && !old_b.icon_bgra.empty()) {
                        badge.icon_w = old_b.icon_w;
                        badge.icon_h = old_b.icon_h;
                        badge.icon_gen = old_b.icon_gen;
                        badge.icon_bgra = old_b.icon_bgra;
                        found_prev = true;
                        break;
                    }
                }
                if (!found_prev && std::find(to_fetch.begin(), to_fetch.end(), host) == to_fetch.end()) {
                    to_fetch.push_back(host);
                }
            }
            next.push_back(std::move(badge));
        }
        m_quickLinkIcons = std::move(next);

        if (!to_fetch.empty() && m_hwnd) {
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, hosts = std::move(to_fetch)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* decoded = new std::vector<DecodedQuickLinkIcon>();
                for (const auto& host : hosts) {
                    if (!alive->load(std::memory_order_acquire)) break;
                    DecodedQuickLinkIcon d;
                    d.host = host;
                    if (LoadQuickLinkFaviconPbgra(host, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_QL_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            });
        }
    }

    void ClearDismissedForExtension(const std::string& ext_id, const std::string& ext_name) {
        if (!ext_id.empty()) m_config.dismissed_extensions.erase("id:" + ToLowerAscii(ext_id));
        if (!ext_name.empty()) m_config.dismissed_extensions.erase("name:" + ToLowerAscii(ext_name));
    }

    double ActiveTabBaselineZoom() const {
        if (!m_tabs) return 1.0;
        const auto* tab = m_tabs->ActiveTab();
        if (!tab || tab->is_internal_page || tab->is_native_start) return 1.0;
        return ClampDefaultZoom(m_config.default_zoom);
    }

    int MeasureEditTextHeight() const {
        const int fallback = static_cast<int>(std::lround(19.0f * m_renderer.Metrics().scale));
        if (!m_hwnd || !m_editFont) return fallback;
        HDC dc = GetDC(m_hwnd);
        if (!dc) return fallback;
        HGDIOBJ old_f = SelectObject(dc, m_editFont);
        TEXTMETRICW tm{};
        const BOOL ok = GetTextMetricsW(dc, &tm);
        SelectObject(dc, old_f);
        ReleaseDC(m_hwnd, dc);
        return ok ? std::max<int>(14, static_cast<int>(tm.tmHeight) + 2) : fallback;
    }

    void FocusUrlEdit() {
        if (m_isFullscreen || !m_urlEdit) return;
        if (!IsWindowVisible(m_urlEdit)) ShowWindow(m_urlEdit, SW_SHOW);
        SetFocus(m_urlEdit);
        SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
        InvalidateAllChrome();
    }

    void SyncUrlEditVisibility() {
        if (!m_urlEdit || m_isFullscreen) return;
        const bool focused = (GetFocus() == m_urlEdit);
        const bool is_start = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_native_start);
        const bool want_show = focused || is_start;
        if (want_show && !IsWindowVisible(m_urlEdit)) {
            ShowWindow(m_urlEdit, SW_SHOW);
        } else if (!want_show && IsWindowVisible(m_urlEdit)) {
            ShowWindow(m_urlEdit, SW_HIDE);
        }
    }

    bool ShowZoomPill() const {
        return m_tabs && ShouldShowZoomPill(m_tabs->ActiveZoomFactor(), ActiveTabBaselineZoom());
    }

    ChromeRenderState BuildRenderState() const {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ChromeRenderState st;
        st.width = std::max<int>(320, rc.right - rc.left);
        st.height = std::max<int>(200, rc.bottom - rc.top);
        st.is_fullscreen = m_isFullscreen;
        st.show_bookmarks_bar = m_config.show_bookmarks_bar;
        st.bookmarks = &m_config.bookmarks;
        st.has_update_banner = HasUpdateBanner();
        st.update_in_progress = m_updateInProgress;
        st.update_percent = m_updatePercent;
        st.update_anim_percent = m_updateAnimPercent;
        if (m_cachedUpdateTagSrc != m_lastUpdate.latest_tag) {
            m_cachedUpdateTagSrc = m_lastUpdate.latest_tag;
            m_cachedUpdateTagW = Utf8ToWide(m_cachedUpdateTagSrc);
        }
        st.update_tag = m_cachedUpdateTagW;
        st.update_stage_text = m_updateStageText;
        st.update_error_text = m_updateErrorText;
        st.has_perm_banner = HasPermissionBanner();
        if (const auto* perm = m_tabs ? m_tabs->ActivePermissionPrompt() : nullptr) {
            st.perm_prompt_text = perm->display_label;
        }
        st.has_prompt_bar = HasExtensionPromptBar();
        st.pinned_extensions = &m_pinnedBadges;
        st.update_available = m_lastUpdate.update_available;
        st.active_bookmarked = (m_tabs && m_tabs->IsActiveTabBookmarked());
        st.show_zoom_pill = ShowZoomPill();
        st.url_focused = (m_urlEdit && GetFocus() == m_urlEdit);
        st.active_zoom = m_tabs ? m_tabs->ActiveZoomFactor() : 1.0;
        st.tab_scroll_x = m_tabScrollX;
        st.is_dragging_tab = m_isDraggingTab;
        st.drag_tab_index = m_dragTabIndex;
        st.drag_tab_x = m_isDraggingTab ? (m_dragPointerX - m_dragGrabOffsetX) : -1.0f;
        st.drag_tab_y = m_isDraggingTab ? (m_dragPointerY - m_dragGrabOffsetY) : -1.0f;
        const float tab_strip_bot_st = (m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale;
        st.is_dragging_ql = m_isDraggingQuickLink;
        st.drag_ql_index = m_dragQuickLinkIndex;
        st.drag_ql_x = m_isDraggingQuickLink ? (m_dragQlPointerX - m_dragQlGrabOffsetX) : -1.0f;
        st.drag_ql_y = m_isDraggingQuickLink ? (m_dragQlPointerY - m_dragQlGrabOffsetY) : -1.0f;
        st.show_detach_cue = m_isDraggingTab && m_tabs &&
            ShouldShowDetachCue(m_dragPointerY, tab_strip_bot_st, m_renderer.Metrics().scale,
                                static_cast<int>(m_tabs->Tabs().size()), m_config.vertical_tabs_enabled);
        st.vert_tab_scroll_y = m_vertTabScrollY;
        st.nav_progress = m_navAnim.progress;
        st.nav_progress_alpha = m_navAnim.alpha;
        st.nav_progress_shimmer = m_navAnim.shimmer;
        st.active_ext_popup_id = m_tabs ? m_tabs->ActiveExtensionPopupId() : L"";
        st.app_menu_open = m_appMenu.IsVisible();
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
            if (m_cachedSecUrlW != tab->url) {
                m_cachedSecUrlW = tab->url;
                m_cachedSecKind = ClassifyUrlSecurity(WideToUtf8(tab->url));
            }
            st.url_security = m_cachedSecKind;
        }
        st.shield_enabled = !m_tabs || m_tabs->IsActiveSiteShieldEnabled();
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && !tab->is_internal_page && !tab->is_native_start) {
            if (m_cachedPermUrlW != tab->url || m_cachedPermCount != m_config.site_permissions.size()) {
                m_cachedPermUrlW = tab->url;
                m_cachedPermCount = m_config.site_permissions.size();
                m_cachedSiteHasPerms = HasSavedPermissionsForHost(ExtractHost(WideToUtf8(tab->url)), m_config.site_permissions);
            }
            st.active_site_has_permissions = m_cachedSiteHasPerms;
        }
        st.blocked_count = m_tabs ? m_tabs->ActiveTabBlockedCount() : 0;
        st.has_split_view = (m_tabs && m_tabs->HasSplitView());
        st.split_divider_x = m_tabs ? m_tabs->SplitDividerX() : 0;
        st.show_native_start = (m_tabs && m_tabs->IsActiveTabNativeStart() && !st.has_split_view);
        st.total_ram_mb = m_cachedRamMb;
        st.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
        st.sidebar_collapsed = m_config.sidebar_collapsed;
        st.compact_mode = m_config.compact_mode;
        st.sidebar_width_override = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround(m_sidebarAnimW)) : -1;
        st.vert_tab_filter = m_vertTabFilter;
        st.vert_filter_focused = (m_vertFilterEdit && GetFocus() == m_vertFilterEdit);
        st.start_bg_preset = m_config.start_bg_preset;
        st.start_wallpaper_path = m_config.start_wallpaper_path;
        st.start_grid_cols = NormalizeStartGridCols(m_config.start_grid_cols);
        st.start_wallpaper_dim = m_config.start_wallpaper_dim;
        if (m_cachedSearchEngineId != m_config.search_engine) {
            m_cachedSearchEngineId = m_config.search_engine;
            m_cachedSearchEngineNameW = Utf8ToWide(std::string(GetSearchEngineName(m_cachedSearchEngineId)));
        }
        st.search_engine_name = m_cachedSearchEngineNameW;
        st.quick_links = &m_config.quick_links;
        st.quick_link_icons = &m_quickLinkIcons;
        st.hover_url = m_hoverPreviewUrl;
        st.hover = m_hover;
        st.pressed_kind = m_pressedKind;
        st.pressed_index = m_pressedIndex;
        st.active_url_text = (m_tabs && m_tabs->ActiveTab() && !m_tabs->ActiveTab()->is_native_start) ? m_tabs->ActiveTab()->url : L"";
        st.tabs = m_tabs.get();
        st.detected_extensions = &m_detectedExtensions;
        return st;
    }

    void ToggleVerticalTabs() {
        m_config.vertical_tabs_enabled = !m_config.vertical_tabs_enabled;
        if (!m_config.vertical_tabs_enabled) ClearVertTabFilter();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
    }

    void ToggleSidebarCollapsed() {
        m_config.sidebar_collapsed = !m_config.sidebar_collapsed;
        if (m_config.sidebar_collapsed) ClearVertTabFilter();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
    }

    void ClearVertTabFilter() {
        m_vertTabFilter.clear();
        if (m_vertFilterEdit) SetWindowTextW(m_vertFilterEdit, L"");
    }

    void ActivateFirstFilteredTab() {
        if (!m_tabs) return;
        const std::string q = WideToUtf8(m_vertTabFilter);
        for (int i = 0; i < static_cast<int>(m_tabs->Tabs().size()); ++i) {
            const auto& tab = m_tabs->Tabs()[static_cast<size_t>(i)];
            if (tab && MatchesTabFilter(WideToUtf8(tab->title), WideToUtf8(tab->url), q)) {
                m_tabs->ActivateTab(i);
                SetFocus(m_hwnd);
                return;
            }
        }
    }

    void ShowToast(const std::wstring& message) {
        if (!m_hwnd || message.empty()) return;
        const float s = m_renderer.Metrics().scale;
        const int bot_h = 0;
        const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;
        m_toast.Show(m_hInst, m_hwnd, s, acc_rgb, message, bot_h + static_cast<int>(std::lround(16.0f * s)));
    }

    void ApplyAccentColor() {
        const auto pal = GetAccentPalette(m_config.accent_color);
        m_renderer.SetAccentRgb(pal.rgb);
        m_autoPopup.SetAccentRgb(pal.rgb);
    }

    void ScheduleConfigSave() {
        m_configDirty = true;
        m_autoPoolDirty = true;
        if (m_hwnd) {
            SetTimer(m_hwnd, kConfigSaveTimerId, 500, nullptr);
        }
    }

    void FlushConfigSave(bool sync = false) {
        if (m_hwnd) KillTimer(m_hwnd, kConfigSaveTimerId);
        if (m_configDirty) {
            m_configDirty = false;
            if (sync) {
                SaveConfig(m_config);
            } else {
                AppConfig snap = m_config;
                GlobalConfigWorker().Enqueue([snap = std::move(snap)]() {
                    SaveConfig(snap);
                });
            }
        }
    }

    void LaunchNewWindow(const std::wstring& initial_url = L"", bool initial_private = false,
                         std::unique_ptr<BrowserTab> adopted_tab = nullptr, const POINT* spawn_pt = nullptr) {
        OpenInProcessWindow(m_hInst, initial_url, true, initial_private, std::move(adopted_tab), spawn_pt);
    }

    void ShowAppMenuAt(const D2D1_RECT_F& btn_rect) {
        if (m_appMenu.IsVisible()) {
            m_appMenu.Hide();
            InvalidateAllChrome();
            return;
        }
        if (m_appMenu.WasHiddenRecently(260)) {
            return;
        }
        POINT pt{static_cast<LONG>(btn_rect.right), static_cast<LONG>(btn_rect.bottom + 4.0f)};
        ClientToScreen(m_hwnd, &pt);

        AppMenuState st;
        st.bookmarks_bar_visible = m_config.show_bookmarks_bar;
        st.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
        st.compact_mode = m_config.compact_mode;
        st.update_available = m_lastUpdate.update_available;
        st.split_view_active = (m_tabs && m_tabs->HasSplitView());
        st.combined_ram_bytes = QueryCombinedJobRamBytes();
        st.zoom_percent = static_cast<int>(std::lround((m_tabs ? m_tabs->ActiveZoomFactor() : 1.0) * 100.0));
        st.default_zoom_percent = static_cast<int>(std::lround(ActiveTabBaselineZoom() * 100.0));
        st.dpi_scale = m_renderer.Metrics().scale;
        st.accent_rgb = GetAccentPalette(m_config.accent_color).rgb;

        m_appMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, st, [this](AppMenuCommand cmd) {
            HandleAppMenuCommand(cmd);
        });
        InvalidateAllChrome();
    }

    void HandleAppMenuCommand(AppMenuCommand cmd) {
        if (!m_tabs) return;
        switch (cmd) {
            case AppMenuCommand::NewTab:
                m_tabs->CreateTab(m_config.home_url, true, false);
                if (!m_isFullscreen && m_urlEdit) {
                    SetFocus(m_urlEdit);
                    SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
                }
                break;
            case AppMenuCommand::NewWindow:
                LaunchNewWindow();
                break;
            case AppMenuCommand::NewPrivateTab:
                m_tabs->CreateTab(m_config.home_url, true, true);
                break;
            case AppMenuCommand::ReopenClosedTab:
                m_tabs->ReopenClosedTab();
                break;
            case AppMenuCommand::ToggleBookmarksBarOn:
                m_config.show_bookmarks_bar = true;
                ScheduleConfigSave();
                LayoutControls();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::ToggleBookmarksBarOff:
                m_config.show_bookmarks_bar = false;
                ScheduleConfigSave();
                LayoutControls();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::History:
                m_tabs->OpenOrFocusInternalTab(kHistoryUrlW);
                break;
            case AppMenuCommand::Bookmarks:
                m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW);
                break;
            case AppMenuCommand::Downloads:
                m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
                break;
            case AppMenuCommand::Extensions:
                RefreshExtensionsAndMaybeDetect(false);
                m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                break;
            case AppMenuCommand::ClearBrowsingData:
                m_tabs->ClearBrowsingDataNow([this, alive = m_alive](bool ok) {
                    if (!alive->load(std::memory_order_acquire)) return;
                    m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history."
                                        : L"Could not clear browsing data.";
                    ShowToast(m_bannerNotice);
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                });
                break;
            case AppMenuCommand::ZoomOut:
                m_tabs->AdjustZoom(-0.10);
                LayoutControls();
                break;
            case AppMenuCommand::ZoomReset:
                m_tabs->ResetZoom();
                LayoutControls();
                break;
            case AppMenuCommand::ZoomIn:
                m_tabs->AdjustZoom(0.10);
                LayoutControls();
                break;
            case AppMenuCommand::ToggleFullscreen:
                SetFullscreenMode(!m_isFullscreen);
                break;
            case AppMenuCommand::Print:
                m_tabs->ShowPrintDialog();
                break;
            case AppMenuCommand::ToggleVerticalTabs:
                ToggleVerticalTabs();
                break;
            case AppMenuCommand::ToggleCompactMode:
                m_config.compact_mode = !m_config.compact_mode;
                m_sounds.Play(UiSoundKind::Click);
                ScheduleConfigSave();
                StartTabAnimTimer();
                LayoutControls();
                InvalidateAllChrome();
                ShowToast(m_config.compact_mode ? L"Compact mode enabled." : L"Standard density restored.");
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::SplitView:
                m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
                LayoutControls();
                InvalidateAllChrome();
                break;
            case AppMenuCommand::CheckDependencies:
                m_settingsCatTarget = "system";
                ++m_settingsCatSeq;
                RefreshCachedRamMb();
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                StartRuntimeScanAsync(true, true);
                break;
            case AppMenuCommand::CheckUpdates:
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                StartUpdateCheckAsync(true);
                break;
            case AppMenuCommand::Settings:
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                break;
            case AppMenuCommand::Exit:
                PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                break;
            default:
                break;
        }
    }

    void HideAddQuickLinkPopup() {
        if (m_qlAddWnd && IsWindowVisible(m_qlAddWnd)) {
            ShowWindow(m_qlAddWnd, SW_HIDE);
        }
    }

    void ShowAddQuickLinkPopup() {
        const float s = m_renderer.Metrics().scale;
        const int pw = static_cast<int>(std::lround(388.0f * s));
        const int ph = static_cast<int>(std::lround(238.0f * s));
        if (!m_qlAddWnd) {
            m_qlAddWnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                L"BrowseBaiQuickLinkAdd", L"Add Start Page Shortcut",
                WS_POPUP,
                0, 0, pw, ph,
                m_hwnd, nullptr, m_hInst, this);
            if (!m_qlAddWnd) return;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(m_qlAddWnd, 20, &dark, sizeof(dark));
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_qlAddWnd, 33, &corner, sizeof(corner));

            m_qlTitleEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(26 * s), static_cast<int>(84 * s), pw - static_cast<int>(52 * s), static_cast<int>(22 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlTitleEditId)), m_hInst, nullptr);
            SendMessageW(m_qlTitleEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlTitleEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. YouTube"));
            SetWindowLongPtrW(m_qlTitleEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origQlEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_qlTitleEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc)));

            m_qlUrlEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(26 * s), static_cast<int>(142 * s), pw - static_cast<int>(52 * s), static_cast<int>(22 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlUrlEditId)), m_hInst, nullptr);
            SendMessageW(m_qlUrlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlUrlEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. https://youtube.com"));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc));

            HWND cancel_btn = CreateWindowExW(
                0, L"BUTTON", L"Cancel",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                pw - static_cast<int>(226 * s), static_cast<int>(188 * s), static_cast<int>(88 * s), static_cast<int>(32 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlCancelBtnId)), m_hInst, nullptr);
            SendMessageW(cancel_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);

            HWND save_btn = CreateWindowExW(
                0, L"BUTTON", L"Save Shortcut",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                pw - static_cast<int>(130 * s), static_cast<int>(188 * s), static_cast<int>(112 * s), static_cast<int>(32 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlSaveBtnId)), m_hInst, nullptr);
            SendMessageW(save_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        }
        RECT rc{};
        GetWindowRect(m_hwnd, &rc);
        const int x = rc.left + std::max<int>(12, ((rc.right - rc.left) - pw) / 2);
        const int y = rc.top + std::max<int>(90, ((rc.bottom - rc.top) - ph) / 2);
        if (!m_renamingGroupName.empty()) {
            SetWindowTextW(m_qlTitleEdit, m_renamingGroupName.c_str());
            SetWindowTextW(m_qlUrlEdit, L"");
            ShowWindow(m_qlUrlEdit, SW_HIDE);
        } else {
            ShowWindow(m_qlUrlEdit, SW_SHOW);
            if (m_editingBookmarkIndex >= 0 && m_editingBookmarkIndex < static_cast<int>(m_config.bookmarks.size())) {
                SetWindowTextW(m_qlTitleEdit, m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)].title.c_str());
                SetWindowTextW(m_qlUrlEdit, m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)].url.c_str());
            } else if (m_editingQuickLinkIndex >= 0 && m_editingQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
                SetWindowTextW(m_qlTitleEdit, m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)].title.c_str());
                SetWindowTextW(m_qlUrlEdit, m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)].url.c_str());
            } else {
                SetWindowTextW(m_qlTitleEdit, L"");
                SetWindowTextW(m_qlUrlEdit, L"");
            }
        }
        SetWindowPos(m_qlAddWnd, HWND_TOPMOST, x, y, pw, ph, SWP_SHOWWINDOW);
        InvalidateRect(m_qlAddWnd, nullptr, TRUE);
        SetForegroundWindow(m_qlAddWnd);
        SetFocus(m_qlTitleEdit);
    }

    void SaveQuickLinkFromPopup() {
        if (!m_qlTitleEdit || !m_qlUrlEdit) return;
        wchar_t tbuf[256]{}, ubuf[512]{};
        GetWindowTextW(m_qlTitleEdit, tbuf, 256);
        GetWindowTextW(m_qlUrlEdit, ubuf, 512);
        if (!m_renamingGroupName.empty()) {
            const std::string norm = NormalizeTabGroupName(WideToUtf8(tbuf));
            if (!norm.empty() && m_tabs) {
                m_tabs->RenameTabGroup(m_renamingGroupName, Utf8ToWide(norm));
                ShowToast(L"Renamed tab group.");
            }
            m_renamingGroupName.clear();
            HideAddQuickLinkPopup();
            m_renderer.MarkHitsDirty();
            InvalidateAllChrome();
            return;
        }
        const std::string raw_url = WideToUtf8(ubuf);
        if (raw_url.empty()) {
            HideAddQuickLinkPopup();
            return;
        }
        const std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
        const std::wstring title = tbuf[0] ? std::wstring(tbuf) : Utf8ToWide(url);
        if (m_editingBookmarkIndex >= 0 && m_editingBookmarkIndex < static_cast<int>(m_config.bookmarks.size())) {
            m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)] = {title, Utf8ToWide(url)};
            m_editingBookmarkIndex = -1;
        m_editingQuickLinkIndex = -1;
        m_renamingGroupName.clear();
            ScheduleConfigSave();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            ShowToast(L"Bookmark updated.");
        } else if (m_editingQuickLinkIndex >= 0 && m_editingQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
            m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)] = {title, Utf8ToWide(url)};
            m_editingQuickLinkIndex = -1;
            m_config.quick_links_customized = true;
            ScheduleConfigSave();
            RebuildQuickLinkIcons();
            ShowToast(L"Quick link updated.");
        } else {
            m_config.quick_links.push_back({title, Utf8ToWide(url)});
            m_config.quick_links_customized = true;
            ScheduleConfigSave();
            RebuildQuickLinkIcons();
        }
        HideAddQuickLinkPopup();
        m_renderer.MarkHitsDirty();
        InvalidateAllChrome();
    }

    void UpdateLoadingTimer() {
        const bool loading = (!m_isMinimized && m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
        const bool finishing = (!m_isMinimized && (m_navAnim.progress > 0.0f || m_navAnim.alpha > 0.0f));
        if ((loading || finishing) && !m_loadTimerActive && m_hwnd) {
            m_lastLoadAnimSec = QueryNowSec();
            SetTimer(m_hwnd, kLoadAnimTimerId, static_cast<UINT>(ComputeAnimTimerIntervalMs(m_monitorHz, false)), nullptr);
            m_loadTimerActive = true;
            SyncAnimTimerPrecision();
        } else if (!loading && !finishing && m_loadTimerActive && m_hwnd) {
            KillTimer(m_hwnd, kLoadAnimTimerId);
            m_loadTimerActive = false;
            m_navAnim = {};
            SyncAnimTimerPrecision();
        }
    }

    void UpdateAutoRefreshTimer() {
        if (!m_hwnd) return;
        const bool need = (m_tabs && m_tabs->HasAutoRefreshTabs());
        if (need && !m_autoRefreshTimerActive) {
            m_autoRefreshTimerActive = true;
            SetTimer(m_hwnd, kAutoRefreshTimerId, 1000, nullptr);
        } else if (!need && m_autoRefreshTimerActive) {
            m_autoRefreshTimerActive = false;
            KillTimer(m_hwnd, kAutoRefreshTimerId);
        }
    }

    void CreateChildControls() {
        m_editBgBrush = CreateSolidBrush(RGB(34, 48, 71));
        m_filterBgBrush = CreateSolidBrush(RGB(30, 41, 59));
        m_hoverBgBrush = CreateSolidBrush(RGB(20, 26, 36));
        RecreateEditFonts();

        m_urlEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            180, 49, 600, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));

        m_vertFilterEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 160, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kVertFilterEditId)), m_hInst, nullptr);
        SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_vertFilterEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origVertFilterProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_vertFilterEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(VertFilterEditProc)));

        // Floating autocomplete dropdown popup above WebView2

    }

    void RecreateEditFonts() {
        if (m_editFont) DeleteObject(m_editFont);
        const int font_h = -static_cast<int>(std::lround(15.0f * m_renderer.Metrics().scale));
        m_editFont = CreateFontW(font_h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (m_qlTitleFont) DeleteObject(m_qlTitleFont);
        if (m_qlLabelFont) DeleteObject(m_qlLabelFont);
        const float s = m_renderer.Metrics().scale;
        m_qlTitleFont = CreateFontW(-static_cast<int>(std::lround(16.0f * s)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        m_qlLabelFont = CreateFontW(-static_cast<int>(std::lround(12.5f * s)), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (!m_qlBgBrush) m_qlBgBrush = CreateSolidBrush(RGB(22, 30, 44));
        if (!m_qlFieldBrush) m_qlFieldBrush = CreateSolidBrush(RGB(35, 47, 68));
        if (!m_qlBorderPen) m_qlBorderPen = CreatePen(PS_SOLID, 1, RGB(58, 76, 104));
        if (m_urlEdit) SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        if (m_vertFilterEdit) SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    }

    void CreateTooltipControl() {
        m_tooltip = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            m_hwnd, nullptr, m_hInst, nullptr);
        if (!m_tooltip) return;
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(m_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        SendMessageW(m_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 450);
    }

    void UpdateTooltipText(const wchar_t* text) {
        if (!m_tooltip) return;
        if (m_lastTooltip == (text ? text : L"")) return;
        m_lastTooltip = text ? text : L"";
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = m_lastTooltip.data();
        SendMessageW(m_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    void CreateHoverPreviewWindow() {
        m_hoverPreview = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
            L"BrowseBaiHoverPreview", L"",
            WS_POPUP,
            0, 0, 10, 10,
            m_hwnd, nullptr, m_hInst, this);
        if (m_hoverPreview) {
            SetLayeredWindowAttributes(m_hoverPreview, 0, 238, LWA_ALPHA);
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_hoverPreview, 33, &corner, sizeof(corner));
        }
    }

    void UpdateHoverPreview(const std::wstring& status_url) {
        m_hoverPreviewUrl = status_url;
        if (!m_hoverPreview) return;
        if (status_url.empty() || m_isFullscreen || !IsWindowVisible(m_hwnd)) {
            ShowWindow(m_hoverPreview, SW_HIDE);
            return;
        }
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const float s = m_renderer.Metrics().scale;
        const int bot_h = 0;
        const int pill_h = static_cast<int>(std::lround(24.0f * s));
        const int max_w = std::min<int>(static_cast<int>(std::lround(520.0f * s)), (rc.right - rc.left) - 24);
        const int est_w = std::clamp(static_cast<int>(status_url.size() * 7.2f * s) + 20, 80, std::max<int>(80, max_w));

        POINT pt{8, rc.bottom - bot_h - pill_h - 6};
        ClientToScreen(m_hwnd, &pt);
        SetWindowPos(m_hoverPreview, HWND_TOP, pt.x, pt.y, est_w, pill_h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(m_hoverPreview, nullptr, TRUE);
    }

    void HideAutocomplete() {
        m_autoPopup.Hide();
        m_autoItems.clear();
    }

    void RenderAutocompleteList() {
        if (!m_urlEdit) return;
        if (m_autoItems.empty()) {
            HideAutocomplete();
            return;
        }

        std::vector<AutocompletePopupRow> rows;
        rows.reserve(m_autoItems.size());
        for (const auto& item : m_autoItems) {
            AutocompletePopupRow r;
            r.open_tab_index = item.open_tab_index;
            r.kind = (item.open_tab_index >= 0) ? "opentab" : ClassifyAutocompleteKind(item.is_bookmark, item.url);
            r.title = Utf8ToWide(item.title.empty() ? item.url : item.title);
            r.url = Utf8ToWide(item.url);
            rows.push_back(std::move(r));
        }

        RECT edit_rc{};
        GetWindowRect(m_urlEdit, &edit_rc);
        const float s = m_renderer.Metrics().scale;
        const int left_x = edit_rc.left - static_cast<int>(20.0f * s);
        const int top_y = edit_rc.bottom + static_cast<int>(6.0f * s);
        const int width = (edit_rc.right - edit_rc.left) + static_cast<int>(30.0f * s);
        const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;

        m_autoPopup.Show(m_hInst, m_hwnd, left_x, top_y, width, s, acc_rgb, std::move(rows),
                         [this](int idx) { AcceptAutocompleteAt(idx); });
    }

    void UpdateAutocomplete() {
        if (!m_urlEdit || GetFocus() != m_urlEdit || m_suppressAutoChange) {
            return;
        }
        wchar_t buf[512]{};
        GetWindowTextW(m_urlEdit, buf, 512);
        const std::string query = Trim(WideToUtf8(buf));

        if (query.empty()) {
            ++m_suggestGen;
            KillTimer(m_hwnd, kSuggestTimerId);
            m_autoItems.clear();
            HideAutocomplete();
            return;
        }

        if (m_autoPoolDirty ||
            m_autoPoolQlCount != m_config.quick_links.size() ||
            m_autoPoolBmCount != m_config.bookmarks.size() ||
            m_autoPoolHistCount != m_config.history.size()) {
            m_autoPoolCache.clear();
            m_autoPoolCache.reserve(m_config.quick_links.size() + m_config.bookmarks.size() + m_config.history.size());
            for (const auto& ql : m_config.quick_links) {
                m_autoPoolCache.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url), true});
            }
            for (const auto& bm : m_config.bookmarks) {
                m_autoPoolCache.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url), true});
            }
            for (auto it = m_config.history.rbegin(); it != m_config.history.rend(); ++it) {
                m_autoPoolCache.push_back({WideToUtf8(it->title), WideToUtf8(it->url), false});
            }
            m_autoPoolQlCount = m_config.quick_links.size();
            m_autoPoolBmCount = m_config.bookmarks.size();
            m_autoPoolHistCount = m_config.history.size();
            m_autoPoolDirty = false;
        }
        const auto& pool = m_autoPoolCache;

        m_autoItems.clear();
        if (m_tabs) {
            const int active_i = m_tabs->ActiveIndex();
            for (int ti = 0; ti < static_cast<int>(m_tabs->Tabs().size()) && m_autoItems.size() < 2; ++ti) {
                if (ti == active_i) continue;
                const auto& t = m_tabs->Tabs()[static_cast<size_t>(ti)];
                if (!t || t->is_native_start) continue;
                const std::string tu8 = WideToUtf8(t->title);
                const std::string uu8 = WideToUtf8(t->url);
                if (MatchesTabFilter(tu8, uu8, query)) {
                    m_autoItems.push_back({tu8, uu8, false, ti});
                }
            }
        }
        for (auto& cand : FilterAutocompleteSuggestions(query, pool, 4)) {
            if (m_autoItems.size() < 6) m_autoItems.push_back(std::move(cand));
        }

        std::unordered_set<std::string> seen_urls;
        for (const auto& it : m_autoItems) {
            seen_urls.insert(ToLowerAscii(it.url));
        }
        for (const auto& site : MatchTopSites(query, 4)) {
            const std::string ul = ToLowerAscii(site.url);
            if (!seen_urls.contains(ul) && m_autoItems.size() < 6) {
                seen_urls.insert(ul);
                m_autoItems.push_back(site);
            }
        }

        if (!m_urlSuppressInline && m_urlEdit) {
            DWORD sel_s = 0, sel_e = 0;
            SendMessageW(m_urlEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_s), reinterpret_cast<LPARAM>(&sel_e));
            const int cur_len = GetWindowTextLengthW(m_urlEdit);
            const std::string raw_typed = WideToUtf8(buf);
            if (sel_s == sel_e && static_cast<int>(sel_e) == cur_len) {
                const std::string inline_full = FindInlineAutocompleteUrl(raw_typed, m_autoItems);
                if (!inline_full.empty()) {
                    const std::wstring full_w = Utf8ToWide(inline_full);
                    if (full_w.size() > static_cast<size_t>(cur_len)) {
                        m_suppressAutoChange = true;
                        SetWindowTextW(m_urlEdit, full_w.c_str());
                        SendMessageW(m_urlEdit, EM_SETSEL, static_cast<WPARAM>(cur_len), static_cast<LPARAM>(full_w.size()));
                        m_suppressAutoChange = false;
                    }
                }
            }
        }
        m_urlSuppressInline = false;

        RenderAutocompleteList();

        const std::string ql = ToLowerAscii(query);
        const bool is_explicit_url = ql.starts_with("http://") || ql.starts_with("https://") ||
                                     ql.starts_with("browsebai://") || ql.starts_with("file://");
        ++m_suggestGen;
        if (!is_explicit_url && query.size() >= 2 && m_hwnd) {
            m_pendingSuggestQuery = query;
            SetTimer(m_hwnd, kSuggestTimerId, 260, nullptr);
        } else if (m_hwnd) {
            KillTimer(m_hwnd, kSuggestTimerId);
        }
    }

    bool AcceptAutocompleteAt(int sel) {
        if (sel < 0 || static_cast<size_t>(sel) >= m_autoItems.size()) return false;
        const int open_idx = m_autoItems[static_cast<size_t>(sel)].open_tab_index;
        const std::wstring url = Utf8ToWide(m_autoItems[static_cast<size_t>(sel)].url);
        HideAutocomplete();
        m_sounds.Play(UiSoundKind::Click);
        if (m_tabs) {
            if (open_idx >= 0 && open_idx < static_cast<int>(m_tabs->Tabs().size())) {
                m_tabs->ActivateTab(open_idx);
            } else {
                m_tabs->NavigateActive(url);
            }
        }
        SetFocus(m_hwnd);
        return true;
    }

    bool AcceptAutocompleteSelection() {
        if (!m_autoPopup.IsVisible()) return false;
        return AcceptAutocompleteAt(m_autoPopup.SelectedIndex());
    }

    UiPageSnapshot BuildSnapshot() const;

    void RefreshExtensionsAndMaybeDetect(bool run_detector) {
        if (!m_tabs) return;
        m_tabs->GetInstalledExtensions([this, run_detector](std::vector<ExtensionInfo> exts) {
            m_cachedExtensions = std::move(exts);
            SyncNativeMessagingHostsToEdge();

            // Sync any currently-loaded or pinned BrowseBai-staged extensions into saved_extension_folders
            {
                std::error_code ec;
                const auto bb_ext_root = GetAppDataDir() / L"Extensions";
                const std::string root_l = ToLowerAscii(WideToUtf8(bb_ext_root.wstring()));
                for (const auto& e : m_cachedExtensions) {
                    const auto dir = LocateExtensionManifestDir(e.id, e.name);
                    if (!dir.empty() && ToLowerAscii(WideToUtf8(dir.wstring())).starts_with(root_l)) {
                        RememberSavedExtensionFolder(dir);
                    }
                }
                for (const auto& pid : m_config.pinned_extensions) {
                    const auto cand = bb_ext_root / Utf8ToWide(pid);
                    if (std::filesystem::exists(cand / L"manifest.json", ec)) {
                        RememberSavedExtensionFolder(cand);
                    }
                }
            }

            // Auto-restore any user-enabled extensions that WebView2 dropped between sessions
            if (!m_savedExtsRestored && !m_config.saved_extension_folders.empty() && m_tabs) {
                m_savedExtsRestored = true;
                std::vector<ExtensionIdentity> installed_ids;
                installed_ids.reserve(m_cachedExtensions.size());
                for (const auto& e : m_cachedExtensions) {
                    installed_ids.push_back({WideToUtf8(e.id), WideToUtf8(e.name), false});
                }
                std::vector<SavedExtEntry> saved_entries;
                std::error_code ec;
                for (const auto& f : m_config.saved_extension_folders) {
                    const std::filesystem::path p(f);
                    if (!std::filesystem::exists(p, ec)) continue;
                    const auto meta = ResolveFolderExtensionMeta(p);
                    if (!meta.found) continue;
                    const std::string folder_name = WideToUtf8(p.filename().wstring());
                    const std::string guess_id = IsValidExtensionId(folder_name) ? folder_name : "";
                    saved_entries.push_back({WideToUtf8(f), guess_id, WideToUtf8(meta.display_name)});
                }
                const auto missing_folders = FindMissingSavedExtensionFolders(saved_entries, installed_ids);
                if (!missing_folders.empty()) {
                    m_savedExtsRestoring += static_cast<int>(missing_folders.size());
                    auto any_ok = std::make_shared<bool>(false);
                    for (const auto& mf : missing_folders) {
                        m_tabs->InstallExtensionFromFolder(std::filesystem::path(Utf8ToWide(mf)),
                            [this, run_detector, any_ok](bool ok, const std::wstring&) {
                                if (ok) *any_ok = true;
                                if (m_savedExtsRestoring > 0) --m_savedExtsRestoring;
                                if (m_savedExtsRestoring == 0) {
                                    if (*any_ok) m_extensionsWokenOnStartup = true;
                                    RefreshExtensionsAndMaybeDetect(run_detector);
                                    if (m_tabs) {
                                        m_tabs->MarkExtensionsStartupComplete();
                                        if (*any_ok) m_tabs->ForceReloadWebTabs();
                                    }
                                }
                            });
                    }
                    return;
                }
            }

            // Mark extension startup ready immediately for instant popup opens;
            // OpenExtensionPopup() soft-reloads a specific extension on demand only if navigation fails.
            m_extensionsWokenOnStartup = true;
            if (m_tabs) {
                m_tabs->MarkExtensionsStartupComplete();
            }

            DeduplicateInstalledExtensions();
            RebuildPinnedExtensionBadges();
            LayoutControls();
            InvalidateAllChrome();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            if (!run_detector) return;

            std::vector<std::wstring> installed_tokens;
            for (const auto& e : m_cachedExtensions) {
                if (!e.id.empty()) installed_tokens.push_back(e.id);
                if (!e.name.empty()) installed_tokens.push_back(e.name);
            }
            auto dismissed = m_config.dismissed_extensions;
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, installed_tokens = std::move(installed_tokens), dismissed = std::move(dismissed)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* found = new std::vector<DetectedExtension>(ScanLocalExtensions(installed_tokens, dismissed));
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_DETECT_RESULT, 0, reinterpret_cast<LPARAM>(found))) {
                    delete found;
                }
            });
        });
    }

    void EnableDetectedAt(size_t idx) {
        if (!m_tabs || idx >= m_detectedExtensions.size()) return;
        const auto target = m_detectedExtensions[idx];
        m_config.dismissed_extensions.erase(target.key);
        ClearDismissedForExtension("", target.name);
        ScheduleConfigSave();
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        LayoutControls();
        InvalidateAllChrome();

        const auto target_folder = target.folder_path;
        m_tabs->InstallExtensionFromFolder(target_folder, [this, target_folder](bool ok, const std::wstring& msg) {
            m_bannerNotice = msg;
            if (ok) {
                RememberSavedExtensionFolder(target_folder);
            }
            RefreshExtensionsAndMaybeDetect(false);
        });
    }

    void DisableDetectedAt(size_t idx) {
        if (idx >= m_detectedExtensions.size()) return;
        m_config.dismissed_extensions.insert(m_detectedExtensions[idx].key);
        m_bannerNotice = L"Disabled auto-detected extension: " + Utf8ToWide(m_detectedExtensions[idx].name);
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
    }


    void RefreshCachedRamMb() {
        m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
    }

    void StartRuntimeScanAsync(bool announce, bool open_system_tab) {
        if (m_runtimeOpInProgress || !m_hwnd) return;
        m_runtimeOpInProgress = true;
        if (open_system_tab) {
            m_settingsCatTarget = "system";
            ++m_settingsCatSeq;
        }
        if (announce) {
            m_bannerNotice = L"Scanning PC runtime files and storage health...";
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs(true);
        }
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, announce, open_system_tab]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* p = new RuntimeCheckResultPayload();
            p->report = ScanPcRuntimeDependencies();
            p->open_system_tab = open_system_tab;
            if (announce) {
                p->show_toast = true;
                p->notice = p->report.all_ok
                    ? (L"PC Runtime Check passed: all " + std::to_wstring(p->report.items.size()) + L" required runtime & storage checks verified.")
                    : (L"PC scan found " + std::to_wstring(p->report.missing_count) + L" runtime or storage issue(s).");
            }
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_RUNTIME_RESULT, 0, reinterpret_cast<LPARAM>(p))) {
                delete p;
            }
        });
    }

    void StartRuntimeInstallAsync(const std::string& dep_id, bool install_all_missing) {
        if (m_runtimeOpInProgress || !m_hwnd) return;
        if (install_all_missing && !m_runtimeReport.all_ok) {
            const std::wstring prompt = Utf8ToWide(FormatMissingRuntimePrompt(m_runtimeReport));
            const int choice = MessageBoxW(m_hwnd, prompt.c_str(), L"BrowseBai - Missing PC Runtime Files",
                                           MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND);
            if (choice != IDYES) {
                m_bannerNotice = L"Skipped runtime installation. You can install missing files anytime from Settings.";
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs(true);
                return;
            }
        }
        m_runtimeOpInProgress = true;
        m_bannerNotice = install_all_missing
            ? L"Downloading and running official Microsoft installer(s) in background..."
            : L"Downloading and launching official runtime installer in background...";
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs(true);
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, dep_id, install_all_missing]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* p = new RuntimeCheckResultPayload();
            std::wstring msg;
            if (install_all_missing) {
                const auto before = ScanPcRuntimeDependencies();
                InstallMissingRuntimesNow(before, nullptr, msg);
            } else {
                InstallRuntimeDependencyById(dep_id, nullptr, msg);
            }
            p->report = ScanPcRuntimeDependencies();
            p->notice = msg;
            p->show_toast = true;
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_RUNTIME_RESULT, 0, reinterpret_cast<LPARAM>(p))) {
                delete p;
            }
        });
    }

    void StartUpdateCheckAsync(bool show_checking_status) {
        if (show_checking_status) {
            m_lastUpdate.message = L"Checking GitHub Releases...";
            m_bannerNotice.clear();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        }
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* res = new UpdateCheckResult(CheckForGitHubUpdate());
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void HandleInternalUiAction(const std::string& action, const std::string& value);

    void OpenQuickSwitcher();

public:
    bool HandleAccelerator(UINT vk, bool ctrl, bool shift);

    void SetFullscreenMode(bool fullscreen) {
        if (m_isFullscreen == fullscreen) return;
        m_isFullscreen = fullscreen;
        HideAutocomplete();
        UpdateHoverPreview(L"");

        if (m_isFullscreen) {
            m_savedStyle = GetWindowLongW(m_hwnd, GWL_STYLE);
            m_savedPlacement.length = sizeof(m_savedPlacement);
            GetWindowPlacement(m_hwnd, &m_savedPlacement);

            if (m_urlEdit) ShowWindow(m_urlEdit, SW_HIDE);
            if (m_vertFilterEdit) ShowWindow(m_vertFilterEdit, SW_HIDE);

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
        }

        LayoutControls();
        InvalidateAllChrome();
    }

private:
    void InvalidateAllChrome() {
        if (!m_hwnd || m_isFullscreen) return;
        m_renderer.ForceFullRepaint();
        if (m_tabs && m_tabs->IsActiveTabNativeStart() && !m_tabs->HasSplitView()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int top_h = m_renderer.TopChromeTotalHeight(false, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
        RECT top_rc{0, 0, rc.right, top_h};
        InvalidateRect(m_hwnd, &top_rc, FALSE);
        const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
        if (left_w > 0) {
            const int rail_top = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale)) : static_cast<int>(std::lround((m_config.compact_mode ? 64.0f : 72.0f) * m_renderer.Metrics().scale));
            RECT left_rc{0, rail_top, left_w, rc.bottom};
            InvalidateRect(m_hwnd, &left_rc, FALSE);
        }
        const int bot_h = 0;
        if (bot_h > 0) {
            RECT bot_rc{0, rc.bottom - bot_h, rc.right, rc.bottom};
            InvalidateRect(m_hwnd, &bot_rc, FALSE);
        }
        if (m_tabs && m_tabs->HasSplitView()) {
            const int dx = m_tabs->SplitDividerX();
            RECT div_rc{dx - 4, top_h, dx + 4, rc.bottom - bot_h};
            InvalidateRect(m_hwnd, &div_rc, FALSE);
        }
    }

    void InvalidateChromeRect(const D2D1_RECT_F& r, int pad = 10) {
        if (!m_hwnd || m_isFullscreen) return;
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        RECT dr{};
        dr.left = std::clamp<LONG>(static_cast<LONG>(std::floor(r.left)) - pad, 0, cr.right);
        dr.top = std::clamp<LONG>(static_cast<LONG>(std::floor(r.top)) - pad, 0, cr.bottom);
        dr.right = std::clamp<LONG>(static_cast<LONG>(std::ceil(r.right)) + pad, dr.left, cr.right);
        dr.bottom = std::clamp<LONG>(static_cast<LONG>(std::ceil(r.bottom)) + pad, dr.top, cr.bottom);
        if (dr.right > dr.left && dr.bottom > dr.top) {
            InvalidateRect(m_hwnd, &dr, FALSE);
        }
    }

    void InvalidateHoverTransition(const HitRegion& prev_hit, const HitRegion& next_hit) {
        if (!m_hwnd || m_isFullscreen) return;
        if (prev_hit.kind != HitKind::None) InvalidateChromeRect(prev_hit.rect, 12);
        if (next_hit.kind != HitKind::None) InvalidateChromeRect(next_hit.rect, 12);
    }

    void InvalidateTabStrip() {
        if (!m_hwnd || m_isFullscreen) return;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        if (m_config.vertical_tabs_enabled) {
            const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
            if (left_w > 0) {
                const int rail_top = static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale));
                RECT rail_rc{0, rail_top, left_w, rc.bottom};
                InvalidateRect(m_hwnd, &rail_rc, FALSE);
            }
        } else {
            const int tab_h = static_cast<int>(std::lround((m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale)) + 2;
            RECT strip_rc{0, 0, rc.right, tab_h};
            InvalidateRect(m_hwnd, &strip_rc, FALSE);
        }
    }

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            m_suppressAutoChange = true;
            SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
        SyncUrlEditVisibility();
            m_suppressAutoChange = false;
        }
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        const float max_hs = m_renderer.MaxTabScrollX(w, m_tabs.get());
        m_tabScrollX = std::clamp(m_tabScrollX, 0.0f, max_hs);
        m_tabScrollTargetX = std::clamp(m_tabScrollTargetX, 0.0f, max_hs);
        const int v_top_h = m_renderer.TopChromeTotalHeight(m_isFullscreen, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
        const int v_bot_h = 0;
        const float max_vs = m_renderer.MaxVerticalTabScrollY(std::max<int>(1, h - v_top_h - v_bot_h), m_tabs.get());
        m_vertTabScrollY = std::clamp(m_vertTabScrollY, 0.0f, max_vs);
        m_vertTabScrollTargetY = std::clamp(m_vertTabScrollTargetY, 0.0f, max_vs);

        if (m_isFullscreen) {
            if (m_tabs) {
                RECT vp{0, 0, w, h};
                m_tabs->ResizeViewport(vp);
            }
            return;
        }

        const float s = m_renderer.Metrics().scale;
        const int edit_h = MeasureEditTextHeight();
        const ChromeLayoutResult lay = m_renderer.ComputeLayout(BuildRenderState(), edit_h);
        if (m_urlEdit) {
            MoveWindow(m_urlEdit,
                       static_cast<int>(std::lround(lay.url_edit.left)),
                       static_cast<int>(std::lround(lay.url_edit.top)),
                       std::max<int>(60, static_cast<int>(std::lround(lay.url_edit.Width()))),
                       std::max<int>(14, static_cast<int>(std::lround(lay.url_edit.Height()))),
                       TRUE);
            SyncUrlEditVisibility();
        }
        const int left_w = lay.left_rail_w;
        if (m_vertFilterEdit) {
            const bool show_vf = m_config.vertical_tabs_enabled && !m_config.sidebar_collapsed &&
                                 left_w >= static_cast<int>(std::lround(140.0f * s));
            if (show_vf) {
                MoveWindow(m_vertFilterEdit,
                           static_cast<int>(std::lround(lay.vert_filter_edit.left)),
                           static_cast<int>(std::lround(lay.vert_filter_edit.top)),
                           std::max<int>(40, static_cast<int>(std::lround(lay.vert_filter_edit.Width()))),
                           std::max<int>(14, static_cast<int>(std::lround(lay.vert_filter_edit.Height()))),
                           TRUE);
                if (!IsWindowVisible(m_vertFilterEdit)) ShowWindow(m_vertFilterEdit, SW_SHOW);
            } else if (IsWindowVisible(m_vertFilterEdit)) {
                ShowWindow(m_vertFilterEdit, SW_HIDE);
            }
        }
        if (m_tabs) {
            RECT vp{
                static_cast<LONG>(std::lround(lay.viewport.left)),
                static_cast<LONG>(std::lround(lay.viewport.top)),
                static_cast<LONG>(std::lround(lay.viewport.right)),
                static_cast<LONG>(std::lround(lay.viewport.bottom))
            };
            m_tabs->ResizeViewport(vp);
        }
        m_renderer.RebuildHitRegions(BuildRenderState());
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK QuickLinkEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) { self->SaveQuickLinkFromPopup(); return 0; }
            if (wp == VK_ESCAPE) { self->HideAddQuickLinkPopup(); return 0; }
            if (wp == VK_TAB) {
                if (self->m_renamingGroupName.empty()) {
                    HWND next = (hwnd == self->m_qlTitleEdit) ? self->m_qlUrlEdit : self->m_qlTitleEdit;
                    if (next) {
                        SetFocus(next);
                        SendMessageW(next, EM_SETSEL, 0, -1);
                    }
                }
                return 0;
            }
        }
        return CallWindowProcW(self->m_origQlEditProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK QuickLinkAddWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
            self->HideAddQuickLinkPopup();
            return 0;
        }
        if (msg == WM_ERASEBKGND) {
            return 1;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float s = self->m_renderer.Metrics().scale;

            FillRect(dc, &rc, self->m_qlBgBrush ? self->m_qlBgBrush : self->m_editBgBrush);

            HGDIOBJ old_pen = SelectObject(dc, self->m_qlBorderPen ? static_cast<HGDIOBJ>(self->m_qlBorderPen) : GetStockObject(DC_PEN));
            HGDIOBJ old_br = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);

            SelectObject(dc, self->m_qlFieldBrush ? self->m_qlFieldBrush : self->m_editBgBrush);
            const int r_px = static_cast<int>(std::lround(10.0f * s));
            RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(78 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(112 * s), r_px, r_px);
            if (self->m_renamingGroupName.empty()) RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(136 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(170 * s), r_px, r_px);
            SelectObject(dc, old_br);
            SelectObject(dc, old_pen);

            SetBkMode(dc, TRANSPARENT);
            HFONT title_font = self->m_qlTitleFont;
            HFONT lbl_font = self->m_qlLabelFont;

            HGDIOBJ old_f = SelectObject(dc, title_font ? title_font : self->m_editFont);
            SetTextColor(dc, RGB(241, 245, 249));
            RECT tr{static_cast<int>(18 * s), static_cast<int>(14 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(36 * s)};
            const wchar_t* hdr_t = !self->m_renamingGroupName.empty() ? L"Rename Tab Group"
                : (self->m_editingBookmarkIndex >= 0 ? L"Edit Bookmark"
                : (self->m_editingQuickLinkIndex >= 0 ? L"Edit Quick Link" : L"Add Start Page Shortcut"));
            DrawTextW(dc, hdr_t, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(dc, lbl_font ? lbl_font : self->m_editFont);
            SetTextColor(dc, RGB(148, 163, 184));
            RECT subr{static_cast<int>(18 * s), static_cast<int>(36 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(54 * s)};
            DrawTextW(dc, !self->m_renamingGroupName.empty() ? L"Update the tab group label  (Enter to save)" : L"Enter details below  (Enter to save)", -1, &subr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SetTextColor(dc, RGB(203, 213, 225));
            RECT l1{static_cast<int>(18 * s), static_cast<int>(58 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(76 * s)};
            DrawTextW(dc, !self->m_renamingGroupName.empty() ? L"Group Name" : L"Name", -1, &l1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            if (self->m_renamingGroupName.empty()) {
                RECT l2{static_cast<int>(18 * s), static_cast<int>(116 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(134 * s)};
                DrawTextW(dc, L"Website URL", -1, &l2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(dc, old_f);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (msg == WM_CTLCOLOREDIT) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(226, 232, 240));
            SetBkColor(dc, RGB(35, 47, 68));
            return reinterpret_cast<LRESULT>(self->m_editBgBrush);
        }
        if (msg == WM_DRAWITEM) {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (dis && (dis->CtlID == kQlSaveBtnId || dis->CtlID == kQlCancelBtnId)) {
                HDC dc = dis->hDC;
                RECT r = dis->rcItem;
                const float s = self->m_renderer.Metrics().scale;
                const bool is_save = (dis->CtlID == kQlSaveBtnId);
                const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

                FillRect(dc, &r, self->m_qlBgBrush ? self->m_qlBgBrush : reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

                const auto pal = GetAccentPalette(self->m_config.accent_color);
                const COLORREF acc_rgb = RGB((pal.rgb >> 16) & 0xFF, (pal.rgb >> 8) & 0xFF, pal.rgb & 0xFF);
                HGDIOBJ old_p = SelectObject(dc, GetStockObject(DC_PEN));
                HGDIOBJ old_b = SelectObject(dc, GetStockObject(DC_BRUSH));
                SetDCBrushColor(dc, is_save ? acc_rgb : (pressed ? RGB(45, 59, 84) : RGB(35, 47, 68)));
                SetDCPenColor(dc, is_save ? acc_rgb : RGB(64, 83, 114));
                const int rad = static_cast<int>(std::lround(10.0f * s));
                RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
                SelectObject(dc, old_b);
                SelectObject(dc, old_p);

                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, is_save ? RGB(11, 15, 23) : RGB(226, 232, 240));
                HGDIOBJ old_f = SelectObject(dc, self->m_editFont);
                const wchar_t* save_lbl = !self->m_renamingGroupName.empty() ? L"Save Name"
                    : (self->m_editingBookmarkIndex >= 0 ? L"Save Bookmark"
                    : (self->m_editingQuickLinkIndex >= 0 ? L"Save Quick Link" : L"Save Shortcut"));
                DrawTextW(dc, is_save ? save_lbl : L"Cancel", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, old_f);
                return TRUE;
            }
        }
        if (msg == WM_COMMAND) {
            if (LOWORD(wp) == kQlSaveBtnId) {
                self->SaveQuickLinkFromPopup();
                return 0;
            }
            if (LOWORD(wp) == kQlCancelBtnId) {
                self->HideAddQuickLinkPopup();
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK HoverPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (msg == WM_PAINT && self) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            SetDCBrushColor(dc, RGB(27, 36, 52));
            FillRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetDCBrushColor(dc, RGB(54, 71, 97));
            FrameRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            HGDIOBJ old_f = SelectObject(dc, self->m_editFont);
            SetTextColor(dc, RGB(203, 213, 225));
            SetBkMode(dc, TRANSPARENT);
            RECT tr{rc.left + 8, rc.top, rc.right - 8, rc.bottom};
            DrawTextW(dc, self->m_hoverPreviewUrl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, old_f);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_SETFOCUS) {
            const LRESULT res = CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            if ((GetKeyState(VK_LBUTTON) & 0x8000) != 0) {
                self->m_urlSelectAllOnMouseUp = true;
            }
            return res;
        }
        if (msg == WM_LBUTTONUP && self->m_urlSelectAllOnMouseUp) {
            self->m_urlSelectAllOnMouseUp = false;
            const LRESULT res = CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
            DWORD sel_start = 0, sel_end = 0;
            SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start), reinterpret_cast<LPARAM>(&sel_end));
            // If user clicked without dragging a custom range, select the entire URL
            if (sel_start == sel_end) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
            }
            return res;
        }
        if (msg == WM_KILLFOCUS) {
            self->m_urlSelectAllOnMouseUp = false;
        }
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1 /*Ctrl+A*/) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            const bool ctrl_down = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wp == VK_BACK || wp == VK_DELETE || wp == VK_LEFT || wp == VK_RIGHT ||
                (ctrl_down && (wp == 'V' || wp == 'X' || wp == 'Z'))) {
                self->m_urlSuppressInline = true;
            }
            if (self->m_autoPopup.IsVisible() && self->m_autoPopup.Count() > 0) {
                if (wp == VK_DOWN) {
                    self->m_autoPopup.MoveSelection(+1);
                    return 0;
                }
                if (wp == VK_UP) {
                    self->m_autoPopup.MoveSelection(-1);
                    return 0;
                }
            }
            if (wp == VK_RETURN && self->m_tabs) {
                if (self->AcceptAutocompleteSelection()) return 0;
                self->HideAutocomplete();
                wchar_t buf[2048]{};
                GetWindowTextW(hwnd, buf, 2048);
                self->m_tabs->NavigateActive(buf);
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->HideAutocomplete();
                self->SyncUrlBarFromActiveTab();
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

    static LRESULT CALLBACK VertFilterEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                self->ActivateFirstFilteredTab();
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->ClearVertTabFilter();
                self->m_renderer.RebuildHitRegions(self->BuildRenderState());
                self->InvalidateAllChrome();
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origVertFilterProc, hwnd, msg, wp, lp);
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
    HWND m_vertFilterEdit = nullptr;
    HWND m_tooltip = nullptr;
    HWND m_hoverPreview = nullptr;
    HWND m_qlAddWnd = nullptr;
    HWND m_qlTitleEdit = nullptr;
    HWND m_qlUrlEdit = nullptr;
    WNDPROC m_origQlEditProc = nullptr;
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origFindProc = nullptr;
    WNDPROC m_origVertFilterProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HBRUSH m_filterBgBrush = nullptr;
    HBRUSH m_hoverBgBrush = nullptr;
    HFONT m_editFont = nullptr;
    UINT m_dpi = 96;

    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_isMinimized = false;
    bool m_clearingBeforeExit = false;
    bool m_updateBannerDismissed = false;
    bool m_skipAutoUpdate = false;
    bool m_autoPinNextExt = false;
    bool m_savedExtsRestored = false;
    int m_savedExtsRestoring = 0;
    bool m_extensionsWokenOnStartup = false;
    mutable uint64_t m_cachedRamMb = 0;
    bool m_updateInProgress = false;
    int m_updatePercent = 0;
    float m_updateAnimPercent = 0.0f;
    uint64_t m_lastUpdatePushMs = 0;
    std::wstring m_updateStageText;
    std::wstring m_updateErrorText;
    bool m_tabAnimActive = false;
    bool m_autoRefreshTimerActive = false;
    bool m_configDirty = false;
    bool m_lastPermBannerVisible = false;
    bool m_lastAudibleVisible = false;
    size_t m_lastTabCount = 0;
    bool m_loadTimerActive = false;
    bool m_suppressAutoChange = false;
    bool m_urlSelectAllOnMouseUp = false;
    bool m_isDraggingTab = false;
    bool m_isDraggingSplit = false;
    bool m_lastBlockedBadge = false;
    int m_dragTabIndex = -1;
    float m_dragStartX = 0.0f;
    float m_dragStartY = 0.0f;
    float m_dragPointerX = 0.0f;
    float m_dragPointerY = 0.0f;
    float m_dragGrabOffsetX = 0.0f;
    float m_dragGrabOffsetY = 0.0f;
    double m_lastDragPaintSec = 0.0;
    bool m_dragNeedsFlush = false;
    bool m_lastShowDetachCue = false;
    bool m_dragTimerPrecisionActive = false;
    UINT m_tabAnimIntervalMs = 0;
    int m_monitorHz = 60;
    double m_lastHoverHitSec = 0.0;
    mutable std::string m_cachedUpdateTagSrc;
    mutable std::wstring m_cachedUpdateTagW;
    mutable std::string m_cachedSearchEngineId;
    mutable std::wstring m_cachedSearchEngineNameW;
    mutable std::wstring m_cachedSecUrlW;
    mutable UrlSecurityKind m_cachedSecKind = UrlSecurityKind::Internal;
    float m_tabScrollX = 0.0f;
    float m_tabScrollTargetX = 0.0f;
    float m_vertTabScrollY = 0.0f;
    float m_vertTabScrollTargetY = 0.0f;
    float m_sidebarAnimW = 0.0f;
    std::wstring m_vertTabFilter;
    RuntimeScanReport m_runtimeReport;
    bool m_runtimeOpInProgress = false;
    std::string m_settingsCatTarget;
    uint64_t m_settingsCatSeq = 0;
    NavProgressState m_navAnim{};
    double m_lastLoadAnimSec = 0.0;
    double m_lastTabAnimSec = 0.0;

    LONG m_savedStyle = 0;
    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};

    ChromeRenderer m_renderer;
    AppMenuPopup m_appMenu;
    AutocompletePopup m_autoPopup;
    TabHoverCardPopup m_tabHoverCard;
    ToastPopup m_toast;
    DarkContextMenuPopup m_ctxMenu;
    QuickSwitcherPopup m_quickSwitcher;
    MruStripPopup m_mruStrip;
    int m_dragBookmarkIndex = -1;
    bool m_isDraggingBookmark = false;
    int m_editingBookmarkIndex = -1;
    int m_editingQuickLinkIndex = -1;
    std::wstring m_renamingGroupName;
    int m_dragQuickLinkIndex = -1;
    bool m_isDraggingQuickLink = false;
    float m_dragQlPointerX = 0.0f;
    float m_dragQlPointerY = 0.0f;
    float m_dragQlGrabOffsetX = 0.0f;
    float m_dragQlGrabOffsetY = 0.0f;
    mutable std::wstring m_cachedPermUrlW;
    mutable size_t m_cachedPermCount = 0;
    mutable bool m_cachedSiteHasPerms = false;
    bool m_urlSuppressInline = false;
    bool m_lastShowZoomPill = false;
    UiSoundEngine m_sounds;
    AppConfig& m_config;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    HBRUSH m_qlBgBrush = nullptr;
    HBRUSH m_qlFieldBrush = nullptr;
    HPEN m_qlBorderPen = nullptr;
    HFONT m_qlTitleFont = nullptr;
    HFONT m_qlLabelFont = nullptr;
    mutable std::vector<AutocompleteCandidate> m_autoPoolCache;
    mutable size_t m_autoPoolQlCount = 0;
    mutable size_t m_autoPoolBmCount = 0;
    mutable size_t m_autoPoolHistCount = 0;
    mutable bool m_autoPoolDirty = true;
    std::unique_ptr<TabManager> m_tabs;
    HitRegion m_hover{};
    HitKind m_pressedKind = HitKind::None;
    int m_pressedIndex = -1;
    HitKind m_suppressToggleKind = HitKind::None;
    int m_suppressToggleIndex = -1;

    UpdateCheckResult m_lastUpdate;
    std::wstring m_bannerNotice;
    std::wstring m_lastTooltip;
    std::wstring m_hoverPreviewUrl;
    std::vector<ExtensionInfo> m_cachedExtensions;
    std::vector<DetectedExtension> m_detectedExtensions;
    std::vector<AutocompleteCandidate> m_autoItems;
    std::vector<PinnedExtBadge> m_pinnedBadges;
    std::vector<QuickLinkIconBadge> m_quickLinkIcons;
    uint64_t m_extIconGen = 1;
    uint64_t m_qlIconGen = 1;
    uint64_t m_suggestGen = 0;
    std::string m_pendingSuggestQuery;
};

int RunAppMessageLoop();

} // namespace browsebai
