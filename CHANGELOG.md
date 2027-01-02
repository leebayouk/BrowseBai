# Changelog

All notable changes to BrowseBai are documented here.

## v4.4.0
- **Critical Bug Fixes** (`src/internal_pages.cpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_events.cpp`, `src/chrome_renderer.hpp/.cpp`):
  - Fixed `browsebai://tasks` live updates not refreshing (renamed `renderPage()` to `render()` to match `SharedBridgeScript`'s `window.__bbUpdate` hook) and added the missing `.ram-strip` / `.ram-card` / `.ram-val` / `.ram-lbl` / `.row-main` OLED KPI styles plus color-coded `.ram-bar` proportion bars.
  - Fixed `ICoreWebView2Settings4` (**Form Autofill** and **Password Autosave**) only applying to the first tab by splitting `ApplyWebViewSettings()` from `ApplyProfileSettingsToTab()` and applying it to every new tab, pooled controller, and live open tab.
  - Fixed Tier 2 `ID2D1HwndRenderTarget` fallback stretching when `ComputeSwapChainTargetHeight()` shrinks the swapchain height: `EnsureRenderTarget(w, h, dcomp_h)` now applies `dcomp_h` strictly to Tier 1 DirectComposition while keeping Tier 2 at full `(w, h)`.
- **Max-Performance GPU, UI-Thread & COM Optimizations** (`src/d2d_shared.hpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_ram.cpp`, `src/browser_window.hpp/.cpp`, `src/window_async.cpp`, `src/window_actions.cpp`, `src/window_input.cpp`, `src/app_menu.cpp`, `src/ui_popups_menus.cpp`, `src/core_logic.hpp`, `src/core_shield.cpp`):
  - Enabled `D3D11_CREATE_DEVICE_SINGLETHREADED` (zero D3D11 mutex overhead on UI-thread Direct2D draws) and `IDXGIDevice1::SetMaximumFrameLatency(1)` for lower input-to-photon latency.
  - Offloaded `RefreshTabRamAttributionAsync()` `OpenProcess`/`K32GetProcessMemoryInfo` syscalls onto `GlobalBgWorker()` via `WM_APP_TAB_RAM_READY` + `ApplyTabRamResults()`, and converted all remaining synchronous `RefreshCachedRamMb()` calls to `RefreshCachedRamMbAsync()`.
  - Scoped `ApplyAdShieldFilters()` per Meta domain (`ClassifyMetaFilterDomain`: Instagram vs Facebook vs Messenger), cutting COM filter registration IPC calls by ~67% per Meta tab.
  - Switched `WM_LBUTTONDOWN` press feedback to surgical `InvalidateChromeRect()`, added `InvalidateNavBar()` for URL bar focus/killfocus (avoiding full Start Page repaints), and cached `HCURSOR` handles in `WM_SETCURSOR` across main window, App Menu, and Find Bar.
- Expanded pure-logic C++20 unit tests to 366 suites (verified under Release and ASan/UBSan).

## v4.3.0
- **Core Performance, VRAM & Engine Optimizations** (`src/chrome_renderer.hpp/.cpp`, `src/chrome_renderer_hits.cpp`, `src/core_ui_math.hpp/.cpp`, `src/core_shield.cpp`, `src/tab_manager.cpp`, `src/tab_manager_ram.cpp`, `src/window_input.cpp`):
  - **Dynamic DirectComposition Swapchain Height (`ComputeSwapChainTargetHeight`):** Sizes the GPU swapchain strictly to `(width x top_chrome_h)` on horizontal web tabs instead of full window height (cutting chrome swapchain VRAM by up to ~95%, e.g. 16.6 MB -> 0.86 MB at 1080p) and releases the swapchain completely on minimize.
  - **Fixed Ultra-Light Mode Engine Activation:** Wired `SharedWebViewEnvState::ultralight` from `m_config.memory_mode` before `StartSharedWebViewEnvAttempt()` so Ultra-Light's 64 MB disk cache, 16 MB media cache, `--renderer-process-limit=6`, and prerender blocking actually activate.
  - **Stronger Chromium Background Throttling:** Enabled `UseEcoQoSForBackgroundProcess`, `IntensiveWakeUpThrottling`, and `QuickIntensiveWakeUpThrottlingAfterLoading`, disabled background `MediaRouter`/`DialMediaRouteProvider` discovery, and disabled `Prerender2`/`SpeculationRulesPrefetchFuture` in Ultra-Light mode.
  - **Instant Fullscreen-Game RAM Release:** Added `TabManager::SoftSuspendBackgroundTabsNow()` triggered immediately alongside GPU/host trimming whenever an external fullscreen D3D app or game launches.
  - **Zero UI-Thread Stutters:** Offloaded named-profile saves onto `GlobalConfigWorker()` with generation guards (`SaveProfileLocalDataIfLatest`), cached `FindExtensionLaunchInfo()` per extension ID (`m_extLaunchCache`), replaced remaining synchronous `QueryCombinedJobRamBytes()` calls in `window_actions.cpp` with async updates, skipped redundant 30s host checks while minimized, and reused `m_pinnedIdxScratch` in vertical tab hit-testing.
- **New Features & Multi-Window Profile Isolation** (`src/config.hpp/.cpp`, `src/main.cpp`, `src/browser_window.hpp/.cpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_events.cpp`, `src/tab_manager_downloads.cpp`, `src/window_actions.cpp`, `src/internal_pages.hpp/.cpp`, `src/ui_popups.hpp`):
  - **Shared Multi-Window Profile Store + Per-Profile History & Download Folder:** Named profiles now share live `ProfileLocalData` across multiple windows of the same profile and isolate bookmarks, browsing history, session tabs, and optional custom download folders under `Profiles/<name>/profile_data.ini`.
  - **Cross-Window & Cross-Profile Quick Switcher (`Ctrl+K`):** Search and jump directly to tabs in any open BrowseBai window or profile (`CollectAllOpenWindowTabs` / `FocusWindowAndTab`).
  - **Native Windows Taskbar Download Progress (`ITaskbarList3`):** Displays live green/amber download progress directly on the BrowseBai taskbar icon (`ComputeTaskbarDownloadProgress`) with 0% idle overhead.
  - **Settings Controls:** Exposed **Max Live Tabs (LRU Cap)** (`Off / 6 / 10 / 16`) and **Heavy-Tab Auto-Sleep** (`Off / 200 MB / 300 MB / 500 MB`, plus live tab MB display in tab hover cards) under **Settings -> Performance**, and **Form Autofill** + **Password Autosave** (`ICoreWebView2Settings4`) under **Settings -> Privacy**.
- **Dead-Code Removal** (`src/window_dialogs.hpp/.cpp`, `src/tab_manager_flyouts.cpp`):
  - Removed 4 orphaned dialog/clipboard helpers (`BrowseSaveBackup`, `BrowseOpenBackup`, `BrowseSaveFile`, `CopyPngBytesToClipboard`), unused `wincodec.h` include in `window_dialogs.cpp`, and dead flyout action strings.
- Expanded pure-logic C++20 unit tests to 364 suites (verified under Release and ASan/UBSan).

## v4.2.4
- **Fixed Closed Tabs Reappearing After Closing App or Shutting Down PC** (`src/tab_manager.hpp/.cpp`, `src/tab_manager_downloads.cpp`, `src/tab_manager_events.cpp`, `src/browser_window.hpp/.cpp`, `src/window_input.cpp`, `src/config.hpp/.cpp`):
  - Fixed the root cause in `TabManager::SaveSessionTabs()` + `FlushConfigSave()`: closing all tabs cleared `session_tabs` in memory without setting `m_configDirty = true`, so `WM_CLOSE` skipped writing `config.ini` when no other setting or history entry had changed. `SaveSessionTabs()` now marks config dirty whenever `session_tabs` changes, and `WM_CLOSE` / `WM_ENDSESSION` force-flushes the final save (`FlushConfigSave(true, true)`).
  - Added `WM_QUERYENDSESSION` and `WM_ENDSESSION` handlers so direct Windows shutdown/restart saves the latest open/closed tab state synchronously instead of terminating without saving.
  - Added debounced incremental session syncing (`SyncSessionTabsDebounced()`) on tab close, close-others/right/duplicates, pin toggle, and navigation so disk stays in sync within 500ms.
  - Added monotonic save generations (`NextConfigSaveGen()` / `SaveConfigIfLatest()`) so queued older async snapshots in `GlobalConfigWorker()` can never overwrite a newer synchronous save, plus `FlushFileBuffers()` before atomic `MoveFileExW(..., MOVEFILE_WRITE_THROUGH)` for power-off durability.
- **Startup & Multi-Window Close Optimizations** (`src/main.cpp`, `src/browser_window.cpp`, `src/tab_manager.cpp`):
  - Eliminated a 1.5s UI freeze when closing secondary or profile windows by only waiting on WebView2's browser process (capped to 800ms) when the final `TabManager` instance closes.
  - Moved `SyncPinnedTaskbarShortcuts()`, `RegisterTaskbarJumpList()`, and async `CleanupOldUpdateFiles()` after `OpenInProcessWindow()` so the window paints immediately on cold launch, and switched initial RAM measurement in `BrowserWindow::Create()` to `RefreshCachedRamMbAsync()`.
- Expanded pure-logic C++20 unit tests to 359 suites (verified under Release and ASan/UBSan).

## v4.2.3
- **Fixed Meta Seen Blocker & YouTube Ad Guard Not Executing (`src/tab_manager_events.cpp`):**
  - Restored the missing closing `})();` at the end of `helper_script` in `TabManager::WireNavigationEvents()`, which had caused a V8 `SyntaxError: Unexpected end of input` since the v4.0.3 cleanup and prevented the native Facebook/Instagram Stories Seen Blocker, Messenger Read Receipts/Typing Blocker, YouTube Ad Guard, and hover-link preconnect from running.
  - Audited every injected JS IIFE across all `src/tab_manager*.cpp` files to confirm valid closures.

## v4.2.2
- **Fixed Native Facebook Stories Seen Blocker** (`src/tab_manager_events.cpp`, `src/core_logic.hpp`, `src/core_shield.cpp`):
  - Fixed the `media_id` false-bypass bug where Facebook Story GraphQL mutations containing `media_id` in their variables were misclassified by `isSendPayload()` as outgoing DM uploads and allowed through; story-seen blocking now evaluates before `isSendPayload()`.
  - Added `X-FB-Friendly-Name` header interception in both `fetch()` (`init.headers` and `Request.headers`) and `XMLHttpRequest.prototype.setRequestHeader()`, URL-decoding of form payloads, and expanded Facebook Story mutation coverage (`StoriesUpdateSeenStateMutation`, `StoriesReaderUpdateSeenStateMutation`, `stories_update_seen_state`, `StoriesBucketMarkReadMutation`, `StoryCardSeenMutation`, `StoriesSuspenseSeenState`, `StoriesViewerSeenState`, `MarkStoryAsSeen`).
  - Removed leftover dead Facebook Story Downloader response cloning (`r.clone().text()` / XHR `load` up to 3 MB per `/api/graphql` request), reducing RAM and CPU usage while browsing Facebook.
- **Per-Profile Bookmarks & Profile Deletion Fixes** (`src/browser_window.hpp/.cpp`, `src/browser_window_icons.cpp`, `src/window_actions.cpp`, `src/window_async.cpp`, `src/window_input.cpp`, `src/config.hpp/.cpp`):
  - Unified all remaining Bookmark Bar, autocomplete, Quick Switcher, edit/delete, drag-reorder, and import/export paths onto `ActiveBookmarks()` + `SaveActiveBookmarks()` so named profiles never read or mutate the Default profile's bookmarks.
  - Added `DeleteProfileLocalData()` and accent cleanup in `delete_profile` so deleting a profile removes its `Profiles/<name>` folder and `profile_accent` entry cleanly.
- Expanded pure-logic C++20 unit tests to 357 suites (verified under Release and ASan/UBSan).

## v4.2.1
- **Audit Bug Fixes & Dead-Code Cleanup** (`src/browser_window.hpp/.cpp`, `src/browser_window_icons.cpp`, `src/window_actions.cpp`, `src/window_async.cpp`, `src/window_input.cpp`, `src/chrome_renderer_hits.cpp`, `src/tab_manager_events.cpp`, `src/tab_manager_flyouts.cpp`):
  - Fixed omnibox right-click menu hiding `m_urlEdit` on focus loss (`m_urlCtxMenuOpen`), restored edit focus after Cut/Copy/Paste/Select all, and trimmed multi-line clipboard content to the first line via `SanitizePasteAndGoText()`.
  - Unified per-profile accent colors across all 11 remaining UI surfaces (context menus, Find Bar, Toast, App Menu, Autocomplete, Quick Switcher, Tab Hover Card, Quick Link dialog, Crash Recovery, and Extension popups) via `ActiveAccentId()` / `ActiveAccentRgb()`.
  - Fixed closing-tab ghost final-frame clear by forcing a flip-chain repaint when `m_closingTabs` empties.
  - Moved `SetHostEcoQoS(false)` and `StartNetworkChangeMonitor()` out of the hot `NotifyChanged` callback to one-time window startup.
  - Cached `QueryDefaultBrowserStatus()` in `BrowserWindow` so routine snapshot pushes avoid repeated Registry and disk checks.
  - Removed orphaned Quick Switcher `113..118` handlers and dead `WebMessageReceived` preview/gesture/fbstory branches.
- **New Features & WebView2 SDK Upgrade** (`.github/workflows/release.yml`, `README.md`, `src/config.hpp/.cpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_ram.cpp`, `src/tab_manager_downloads.cpp`, `src/updater.hpp/.cpp`, `src/internal_pages.hpp/.cpp`):
  - Bumped pinned `Microsoft.Web.WebView2` NuGet SDK from `1.0.4402.50` to **`1.0.4443.33`**.
  - Added on-demand **Per-Tab RAM Mapping** (`TabManager::RefreshTabRamAttributionAsync()` via `ICoreWebView2Environment13::GetProcessExtendedInfos`) displaying renderer MB badges on each open tab in `browsebai://tasks`.
  - Added **Per-Profile Bookmarks & Session Tabs** stored under `%LOCALAPPDATA%\BrowseBai\Profiles\<name>\profile_data.ini` for named profiles while keeping Default profile 100% backward compatible.
  - Added **Always / Never Site Translate** pills inside the Tools flyout (`GetSiteTranslateRule()`, `set_site_translate`).
  - Added **Apply Verified Updates on Exit** (`apply_update_on_exit` in Settings -> System & Updates, `DownloadAndApplyUpdate(..., stage_for_exit_only)`, and `ApplyStagedUpdateOnExit()` on final window close).
- Expanded pure-logic C++20 unit tests to 355 suites (verified under Release and ASan/UBSan).

## v4.2.0
- **60fps Tab Open & Close Animations** (`src/core_logic.hpp/.cpp`, `src/chrome_renderer.hpp/.cpp`, `src/chrome_renderer_hits.cpp`, `src/chrome_renderer_tabs.cpp`, `src/window_input.cpp`):
  - Added smooth 60fps cubic ease-out width expansion (`ComputeTabOpenWidthScale`) for newly opened tabs, smooth sliding for the `+` New Tab button (`m_newTabBtnAnimX`), and an accent ring pop (`TriggerNewTabPop`) on `+` click or `Ctrl+T`.
  - Added smooth 60fps shrink-and-fade ghost animation (`ComputeTabCloseShrinkScale`) when closing horizontal or vertical tabs while immediately releasing the tab's WebView2 controller.
- **Smarter Isolated Profiles & Quick Accent Submenu** (`src/main.cpp`, `src/browser_window.hpp/.cpp`, `src/window_actions.cpp`, `src/window_input.cpp`, `src/config.hpp/.cpp`):
  - Selecting an already-open profile in the toolbar switcher focuses its existing window (`FocusProfileWindow`) instead of spawning a duplicate, with an explicit **New Window (This Profile)** option and `Ctrl+Shift+M` shortcut.
  - Added per-profile accent color overrides (`profile_accent=<name>=<accent>`) and an in-place **Accent Color** submenu (plus **Reset to Default**) directly inside the toolbar profile switcher.
- **Task Manager, Translator, Seen Blocker & Omnibox Upgrades** (`src/tab_manager.hpp`, `src/tab_manager_ram.cpp`, `src/tab_manager_events.cpp`, `src/internal_pages.cpp`, `src/browser_window.cpp`):
  - Added one-click **Discard** (`TabManager::DiscardTab`) next to background tabs in `browsebai://tasks`.
  - Added per-site auto-translate rules (`tr_always` / `tr_never` via `ShouldAutoTranslateHost`), an active Meta Seen Blocker accent dot on the omnibox Shield icon, and a native **Paste and go** item in the address bar right-click menu.
- Expanded pure-logic C++20 unit tests to 351 suites (verified under Release and ASan/UBSan).

## v4.1.4
- **Custom Taskbar Jump List Icons & Pinned Shortcut AppID Sync** (`resources/app.rc.in`, `assets/task_*.ico`, `src/main.cpp`):
  - Embedded 4 custom multi-size `.ico` resources (`102` New tab `+`, `103` New private tab shield, `104` Task Manager gauge, `105` Settings gear) and referenced them by negative resource ID (`-102` .. `-105`) in `RegisterTaskbarJumpList()` so every Jump List task displays its own distinct icon instead of the BrowseBai logo.
  - Added `SyncPinnedTaskbarShortcuts()` on startup to automatically stamp `PKEY_AppUserModel_ID = leebayouk.BrowseBai` onto any existing pinned `BrowseBai.exe` taskbar `.lnk` shortcut so pinned and running icons stay merged.

## v4.1.3
- **Unified Windows Taskbar Icon & Jump List** (`src/main.cpp`, `src/browser_window.hpp/.cpp`, `src/window_input.cpp`, `src/core_logic.hpp/.cpp`, `CMakeLists.txt`):
  - Bound every browser window's `IPropertyStore` (`PKEY_AppUserModel_ID`, `PKEY_AppUserModel_RelaunchCommand`, `PKEY_AppUserModel_RelaunchDisplayNameResource`, `PKEY_AppUserModel_RelaunchIconResource`) to `leebayouk.BrowseBai` (and cleared it on `WM_DESTROY`) so pinned taskbar shortcuts and running windows merge cleanly into one single taskbar button.
  - Registered a native Windows Taskbar Jump List (`ICustomDestinationList`) on right-click with **New tab** (`--new-tab`), **New private tab** (`--new-private-tab`), **BrowseBai Task Manager** (`--tasks`), and **Settings** (`--settings`), wired for both cold launches and single-instance `WM_COPYDATA` handoff.
- Added `ParseJumpListCommandArg()` unit test suite (347 active C++20 suites passing).

## v4.1.2
- **Toolbar & Auto-Hide Bug Fixes** (`src/window_actions.cpp`, `src/browser_window.cpp`, `src/window_input.cpp`):
  - Added immediate `InvalidateAllChrome()` in `toggle_boost_mode` so the toolbar Boost indicator and merged mini RAM/Boost pill repaint immediately on click or middle-click.
  - Synced `m_lastDownloadsBtnVisible` and `LayoutControls()` on download start/completion (`HandleDownloadEvent`) and when the 5-second done badge expires (`kDownloadBadgeTimerId`) so the auto-hidden Downloads icon appears before flyout anchoring and hides immediately when done.
- **README, Preview & App Descriptions Polish** (`README.md`, `docs/assets/preview.png`, `src/internal_pages.cpp`, `resources/app.rc.in`, `resources/app.manifest`):
  - Added a clean True OLED Ultra-Compact UI preview banner (`docs/assets/preview.png`) and redesigned `README.md` with a concise pillar summary table and feature breakdown.
  - Polished the in-app **Settings -> About** description and Windows executable metadata to match the streamlined v4.1 architecture.

## v4.1.1
- **Zero-Allocation Hot-Path Paint Optimizations** (`src/chrome_renderer.hpp`, `src/chrome_renderer.cpp`, `src/chrome_renderer_tabs.cpp`):
  - Eliminated 4 per-frame heap allocations and 2 UTF-8/UTF-16 conversions when painting the unfocused omnibox by caching `m_cachedRawUrlText` + `m_cachedUrlDomainOnly`.
  - Eliminated per-frame `std::string` / `Utf8ToWide()` allocations on the toolbar Profile Switcher pill by caching `m_cachedProfileNameSrc` -> `m_cachedProfileNameW`.
- **Broken UI & Dead Code Cleanup** (`src/internal_pages.cpp`, `src/tab_manager.hpp`, `src/chrome_renderer.hpp`, `src/core_logic.hpp/.cpp`, `src/core_ui_math.hpp/.cpp`):
  - Removed the orphaned "Address Bar Search Keywords" Settings row (`add_search_keyword` had no backend handler after v4.0.3).
  - Removed dead `"media"` / `"shortcuts"` flyout kinds, unused `.subtabs` CSS, and dead `BMTAB` JS state from `BuildToolbarFlyoutHtml()`.
  - Removed dead fields (`BrowserTab::next_refresh_ms`, `ChromeRenderer::m_scratchSub`) and 7 dead pure-logic functions left over from removed features (`ResolveSplitPaneUrl`, `ComputeSplitRatioFromPointer`, `IsStartBgSnowEnabled`, `SelectLruEvictionIndex`, `SanitizeDownloadFilename`, `IsValidBackupFileContent`, `FormatShieldPillLabel`).
- Verified 346 active pure-logic C++20 unit test suites under Release and ASan/UBSan.

## v4.1.0
- **Ultra-Compact Mode & Merged Performance Pill** (`src/chrome_layout.hpp/.cpp`, `src/chrome_renderer.cpp`, `src/chrome_renderer_hits.cpp`, `src/chrome_renderer_tabs.cpp`, `src/window_input.cpp`):
  - Trimmed horizontal Compact Mode from 64px to **56px** (26px tab strip + 30px nav bar), vertical-tabs Compact Mode to **32px**, and compact toolbar buttons from 30dp to **26dp**.
  - Merged the separate Boost and RAM badges into one compact 76dp pill in Compact Mode (left-click opens `browsebai://tasks`, right-click trims RAM, middle-click toggles Boost Mode with an inline emerald bolt indicator), reclaiming >100dp of omnibox width.
- **Minimalist Progressive Toolbar & Start-Page Bookmarks Bar** (`src/core_logic.hpp/.cpp`, `src/config.hpp/.cpp`, `src/chrome_renderer_tabs.cpp`, `src/browser_window.hpp/.cpp`, `src/window_actions.cpp`, `src/internal_pages.hpp/.cpp`):
  - Added **Clean Domain-Only Address Bar** (`FormatIdleOmniboxUrl`) showing only the clean host when idle and expanding to the full URL on hover or click.
  - Auto-hides the Forward button whenever `can_go_forward` is false, plus Settings toggles to hide the Home button and auto-hide the Downloads icon when idle.
  - Added 3-way **Bookmarks Bar** mode (`Hidden`, `Start Page`, `Always`) so bookmarks can appear automatically on the Native Start Page and disappear on web pages.
- **Idle CPU & Memory Optimizations** (`src/browser_window.hpp/.cpp`, `src/window_input.cpp`, `src/tab_manager.hpp`, `src/tab_manager_ram.cpp`, `src/internal_pages.cpp`):
  - Adaptive RAM polling (`ComputeRamPollIntervalMs`): 5s in Boost Mode, 8s active, 25s when unfocused, and paused when minimized.
  - Cleared `tab.favicon.bgra` and evicted GPU favicon bitmaps (`ChromeRenderer::EvictTabFavicon`) whenever `DiscardTabController()` tears down a sleeping tab.
  - Stripped 7 unused SVG icons from `FLY_ICO` and dead Read Later subtabs from the Bookmarks flyout, and synced `README.md` to the streamlined v4.1.0 architecture.
- Expanded pure-logic C++20 unit tests to 354 suites.

## v4.0.3
- **Deep Minimalist Debloat & Dead-Code Cleanup** (5251 lines and 4 standalone files removed across `src/`):
  - Deleted `src/mru_strip_popup.hpp/.cpp` (keeping direct `Ctrl+Tab` / `Ctrl+Shift+Tab` switching via `CycleMruTab()`) and `src/runtime_check.hpp/.cpp` (6-point PC runtime scanner), and removed unused Media Foundation link libraries (`mfplat`, `mfreadwrite`, `mfuuid`) from `CMakeLists.txt`.
  - Stripped niche injected page scripts and overlays: Facebook Story Downloader, Mouse Gestures, Reader Mode, Native Site Dark Mode, Copy & Paste Unlock, Media Speed & Volume Boost (`media` flyout), Shift+Click Link Preview Modal, Start Page ambient particle effects, Reading List, Tab Auto-Refresh, Split View, Tab Groups, Screenshot & Save as PDF, Shortcuts Cheat Sheet flyout, Custom Search Keywords UI, Config Backup Export/Import, and orphaned/superseded helper functions.
  - Preserved **Meta / Social Seen Blocker** and **Built-in Page Translator** fully intact alongside Isolated Profiles, the active RAM & EcoQoS engine, and the Settings About section.
- Audited and updated pure-logic C++20 unit tests (349 active suites passing under Release and ASan/UBSan).

## v4.0.2
- **Settings About Section** (`src/internal_pages.cpp`):
  - Added a dedicated **About** tab in `browsebai://settings` featuring the live version badge, a description of who built BrowseBai (**leebayouk & Gemini**), an overview of how the browser is built (C++20, Win32, D3D11/DirectComposition, single-process multi-profile WebView2, and GitHub Actions CI), and quick links to the GitHub repository and releases.
- Expanded pure-logic C++20 unit tests to 418 suites.

## v4.0.1
- **Fix Frozen Navigation Loading Progress Bar** (`src/window_input.cpp`, `src/browser_window.cpp`, `src/core_logic.hpp`, `src/core_ui_math.cpp`):
  - Fixed `kLoadAnimTimerId` skipping `InvalidateLoadingProgressBar()` on the final fade-out tick when `StepNavProgress()` returned `false`, which left the blue progress bar stuck on screen after a page finished loading.
  - Added `ShouldInvalidateLoadingBar()`, forced a 2-frame flip-chain repaint (`m_renderer.ForceFullRepaint()`) when the bar clears so both DXGI swapchain buffers stay clean, reset `m_navAnim` on window minimize, and added an `InvalidateAllChrome()` fallback if the cached nav-bar rect is empty.
- Expanded pure-logic C++20 unit tests to 417 suites.

## v4.0.0
- **Window-Level Isolated Profiles (Zero Extra Browser Processes)** (`src/core_logic.hpp/.cpp`, `src/config.hpp/.cpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_events.cpp`, `src/tab_manager_flyouts.cpp`, `src/browser_window.hpp/.cpp`, `src/main.cpp`, `src/app_menu.hpp/.cpp`, `src/internal_pages.hpp/.cpp`, `src/window_actions.cpp`):
  - Unified all WebView2 controller creation paths through `TabManager::CreateControllerForProfile()` using `ICoreWebView2Environment10::CreateCoreWebView2ControllerOptions` + `put_ProfileName()` so multiple isolated profiles share a single WebView2 environment and browser process with isolated cookies, logins, caches, and site data.
  - Added `NormalizeProfileName()`, `IsDefaultProfileName()`, and `FormatProfileWindowTitle()` enforcing WebView2's strict ASCII profile-name rules.
  - Persisted named profiles in `config.ini` (`profile=<name>`, up to 12 profiles), blocked cross-profile tab drag-merging in `FindTabDropTargetWindow()`, added active profile labels in the window title and App Menu footer, and wired `ICoreWebView2Profile8::Delete()` via `TabManager::DeleteCurrentProfile()`.
  - Added an **Isolated Profiles** card in **Settings -> General** to create, open, and remove isolated profile windows in one click.
- **Compact Toolbar Profile Switcher Pill** (`src/chrome_layout.hpp/.cpp`, `src/chrome_renderer.hpp`, `src/chrome_renderer.cpp`, `src/chrome_renderer_hits.cpp`, `src/chrome_renderer_tabs.cpp`, `src/browser_window.hpp/.cpp`, `src/window_input.cpp`):
  - Added `HitKind::ProfileSwitcher` right next to the App Menu: renders as a clean 30px avatar button on the Default profile and expands into a compact accent-bordered profile pill (`52..92dp`) when running a named profile.
  - Clicking opens a native dark profile menu to launch Default or any saved profile window, open an InPrivate tab, or jump straight to **Manage Profiles...**.
- Expanded pure-logic C++20 unit tests to 416 suites.

## v3.9.3
- **Live RAM Engine Upgrades** (`src/core_logic.hpp/.cpp`, `src/browser_window.hpp/.cpp`, `src/window_input.cpp`, `src/window_actions.cpp`):
  - Extended `ShouldApplyLowMemTargetToBgTab()` to apply `MemoryUsageTargetLevel::LOW` to all non-audible, non-suspended background tabs immediately on tab switch (keeping scripts alive until idle `TrySuspend()` kicks in).
  - Added a 5-second visible RAM polling timer (`kRamPollTimerId`, paused automatically when minimized) plus a 1.5-second post-close/trim burst refresh (`kRamBurstTimerId`) so the toolbar RAM readout reflects real drops promptly.
  - Wired `m_renderer.TrimCaches()` and `TrimSharedGpuMemory()` into manual `trim_ram_now` / `discard_all_bg` alongside host working-set trimming.
  - Added live RAM badge tooltips (`FormatRamBadgeTooltip()`) showing current MB, open tab count, and sleeping tab count on hover.
- **UI Polish** (`src/chrome_renderer.hpp`, `src/chrome_renderer_tabs.cpp`, `src/app_menu.cpp`, `src/ui_popups.cpp`, `src/ui_popups_menus.cpp`):
  - Added smooth `m_hoverAlpha` fade to inactive tab close (`×`) buttons and a 650ms emerald pulse flash (`kRamFlashTimerId`) on the RAM badge when trimming RAM.
  - Brightened the Omnibox search lens icon with the active accent color when focused.
  - Added a subtle 1px top specular highlight across `AppMenuPopup`, `TabHoverCardPopup`, `DarkContextMenuPopup`, and `QuickSwitcherPopup`.
  - Added automatic background host working-set and GPU/D2D cache trimming when system RAM reaches 88%+ (`ShouldAutoTrimHostUnderRamPressure()`, 3-minute cooldown, skipped in Boost Mode).
  - Added a one-click `Balanced` / `Ultralight` Memory Mode toggle inside the Tools flyout Performance section (`src/internal_pages.cpp`, `src/window_actions.cpp`).
  - Enabled WebView2 IPC snapshot coalescing (`PushSnapshotToInternalTabs(bool force = false)`) with a 160ms trailing flush timer (`TabManager::kSnapshotFlushTimerId`) so burst updates never drop the final state.
  - Surfaced `Low Mem` and `Pinned (Low Mem)` status pills on `TabHoverCardPopup`, and unified vertical/pinned tab eased hover and mute pill polish (`src/chrome_renderer_tabs.cpp`).
  - Added automatic fullscreen app EcoQoS (`SHQueryUserNotificationState`, `ShouldPauseForExternalFullscreen()`) to pause Start Page effects, drop background tabs to `LOW`, and enable host EcoQoS while another fullscreen app or game runs.
  - Added LRU live-tab cap (`max_live_tabs = 10`, configurable 0 or 4..32) to auto-discard the oldest eligible idle tab when opening/waking new tabs.
  - Upgraded `browsebai://tasks` with `Low Mem` tab badges, live/sleeping/discarded summary counters, and highest-RAM-first process sorting.
  - Added a 60fps rotating accent favicon loading ring on loading tabs (horizontal and vertical), a hover-only one-click Copy URL button inside the Omnibox (`HitKind::CopyUrl`), and clickable/Tab-cycled filter chips (`All`, `Audio`, `Sleeping`, `Bookmarks`) in Quick Switcher (`Ctrl+K`).
- Expanded pure-logic C++20 unit tests to 412 suites.

## v3.9.2
- **DXGI Flip-Model Dirty-Rect Contract Fix** (`src/chrome_renderer.cpp`):
  - Updated `Present1()` to submit `draw_arr` (the actual union rect updated in the back buffer) as `pDirtyRects` while continuing to save `present_arr` into `m_prevDirtyRect` for the next frame, keeping 2-buffer incremental presents aligned with Microsoft's DXGI flip-model contract.
- **WebView2 Memory Target & Suspend/Resume Ordering** (`src/tab_manager.cpp`, `src/tab_manager_ram.cpp`, `src/tab_manager_events.cpp`):
  - Removed the ignored pre-`Resume()` `put_MemoryUsageTargetLevel(NORMAL)` call in `PreResumeTabById()` and only reset `low_mem_target = false` after `Resume()` succeeds.
  - Skipped redundant `put_MemoryUsageTargetLevel()` COM calls in `ActivateTab()` when a tab was just resumed or already at `NORMAL`, and in `SetWindowMinimized()` when `low_mem_target` already matches the target state.
  - Preserved `low_mem_target = already_preconfigured` in `AttachWebViewToTab()` so recycled pooled controllers attached to background tabs stay accurately tracked.
- **Memory & CPU Cleanup** (`src/chrome_renderer.cpp`, `src/chrome_renderer_start.cpp`, `src/tab_manager_events.cpp`, `src/runtime_check.cpp`):
  - Added `shrink_to_fit()` after clearing `m_pendingWallpaperPbgra` and `m_startSnowParticles` (on disable/reset/minimize), cleared `m_loadedWallpaperPath` in `ReleaseStartWallpaper()`, and cleared `m_qlAnimPos` inside `TrimCaches()`.
  - Removed the unused duplicate `CopyTextToClipboard()` from `src/tab_manager_events.cpp` (which had an unchecked `SetClipboardData()` path).
  - Disconnected YouTube Ad Guard's `MutationObserver` and canceled pending `requestAnimationFrame` when disabled (reconnecting cleanly on re-enable), and gated the Extension Store observer's `getElementById()` check to detail pages or URL changes.
  - Updated the RuntimeCheck WinHTTP User-Agent string from `3.2` to `3.9`.

## v3.9.1
- **Live RAM Badge Real-Time Repaint & Startup Sync** (`src/window_async.cpp`):
  - Fixed `WM_APP_RAM_READY` updating `m_cachedRamMb` without repainting the toolbar RAM readout; now triggers layout on the initial `0 -> >0` transition and surgically invalidates only the `HitKind::RamBadge` rect when MB changes.
- **Performance & Memory Management Cleanup** (`src/window_actions.cpp`, `src/tab_manager.hpp`, `src/tab_manager_ram.cpp`, `src/window_input.cpp`):
  - Removed the duplicate synchronous `QueryCombinedJobRamBytes()` call right after `RefreshCachedRamMb()` in `trim_ram_now` / `discard_all_bg`.
  - Extracted `TabManager::DiscardTabController()` to unify Stage 2 idle hard-discard and manual background discard, fixing the missing `low_mem_target = false` reset on idle hard-discard, and synced `low_mem_target = true` in `TrySuspend()` completion callbacks.
  - Added the missing `m_toast.TrimResources()` call when minimizing the window.
- **UI Smoothness & Hygiene** (`src/ui_popups.hpp`, `src/ui_popups.cpp`, `src/chrome_renderer_tabs.cpp`, `src/tab_manager_downloads.cpp`, `src/updater.cpp`):
  - Added smooth 75ms `PopupFadeAnimator` fade-in to `ToastPopup` with proper timer teardown on `Hide()` and destruction.
  - Replaced the last hardcoded slate checkmark color (`0x0B1526`) in the completed-download badge with `m_theme.base_bg` and updated WinHTTP User-Agent strings to `3.9`.

## v3.9.0
- **Toolbar Button Arrangement & Architectural Symmetry** (`src/chrome_layout.hpp/.cpp`, `src/chrome_renderer_hits.cpp`, `src/chrome_renderer_tabs.cpp`):
  - Grouped the **Boost Mode** and **Live RAM** pills into a unified **Performance Capsule** (`status_capsule`) with a crisp 1px inner hairline separator mirroring the left **Navigation Capsule** (`Back`, `Forward`, `Reload`, `Home`), plus subtle 1px top specular highlights on capsules and the recessed Omnibox.
  - Clustered the right-side toolbar logically (`[Pinned Extensions] [Overflow?] [Extensions] [Downloads] [App Menu]`) so extension icons stay right next to the Extensions puzzle button rather than split around Downloads.
  - Reordered the Tools flyout quick-action grid into Row 1 (`Find`, `Reader`, `Split`, `PiP` — reading & view) and Row 2 (`Shot`, `PNG`, `PDF`, `Print` — capture & export), and added inline SVG header icons to `Extensions`, `Shortcuts`, and `Media` so all 7 flyout views have cohesive vector iconography.
- **Silky 60fps Hover Animations & Tactile Micro-Interactions** (`src/window_input.cpp`, `src/chrome_renderer_hits.cpp`, `src/chrome_renderer_tabs.cpp`, `src/internal_pages.cpp`):
  - Fixed a dirty-rect bug in `WM_TIMER` (`kTabAnimTimerId`) where hovering toolbar buttons stepped `m_hoverAlpha` without repainting the hovered nav-bar button; now every toolbar button, capsule item, window control, New Tab button, and bookmark bar item smoothly eases its hover fill/border with surgical dirty-rect invalidation and 0% idle CPU once settled.
  - Added a soft accent focus halo around the focused Omnibox pill and smooth CSS transitions + subtle `:active { transform: scale(.97); }` press feedback across internal pages and flyouts.
- **100% True OLED Stealth Surface Consistency & Code Cleanup** (`src/chrome_renderer.cpp`, `src/app_menu.cpp`, `src/tab_manager_flyouts.cpp`, `src/internal_pages.cpp`, `src/browser_window.cpp`):
  - Fixed the remaining hardcoded Classic Slate clear/fill colors: DirectComposition swapchain clear (`0x0F172A` -> `m_theme.base_bg`), `AppMenuPopup` clear (`0x121824` -> `m_theme.bar_bg`), prompt/update banner brushes, toolbar flyout HWND `WM_ERASEBKGND`, Link Preview header pill buttons/text, and internal page/flyout scrollbar, banner, and progress bar colors.
  - Removed dead `bot_h = 0` block in `BrowserWindow::InvalidateAllChrome()` and stale legacy comments.
- Expanded pure-logic C++20 unit tests to 404 suites.

## v3.8.7
- **Top Toolbar & Flyout Icon Redesign** (`src/chrome_renderer.hpp`, `src/chrome_renderer.cpp`, `src/chrome_renderer_tabs.cpp`, `src/internal_pages.cpp`):
  - Replaced toolbar glyphs with crisp 1.45px rounded-stroke vector icons: cached `m_shieldGeom` silhouette with checkmark for Shield/Tools, notched bookmark ribbon `m_bookmarkGeom`, circular ring + downward arrow for Downloads, continuous single-path `m_puzzleGeom` for Extensions, stylized 3-bar App Menu, rounded HTTPS padlock with keyhole dot, and unified navigation/Home strokes.
  - Added crisp 1.7px stroke inline SVG icons (`FLY_ICO`) across the Tools flyout quick-action strip (`Find`, `Split`, `PiP`, `Reader`, `Shot`, `PNG`, `PDF`, `Print`) and flyout headers (`Bookmarks`, `History`, `Downloads`, `Tools`), and fixed the flyout footer `.ft` background to use `var(--bg)` for seamless OLED Stealth blending.
- **Removed Clean (Copy Clean Link), Notes (Scratchpad), and Spaces (Workspaces)** across UI, shortcuts, context menus, Quick Switcher, config persistence, and snapshot JSON (`src/core_logic.hpp/.cpp`, `src/core_shield.cpp`, `src/config.hpp/.cpp`, `src/internal_pages.hpp/.cpp`, `src/browser_window.hpp/.cpp`, `src/window_actions.cpp`, `src/window_async.cpp`, `src/window_input.cpp`, `src/tab_manager.hpp`, `src/tab_manager_downloads.cpp`, `src/tab_manager_events.cpp`, `src/tab_manager_flyouts.cpp`).
- Updated pure-logic C++20 unit tests (400 suites).

## v3.8.6
- Full-Codebase Audit Fixes & Performance Optimizations:
  - **Synced `low_mem_target` state across all tab memory transitions** (`src/tab_manager_ram.cpp`, `src/tab_manager_events.cpp`): kept `tab->low_mem_target` accurate in `SetWindowMinimized()`, `ToggleNeverSleepForActiveTab()`, `PreResumeTabById()`, and `AttachWebViewToTab()`, and removed the redundant `MemoryUsageTargetLevel::LOW` COM call right before `TrySuspend()` in `SleepTab()`.
  - **Fixed pending flyout resize timer leak** (`src/tab_manager_flyouts.cpp`): killed resize timer `91` alongside auto-hide timer `94` in `CloseExtensionPopup()` before hiding and suspending the pooled flyout.
  - **Fixed settings backup import sync & null guard** (`src/window_actions.cpp`): synced `ApplyAccentColor()`, `ApplyChromeTheme()`, and `m_tabs->ApplyBoostMode()` after restoring a backup, and guarded `m_tabs->PushSnapshotToInternalTabs(true)` against null `m_tabs`.
  - **Fixed `FindBarPopup` destructor fade timer teardown** (`src/ui_popups_menus.cpp`): stopped `m_fade` before destroying the Find Bar HWND so `timeEndPeriod(1)` and timer cleanup match all other fading popups.
  - **Fixed cross-volume file move in runtime check** (`src/runtime_check.cpp`): added `MOVEFILE_COPY_ALLOWED` to `MoveFileExW()`.
  - **Scoped Facebook Story `MutationObserver` to `/stories` routes** (`src/tab_manager_events.cpp`): dynamically attaches `fbObs` only while viewing `/stories` and disconnects it automatically on News Feed and Messenger to avoid idle DOM mutation callbacks.
  - **Removed unused `TabManager::SplitRatio()` declaration** (`src/tab_manager.hpp`).
- Unified **True OLED Stealth / Classic Slate** Theme Across Every Surface (`src/chrome_layout.hpp/.cpp`, `src/chrome_renderer.cpp`, `src/app_menu.hpp/.cpp`, `src/ui_popups.hpp`, `src/ui_popups.cpp`, `src/ui_popups_menus.cpp`, `src/mru_strip_popup.hpp/.cpp`, `src/tab_manager.hpp/.cpp`, `src/tab_manager_events.cpp`, `src/tab_manager_flyouts.cpp`, `src/browser_window.cpp`):
  - Propagated `SetChromeTheme()` to all 8 native popups (`AppMenuPopup`, `AutocompletePopup`, `TabHoverCardPopup`, `ToastPopup`, `DarkContextMenuPopup`, `QuickSwitcherPopup`, `FindBarPopup`, `MruStripPopup`), the Split View divider, the flyout/preview GDI frames, and every WebView2 `DefaultBackgroundColor` via `ResolveWebViewBgRgb()`, eliminating blue-slate flashes and mismatched menus in OLED Stealth mode.
- Expanded pure-logic C++20 unit tests to 400 suites.

## v3.8.5
- Simplified the **Tools** (`shield`) flyout (`src/internal_pages.cpp`):
  - Removed the site shortcuts hero card (`host`, `Quick site & workspace shortcuts`, `Clean`, `Notes`, `Spaces`).
  - Removed the `Auto-Refresh` row (`Off`, `30s`, `1m`, `5m`).
  - Removed the `Video Speed` row (`1x`, `1.25x`, `1.5x`, `2x`).
  - Kept the underlying features intact elsewhere (Bookmarks flyout `Spaces`/`Notes`, Media flyout speed controls, tab context menu Auto-Refresh, and keyboard shortcuts).
- Fixed two MSVC `C4715` missing-return warnings (`src/ui_popups_menus.cpp`):
  - Changed `case WM_TIMER:` fallback `break;` to `return DefWindowProcW(hwnd, msg, wp, lp);` in `DarkContextMenuPopup::WndProc` and `QuickSwitcherPopup::WndProc`.
- Updated and expanded pure-logic C++20 unit tests to 397 suites.

## v3.8.4
- Refined top OLED toolbar styling (`src/chrome_renderer_tabs.cpp`, `src/chrome_layout.cpp`, `src/core_ui_math.hpp/.cpp`):
  - **Active & hovered tabs:** Added a crisp 2px accent top indicator bar on active tabs (purple for InPrivate), sharpened the active tab rim on OLED, and added a subtle border outline on hovered inactive tabs.
  - **Boost Mode pill:** Added a soft emerald outer glow when Boost Mode is active, balanced the bolt-and-label centering for both `Boost` and `Boost On`, and added pressed micro-feedback.
  - **RAM badge:** Added a live color-coded status dot (`ClassifyRamBadgeLevel()`: emerald `<500 MB`, amber `500-999 MB`, rose `>=1000 MB`) with subtle halo, hover border tinting, pressed micro-feedback, and widened the badge to `68dp` so 4-digit MB values never clip.
- Expanded pure-logic C++20 unit tests to 396 suites.

## v3.8.3
- Increased vertical spacing between the Start Page search bar and quick-link cards (`src/core_ui_math.cpp`):
  - Raised `grid_y` from `sb_y + 74dp` to `sb_y + 84dp` (expanding the visual gap below the 44dp search bar from `30dp` to `40dp`) and updated `total_content_h` to `156dp + grid_h` to keep the Start Page centered.

## v3.8.2
- Refined native Start Page vertical and grid spacing (`src/core_ui_math.cpp`):
  - Tightened the gap between the `BrowseBai` logo and search bar (`sb_y = base_y + 72dp`, 21dp visual gap) to remove the extra space left after removing the subtitle.
  - Increased the breathing room between the search bar and the quick-link cards (`grid_y = sb_y + 74dp`, 30dp visual gap) and widened the card grid gap from `10dp` to `12dp`.
- Expanded pure-logic C++20 unit tests to 395 suites.

## v3.8.1
- Cleaned up the native Start Page (`src/chrome_renderer_start.cpp`):
  - Removed the `Ultra-light native web browser` subtitle under the `BrowseBai` logo.
  - Removed the bottom status line under the `Recent Tabs` button.

## v3.8.0
- UI Redesign: **True OLED Stealth + Ambient Start Page** with **OLED Stealth / Classic Slate** Theme Toggle (`src/chrome_layout.hpp/.cpp`, `src/chrome_renderer.hpp/.cpp`, `src/chrome_renderer_tabs.cpp`, `src/chrome_renderer_start.cpp`, `src/chrome_renderer_hits.cpp`, `src/browser_window.hpp/.cpp`, `src/window_actions.cpp`, `src/window_input.cpp`, `src/config.hpp/.cpp`, `src/internal_pages.hpp/.cpp`):
  - Made pitch-black **True OLED Stealth** (`#05070a` base, `#0a0d12` nav bar, `#11161e` elevated pills, `#222934` 1px graphite borders) the default chrome, flyout, and internal-page theme, with `obsidian` as the default Start Page backdrop for fresh installs.
  - Added a live **Chrome Theme** (`OLED Stealth` / `Classic Slate`) toggle in **Settings -> Appearance -> Theme & Layout** that updates Direct2D brushes, fade gradients, Win32 `EDIT` controls, Quick Link popup brushes, toolbar flyouts, and internal `browsebai://` pages immediately without restart.
  - Added an inline **Boost Mode** pill (glowing emerald when HighQoS is active) and live **RAM** readout pill to the top toolbar (auto-collapsing on narrow windows so the URL bar stays spacious). Left-clicking RAM opens `browsebai://tasks`; right-clicking trims background tab RAM immediately.
  - Refined the native Start Page with the `Ultra-light native web browser` subtitle, `[Ctrl + K]` search hint, and a subtle bottom status line showing the active theme, RAM usage, and Privacy Guard status.
- Full-Codebase Audit Fixes:
  - Fixed Direct2D tab text fade-out gradients (`m_brFadeActive`, `m_brFadeHover`, `m_brFadeIdle`) and all hardcoded slate hex colors across tabs, bookmarks bar, vertical sidebar, Start Page cards, and flyout `.qbox`/`.kbd` styles so switching between OLED Stealth and Classic Slate leaves zero mismatched color seams.
  - Added `MOVEFILE_COPY_ALLOWED` to `MoveFileExW()` in `src/extension_store.cpp` when atomically saving cached extension icons across drives.
- Expanded pure-logic C++20 unit tests to 394 suites (all 389 existing suites preserved intact).

## v3.7.13
- Low-Resource Browsing Optimizations:
  - **Split 50 KB `helper_script` into lean core + host-specific/on-demand injectors** (`src/tab_manager.hpp`, `src/tab_manager_events.cpp`, `src/tab_manager_downloads.cpp`): moved the Extension Store button (`IsExtensionStoreHost()`), Facebook Story Downloader (`IsFacebookStoryHost()`, with an early GraphQL buffer), and Page Translator (`EnsureTranslatorScriptOnTab()`) out of `AddScriptToExecuteOnDocumentCreated()`, cutting per-document JS parse overhead by >50%.
  - **Eliminated `setInterval` polling loops** (`src/tab_manager_events.cpp`): replaced the 700ms Store and 900ms Facebook Story `setInterval` loops with SPA `history.pushState`/`replaceState` hooks, `popstate`, and debounced `MutationObserver` triggers so idle tabs stop waking the CPU.
  - **Minimized-window snapshot IPC short-circuit** (`src/tab_manager.cpp`, `src/tab_manager_ram.cpp`): skipped `m_snapshotProvider()` and `SerializeSnapshotJson()` while BrowseBai is minimized or when the toolbar flyout is hidden, flushing dirty internal-page snapshots automatically on restore.
  - **Low memory target for non-audible pinned & RAM-Guard background tabs** (`src/tab_manager.hpp`, `src/tab_manager.cpp`, `src/tab_manager_ram.cpp`): applied `COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW` to non-audible background tabs that cannot be suspended (`ShouldApplyLowMemTargetToBgTab()`), restoring `NORMAL` immediately on activation.
  - **Automatic RAM-pressure scaling** (`src/core_logic.hpp/.cpp`, `src/tab_manager_ram.cpp`, `src/tab_manager.cpp`): queried `GlobalMemoryStatusEx()` in `CheckIdleSuspension()` and `PrewarmPooledController()` to tighten idle suspend thresholds (3 min at >=85% RAM, 1 min at >=90% RAM), evict idle pooled controllers/flyouts, and skip prewarming under high system memory load.
  - **Tighter Ultralight cache caps** (`src/core_shield.cpp`): reduced Ultralight mode caps to 64 MB disk cache and 16 MB media cache while keeping Balanced mode at 100 MB / 32 MB.
- Expanded pure-logic C++20 unit tests to 389 suites (all 383 existing suites preserved intact).

## v3.7.12
- Fixed **Tab RAM Manager Edge-Case Bugs** (`src/tab_manager_ram.cpp`):
  - Stopped calling `m_onTabClosed(tab->id)` during Stage 2 hard discard and `DiscardAllBackgroundTabs()` so discarded tabs keep their cached favicons and tab-strip animation state.
  - Reset `find_events_wired`, `is_loading`, `is_navigating`, `is_playing_audio`, `helper_script_id`, `media_speed`, and `media_boost_pct` on hard discard so woken tabs re-wire Find-in-Page events and show accurate state.
  - Prevented `SleepTab()` from suspending a visible Split View pane or already-discarded tab, skipped suspended/discarded tabs in `SyncMetaSeenBlockerToTabs()`, and verified the active tab host still matches before `ClearActiveSiteData()` wipes storage and reloads.
  - Added null and bounds checks in `SplitTabIndex()` and `ToggleSplitViewWithTab()`, and batched `CloseTabGroup()` via `CloseTabEntryUnnotified()` with a single final activation.
- Fixed **Flyout, Extension Popup & Link Preview Edge-Case Bugs** (`src/core_ui_math.hpp/.cpp`, `src/core_logic.hpp/.cpp`, `src/tab_manager.hpp`, `src/tab_manager_flyouts.cpp`):
  - Added `ClampPopupRectToWorkArea()` across all flyout and extension popup positioning sites to prevent right-edge monitor clipping.
  - Guarded `ResizeExtPopupToContent()` callbacks against hidden pooled flyouts, stopped queuing cold-start `auto_peek` flyouts into `m_pendingExtPopup`, and destroyed empty popup/modal windows if WebView2 controller creation fails.
  - Deferred extension popup `NewWindowRequested` tab creation via `PostMessageW(WM_APP + 78)` with `IsAllowedExtPopupNewWindowUrl()` validation to prevent re-entrant COM teardown, and removed the stale duplicate `flyout:` message branch from `OpenExtensionPopup()`.
- Expanded pure-logic C++20 unit tests to 383 suites (all 380 existing suites preserved intact).

## v3.7.11
- Fixed **Startup, Job Object & Message Loop Bugs** (`src/main.cpp`, `src/core_logic.hpp/.cpp`):
  - Removed premature `CloseHandle(hJob)` before `return code;` when assigned to a `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` job so BrowseBai no longer self-terminates before CRT `atexit` handlers and static destructors complete.
  - Added a 1-second `FindWindowW` retry loop and `AllowSetForegroundWindow(existing_pid)` in single-instance handoff so rapid second-instance launches never collide with `ExclusiveUserDataFolderAccess` or fail to raise the existing window.
  - Intercepted `WM_SYSKEYDOWN` alongside `WM_KEYDOWN` in `RunAppMessageLoop()` so `Alt+Left`, `Alt+Right`, `Alt+Home`, `Alt+M`, and `Alt+R` work reliably when chrome or the address bar has focus.
  - Added `ERROR_MORE_DATA` dynamic buffer growth (`ComputeJobPidListCapacity()`) in `QueryCombinedJobRamBytes()` for sessions exceeding 64 processes, and guarded `OleUninitialize()` with the `OleInitialize()` return value.
- Fixed **Shell, Save Dialog & Clipboard Bugs** (`src/window_dialogs.cpp`, `src/core_logic.hpp/.cpp`):
  - Added `OpenClipboardWithRetry()` for both text and PNG screenshot clipboard copies and freed `HGLOBAL` if `SetClipboardData()` fails in `CopyTextToClipboard()`.
  - Guarded `QueryDefaultBrowserStatus()` auto-repair with a once-per-process flag, added Windows 11 24H2+ `UserChoiceLatest\ProgId` detection (`SelectActiveUserChoiceProgId()`), and enabled `RRF_RT_REG_EXPAND_SZ` in `ReadHkcuRegString()`.
  - Added `FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST` to `BrowseSaveHtml()` and `BrowseSaveFile()`.
- Expanded pure-logic C++20 unit tests to 380 suites (all 377 existing suites preserved intact).

## v3.7.10
- Fixed **BrowseBai missing from Windows 10 Default Apps -> Web browser** (`src/window_dialogs.cpp`, `src/core_logic.hpp/.cpp`):
  - Added the missing `Capabilities\Startmenu` (`StartMenuInternet = "BrowseBai"`) and `InstallInfo` keys under `HKCU\Software\Clients\StartMenuInternet\BrowseBai`.
  - Added `Application` metadata subkeys (`ApplicationName`, `ApplicationDescription`, `ApplicationIcon`, `AppUserModelId`) to `BrowseBaiURL`, `BrowseBaiHTML`, and `BrowseBaiPDF`, plus `HKCU\Software\Classes\Applications\BrowseBai.exe` registration (cleaned up in `UnregisterDefaultBrowserUser()`).
  - Updated `QueryDefaultBrowserStatus()` to verify `Capabilities\Startmenu` and the registered `.exe` path via `ExtractExePathFromShellCommand()`, automatically refreshing stale or incomplete registrations silently when BrowseBai moves folders or upgrades.
- Expanded pure-logic C++20 unit tests to 377 suites (all 374 existing suites preserved intact).

## v3.7.9
- Bug Fixes:
  - Fixed **Tools / Bookmarks / Shortcuts Flyout clipping at 386px** (`src/internal_pages.cpp`): raised `.wrap` `max-height` from `386px` to `584px` to match the `596dp` flyout window cap so controls are no longer squashed.
  - Fixed **broken "Toggle Compact Mode" command in `Ctrl+K` Quick Switcher** (`src/window_actions.cpp`): corrected action name from `"toggle_compact"` to `"toggle_compact_mode"`.
  - Fixed **cross-drive Facebook Story save failure** (`src/tab_manager_downloads.cpp`): added `MOVEFILE_COPY_ALLOWED` to `MoveFileExW` when moving temporary remuxed files into custom Downloads folders on another drive.
  - Fixed **stale Video Speed & Volume Boost state after navigation** (`src/tab_manager_events.cpp`): reset `media_speed` and `media_boost_pct` on `NavigationStarting` so the Tools/Media flyout reflects the new page accurately.
  - Fixed **silent no-op when clicking "Save Story" outside Facebook** (`src/tab_manager.hpp`, `src/tab_manager_downloads.cpp`, `src/window_actions.cpp`): now shows a clear toast prompt when triggered on a non-Facebook tab.
- Optimizations & UI Arrangement:
  - Enabled `MF_SINK_WRITER_DISABLE_THROTTLING` on Media Foundation's `IMFSinkWriter` (`src/tab_manager_downloads.cpp`) so HD Facebook Story DASH remuxing runs at full disk speed instead of real-time throttling.
  - Eliminated per-frame Start Page greeting string allocations and text measurement at 60fps (`src/chrome_renderer.hpp/.cpp`, `src/chrome_renderer_start.cpp`) by caching `m_cachedGreetW` and `m_cachedGreetWidth` per hour/DPI.
  - Arranged the **Tools** flyout into scannable **Page & Translation**, **Media**, and **Performance** groups, added a **Spaces** quick button in the host card, and exposed Reader Mode, Screenshot, Save PDF, Scratchpad, Shortcuts, Save FB Story, and Boost Mode inside `Ctrl+K` Quick Switcher.
- Expanded pure-logic C++20 unit tests to 374 suites (all 371 existing suites preserved intact).

## v3.7.8
- Fixed **Facebook Story Downloader Downloading the Wrong Video** (`src/tab_manager_events.cpp`, `src/core_logic.hpp/.cpp`):
  - Replaced blind `storyCache[storyCache.length - 1]` fallback and 45-hop React Fiber bucket traversal (which grabbed the last prefetched story or a background News Feed video) with strict **ID-correlated matching** (`storyById` map indexed by `videoFBID`, `video_id`, and `story_id`).
  - Added `findCenterMedia()` using `document.elementsFromPoint()` at viewport center, modal dialog scoping (`[role="dialog"]`), visibility checks, and center-distance scoring so background News Feed videos and off-center story previews are never selected over the active video or photo story.
  - Constrained React Fiber inspection (`extractFromActiveFiber()`) to 18 hops and blocked container-array traversal (`edges`, `buckets`, `unified_stories`, `stories`, `feed_units`) so it only reads media bound directly to the active `<video>` player.
- Expanded pure-logic C++20 unit tests to 371 suites (all 368 existing suites preserved intact).

## v3.7.7
- Added **Native Facebook Story Downloader** (bypasses `blob:` / DASH / range-chunk limits that block IDM, works alongside Hide Story Seen):
  - Passively extracts active Facebook Story media via React Fiber + read-only `/api/graphql/` and DOM JSON inspection (`browser_native_hd_url`, `playable_url`, `progressive_urls`, `dash_manifest`, and full-res photo stories) without interfering with file uploads or story-seen blocking.
  - Added native **Windows Media Foundation lossless MP4 remuxing** (`RemuxMp4VideoAndAudioMF()`, linked with `mfplat`, `mfreadwrite`, `mfuuid`) to combine split HD H.264 video + AAC audio DASH tracks into a single `.mp4` with zero re-encoding and zero external `ffmpeg` required.
  - Added a floating **Save Story** button on Facebook `/stories/` pages plus a **Save Story** button inside the **Tools** flyout; completed downloads save directly to your Downloads folder and trigger the auto-peek Downloads notification and checkmark badge.
- Added **Navigation & Speed Features**:
  - **Address Bar Search Keywords** (`ResolveSearchKeywordUrl()`, `NormalizeSearchKeyword()`): type `yt`, `gh`, `rd`, `w`, `wiki`, or `ddg` followed by a query (or `@` aliases) directly in the URL bar, plus manage custom keywords in **Settings -> General**.
  - **Mouse Gestures** (`ClassifyMouseGesture()`, `ParseMouseGestureMessage()`): hold right-click and drag Left (Back), Right (Forward), Down (Close Tab), or Up (Reopen Tab) with a centered HUD pill and toggle in **Settings -> General**.
  - **Keyboard Shortcuts Cheat Sheet (`Ctrl+/`)**: instant overlay in the toolbar flyout (also accessible via **Keys** in the Tools header).
- Added **Page & Media Tools**:
  - **One-Click Screenshot & Direct Save PDF**: **Shot** (copy PNG as `CF_DIB` to clipboard via `CapturePreview`), **PNG** (save PNG + copy), and **PDF** (direct export via `PrintToPdf`) in the Tools quick strip.
  - **Reader Mode (`Alt+R` / Tools -> Reader)**: clean dark/sepia reading overlay with `A-`/`A+` font sizing and clean `Escape` teardown.
  - **Video Speed & Tab Volume Booster**: inline `1x`/`1.25x`/`1.5x`/`2x` playback speed and `100%`/`150%`/`200%` Web Audio `GainNode` boost controls in the Tools and Media flyouts.
  - **Scroll-Aware Translation & Target Language Picker**: throttled `MutationObserver` (750ms) for infinite-scroll translation plus a persistent target language picker (`EN`, `TL`, `ES`, `FR`, `DE`, `JA`, `KO`, `ZH`, `PT`, `ID`).
- Added **Tab & Content Organization**:
  - **Saved Tab Workspaces, Read Later & Local Scratchpad** inside the Bookmarks flyout (`Marks | Later | Spaces | Notes`, plus `Ctrl+Shift+M` for Notes) with `resize_flyout` auto-sizing and auto-saved `%LocalAppData%\BrowseBai\scratchpad.txt`.
- Expanded pure-logic C++20 unit tests to 368 suites (all 350 existing suites preserved intact).

## v3.7.6
- Fixed **Config Persistence Bugs** (`src/core_logic.hpp/.cpp`, `src/config.cpp`):
  - Populated `DefaultNeverSleepSites()` on first run when `config.ini` does not exist yet so RAM Guard exceptions apply immediately on fresh installs.
  - Stripped UTF-8 BOM on line 1 and trailing CR/LF on every line in `LoadConfig()` (`StripConfigLineEndingAndBom()`), and sanitized all saved URLs, paths, session tabs, and string values (`SanitizeConfigValue()`).
  - Clamped `idle_suspend_minutes` and `hard_discard_minutes` (`ClampIdleMinutes()`, max 30 days) to prevent `uint64_t` overflow when converting minutes to milliseconds.
  - Synchronized `LoadConfig()`, `SaveConfig()`, `ExportConfigBackup()`, and `ImportConfigBackup()` under a shared I/O mutex, and cleaned up temporary `.tmp`/`.imp` files on write or rename failure.
- Fixed **Runtime Checker Bugs** (`src/runtime_check.cpp`):
  - Fixed a double free (`CoTaskMemFree` and `FreeLibrary`) in `DetectWebView2EvergreenVersion()` when `GetAvailableCoreWebView2BrowserVersionString` returned `"0.0.0.0"`.
  - Hardened `DownloadUrlToFile()` to enforce a 256 MB cap, detect mid-stream WinHTTP errors and `Content-Length` truncation via `IsDownloadedBodyComplete()`, and capture PE `MZ` magic bytes safely even across 1-byte chunks.
  - Bounded and explicitly NUL-terminated registry string reads in `ReadRegStringValue()`.
- Fixed **Popup & Menu Window Bugs** (`src/core_ui_math.cpp`, `src/ui_popups.cpp`, `src/ui_popups_menus.cpp`, `src/app_menu.cpp`, `src/mru_strip_popup.cpp`):
  - Guarded `BitBlt()` against null DCs and scheduled an immediate `InvalidateRect()` after `D2DERR_RECREATE_TARGET` across all 8 popup/menu `Paint()` implementations.
  - Replaced live GDI `HFONT` handles safely (`CreateFontW` -> `WM_SETFONT` -> `DeleteObject(old_font)`) on DPI changes in `QuickSwitcherPopup` and `FindBarPopup`.
  - Reset `m_tracking = false` in `AppMenuPopup::Hide()`, `DarkContextMenuPopup::Hide()`, and `QuickSwitcherPopup::Hide()` so hover states never get stuck.
  - Prevented `ToastPopup` from stealing focus on click (`WM_MOUSEACTIVATE` -> `MA_NOACTIVATE`), added ellipsis trimming, and clamped its screen position to the monitor work area.
  - Prevented `TabHoverCardPopup` status and `Protected` pills from overlapping (`ComputeHoverCardStatusPillWidth()`).
  - Clamped `MruStripPopup` to the monitor work area and added ellipsis trimming + `D2D1_DRAW_TEXT_OPTIONS_CLIP` for long tab titles and hosts.
- Expanded pure-logic C++20 unit tests to 350 suites (all 344 existing suites preserved intact).

## v3.7.5
- Fixed **Extensions Loader Bugs** (`src/core_logic.hpp/.cpp`, `src/extension_store.cpp`, `src/browser_window_icons.cpp`, `src/tab_manager_downloads.cpp`):
  - Hardened `DownloadBinaryHttps()` to reject mid-stream WinHTTP errors and truncated bodies via `IsDownloadedBodyComplete()`.
  - Prevented ghost folder staging by returning early when `FindManifestFolder()` or `PrepareCleanExtensionFolder()` finds no `manifest.json`, and guarded `InstallExtensionFromFolder()` against empty staged paths.
  - Added strict path-boundary matching (`IsPathUnderDirectory()`) so sibling folders like `ExtensionsBackup` never match `Extensions`, and stripped both `_metadata` and `_platform_specific` across in-place staging, ZIP extraction (including nested manifest folders), and store downloads.
  - Bounded and explicitly NUL-terminated `RegQueryValueExW()` buffers in `SyncNativeMessagingHostsToEdge()`.
  - Fixed `DeduplicateInstalledExtensions()` to guard its async callback with `m_alive` and call `ForgetSavedExtensionFolder(dup_id, "")` so removed duplicates are not reinstalled on restart.
- Fixed **Auto-Updater Bugs** (`src/updater.cpp`):
  - Hardened `HttpGetUrl()` to detect mid-stream drops and `Content-Length` mismatches before SHA-256 verification.
  - Updated elevated deferred updates (`!dir_writable`) to relaunch BrowseBai unelevated through `explorer.exe`, added `.old` backup rollback on mid-copy failure, removed `apply_update_deferred.ps1` after execution, and cleaned up staged files if UAC elevation is canceled.
- Fixed **ChromeRenderer Bugs** (`src/chrome_renderer.cpp`):
  - Cleared `m_textLayoutCache`, `m_textLayoutLru`, `m_cachedUrlLayoutPtr`, `m_brStartGlow`, and dirty-rect state in `SetDpi()` to prevent stale wrong-DPI text layouts after pointer reuse.
  - Added `ResetSharedGpuDevices()` on failed `ResizeBuffers()`, scheduled immediate `InvalidateRect(m_hwnd, nullptr, FALSE)` after `D2DERR_RECREATE_TARGET` or `DXGI_ERROR_DEVICE_REMOVED`/`RESET`, and prevented null-DC `BitBlt()` after target loss in Tier 3 GDI fallback paths.
- Expanded pure-logic C++20 unit tests to 344 suites (all 338 existing suites preserved intact).

## v3.7.4
- Deep Bug Fixes & Stability Hardening:
  - Fixed **YouTube Ad Guard** CPU spikes, response header mismatch, and mute cleanup (`src/tab_manager_events.cpp`, `src/tab_manager_ram.cpp`): coalesced `MutationObserver` callbacks with `requestAnimationFrame`, tracked already-sanitized `ytInitialPlayerResponse` objects in a `WeakSet`, stripped stale `content-encoding`/`content-length` headers on rewritten JSON responses, and added `window.__bbYtDisable()` to restore video mute state cleanly if toggled off mid-ad.
  - Fixed **Download History Persistence** (`src/tab_manager_events.cpp`): completed downloads are now recorded into `m_config.saved_downloads` (deduplicated by path and capped to the latest 50 entries) and saved to disk so download history persists across restarts.
  - Fixed **Unsafe Download Launch & Missing-File Folder Open** (`src/core_logic.hpp/.cpp`, `src/tab_manager_downloads.cpp`): `OpenDownloadFileById()` now verifies `CanOpenDownloadFile()` (`Completed` + file exists on disk) so clicking an in-progress download never launches an incomplete file, and `OpenDownloadFolderById()` falls back to opening the parent directory if the file was moved or deleted.
  - Fixed **Blank Right Pane in Split View** (`src/core_logic.hpp/.cpp`, `src/tab_manager_ram.cpp`): added `ResolveSplitPaneUrl()` so triggering Split View from a single tab (or when the adjacent tab is a native Start Page) opens a live search engine tab instead of a non-WebView2 native Start Page.
  - Fixed **Download Completion Badge Freeze After Minimize** (`src/window_input.cpp`): restoring BrowseBai from minimize now resumes `kDownloadBadgeTimerId` when a recent download finished while minimized so the green checkmark badge fades out cleanly.
- Expanded pure-logic C++20 unit tests to 338 suites (all 332 existing suites preserved intact).

## v3.7.3
- Fixed **YouTube Ads Popping Up After Switching Wi-Fi / WLAN Providers (Even with YouTube Premium + Adblocker)**:
  - Explicitly set WebView2 `PreferredTrackingPreventionLevel` to `NONE` (`src/tab_manager.cpp`) so Edge WebView2's default Balanced Tracking Prevention never blocks cross-site `accounts.google.com` <-> `youtube.com` Premium authentication cookies during IP/WLAN changes.
  - Added **Native YouTube Ad Guard** (`youtube_ad_guard`, enabled by default, toggleable in **Tools** flyout and **Settings -> Privacy**): strips `adPlacements`, `playerAds`, and `adSlots` from `/youtubei/v1/player`, `/next`, `/browse`, and `/search` JSON responses, hides sponsored YouTube feed/sidebar ad slots, and instantaneously mutes + skips any residual in-player ad frame without touching `googlevideo.com` video streams.
  - Added **Automatic Wi-Fi / WLAN Network Change & Sleep Resume Recovery** (`StartNetworkChangeMonitor()` via dynamic `iphlpapi.dll` `NotifyIpInterfaceChange` + `WM_POWERBROADCAST`, debounced via `ShouldHandleNetworkChange()`): automatically re-arms MV3 extension service workers (`WakeEnabledExtensions()`) and re-syncs YouTube Ad Guard + HighQoS after switching Wi-Fi networks or waking from sleep.
- Bug Fixes:
  - Fixed cold-start **Downloads auto-peek** timer (`src/tab_manager_flyouts.cpp`) so the full `3.5s` / `4.5s` auto-hide countdown resets in `NavigationCompleted` after the popup actually finishes rendering instead of expiring during initial WebView2 creation.
  - Raised Tools flyout height cap (`568dp` / `.list` `380px`) so the new YouTube Ad Guard row fits without clipping.
- Expanded pure-logic C++20 unit tests to 332 suites (all 326 existing suites preserved intact).

## v3.7.2
- Added **Auto-Show & Auto-Disappear Download Notification on the Downloads Button**:
  - When a file starts downloading, the **Downloads flyout** automatically peeks right beneath the toolbar **Downloads button** (without stealing focus) for `3.5s` so you see it immediately, then tucks away while the live progress bar continues inside the button.
  - When a download finishes, the **Downloads flyout** peeks again for `4.5s` showing **"Done"** with one-click Open and Open Folder buttons (staying open if your mouse hovers over it, or pinning open if you click the Downloads button), plays the subtle notification chime, and then disappears automatically.
  - Added a glowing green **checkmark completion badge** directly on the Downloads button (`ChromeRenderer::DrawTopChrome()`, `kDownloadBadgeTimerId`) that holds for 4 seconds and smoothly fades out by 5 seconds (`ComputeDownloadDoneFadeAlpha()`), replacing the permanent static dot that previously stayed visible for old session downloads.
- Expanded pure-logic C++20 unit tests to 326 suites (all 320 existing suites preserved intact).

## v3.7.1
- Fixed **Facebook / Messenger File Upload Incomplete or Corrupted Bug**:
  - Replaced the wildcard `L"*"` `WebResourceRequested` filter in `TabManager::ApplyAdShieldFilters()` (`src/tab_manager.cpp`) with narrow URL globs scoped strictly to Meta seen/typing endpoints, so `rupload.facebook.com`, `upload.facebook.com`, `/ajax/mercury/upload.php`, and all binary/multipart file uploads completely bypass WebView2 `WebResourceRequested` IPC.
  - Updated Meta `fetch`, `XMLHttpRequest.prototype.send`, `sendBeacon`, and `WebSocket.prototype.send` hooks (`src/tab_manager_events.cpp`) to return immediately when Seen Blocker is OFF and to bypass binary/upload payloads (`Blob`, `File`, `ReadableStream`, `FormData` with files, `ArrayBuffer`/views greater than 64 KB, and upload URLs) instead of synchronously decoding file bytes into JS strings.
  - Added `IsMetaUploadOrMediaUrl()` and expanded `IsMetaMessageSendPayload()` (`src/core_logic.hpp`, `src/core_shield.cpp`) to protect file attachment and E2EE upload/finalization frames (`attachment_fbid`, `media_id`, `file_id`, `upload_id`, `encrypted_file`, `media_key`, `decryption_key`).
  - Updated Copy & Paste Unlock (`src/tab_manager_ram.cpp`) so pasting files or images from the clipboard is never intercepted by `stopImmediatePropagation()`.
- Expanded pure-logic C++20 unit tests to 320 suites (all 315 existing suites preserved intact).

## v3.7.0
- Bug Fixes & UI Polish:
  - Fixed stale toolbar tooltip on the **Tools** icon (`src/window_input.cpp`) so it displays `Tools & Social Seen Blocker` instead of `Shield: Active/Paused`, and renamed the Settings sidebar category from `Privacy & Shield` to `Privacy` (`src/internal_pages.cpp`).
  - Fixed SPA page translation state getting stuck after navigating on single-page apps like GitHub (`src/tab_manager_events.cpp`): added `window.__bbTrReset()` on SPA path/host changes and a 15-second safety timeout guard on `active` batches.
  - Fixed custom port handling in Start Page URL-bar preconnect (`src/core_logic.hpp`, `src/core_shield.cpp`, `src/tab_manager_downloads.cpp`): added `ParseOriginHostPort()` so local/custom ports like `http://localhost:8080` preconnect to port `8080` instead of `80`.
  - Fixed Tools flyout vertical clipping (`src/tab_manager_flyouts.cpp`, `src/internal_pages.cpp`) by raising flyout `max_h` to `536dp` and `.list` `max-height` to `348px`.
  - Paused Start Page ambient animations whenever BrowseBai loses window focus (`WM_ACTIVATE` / `m_isWindowActive`, `ShouldAnimateStartBgEffect()`) so zero GPU work runs behind games or other apps.
- Performance & Cleanup:
  - Added **Off** option to **Ambient Effect Intensity** (`Off` / `Gentle` / `Normal` / `Rich`) so Start Page effects can be disabled completely (`0` particles, timer stopped).
  - Applied HighQoS (`ApplyBackgroundEcoQoS(false)`) whenever new WebView2 tab controllers attach while **Boost Mode** is enabled (`src/tab_manager_events.cpp`).
  - Cleaned up dead UI code (`m_lastBlockedBadge`, `blk_pos`, `ChromeRenderState::blocked_count`, and orphaned `revoke_perm` action handler).
- Expanded pure-logic C++20 unit tests to 315 suites (all 309 existing suites preserved intact).

## v3.6.9
- Fixed **Tabs Unexpectedly Refreshing on Switch & Stability Bugs**:
  - Removed immediate `COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW` demotion on every tab switch in `TabManager::ActivateTab()` (`src/tab_manager.cpp`) so recent background tabs stay intact instead of being purged/reloaded by Chromium under memory pressure.
  - Restricted `ProcessFailed` full-tab crash recovery (`src/tab_manager_events.cpp`, `ShouldReplaceTabWithCrashPage()`) strictly to main renderer exits (`COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED`) so crashed subframes/ad iframes or brief JS stalls no longer wipe out open tabs.
  - Removed forced `ForceReloadWebTabs()` on routine startup extension wake (`src/browser_window.cpp`) so already-open web tabs do not randomly reload right after launch.
  - Guarded `m_splitTabId` inside both async `TrySuspend` callbacks (`src/tab_manager_ram.cpp`) so a visible split-pane tab cannot be marked suspended mid-flight.
  - Scoped SPA `SourceChanged` Auto-Translate re-runs (`ShouldTriggerSpaAutoTranslate()`) to actual path/host changes, ignoring query-only and hash-only URL updates.
- Added **CPU Core Scheduling, Memory-Latency & Navigation Optimizations**:
  - Tagged `BackgroundWorker` threads (`src/bg_worker.hpp`) with `THREAD_PRIORITY_BELOW_NORMAL` and Windows `ThreadPowerThrottling` EcoQoS so favicon decoding, translation fetches, RAM queries, and extension scans stay off foreground performance cores.
  - Explicitly opted the foreground host process (`SetHostEcoQoS(false)`) and active WebView2 `BROWSER`, `GPU`, and `RENDERER` processes out of Windows Efficiency Mode (`ApplyBackgroundEcoQoS(false)`).
  - Offloaded periodic Job Object RAM scans to `RefreshCachedRamMbAsync()` (`WM_APP_RAM_READY`) on `GlobalBgWorker()` to eliminate synchronous UI-thread stalls.
  - Removed active-session `TrimHostWorkingSet()` calls on tab close (`browser_window.cpp`, `window_input.cpp`) so hot Direct2D textures, fonts, and tab buffers stay resident in RAM while actively browsing.
  - Added **URL-Bar Autocomplete Preconnect** (`ExtractPreconnectOrigin()`, `TabManager::PreconnectOrigin()`) to warm DNS/TLS for the top suggested origin before pressing Enter.
  - Accelerated sleeping-tab hover wake (`ComputeHoverWakeDelayMs()`: `110ms` standard / `80ms` in Boost Mode) and immediately bumped woken tabs to `COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL`.
- Added **Boost Mode Toggle** (`boost_mode` in `config.ini`, **Tools** flyout, and **Settings -> Performance & RAM Guard**):
  - Locks BrowseBai and active WebView2 processes to HighQoS, maintains a warm pooled WebView2 controller even while browsing web tabs (`ShouldPrewarmPooledController(..., boost_mode)`), skips minimize working-set trims, and uses the faster 80ms hover-wake.
- Expanded pure-logic C++20 unit tests to 309 suites (all 301 existing suites preserved intact).

## v3.6.8
- Fixed **Page Translation on GitHub & Mixed-Language Websites** (e.g. repositories with non-English READMEs):
  - Switched WinHTTP translation requests (`FetchGoogleTranslateToEnglish()`) from `GET` to `POST` (`application/x-www-form-urlencoded`, `BuildGoogleTranslatePostBody()`) with a shared WinHTTP session, eliminating HTTP 414 URI Too Long failures on CJK/Cyrillic text and speeding up multi-batch translations.
  - Replaced invisible `⁣` batch separators with numbered `[[0]]`, `[[1]]` markers and a tolerant ID-keyed parser so batches are never silently discarded if Google Translate normalizes whitespace.
  - Prioritized primary content containers (`article.markdown-body`, `.markdown-body`, `article`, `main`, `[role="main"]`) before navigation/sidebar chrome, raised the node/batch caps (`1600` nodes / `48` batches), skipped hidden elements, and filtered out pure-English UI boilerplate on mixed-language pages.
  - Fixed `pageNeedsTranslation()` so `<html lang="en">` and English navbars on GitHub no longer prevent non-English READMEs from auto-translating, and wired Auto-Translate into SPA `SourceChanged` navigations (GitHub Turbo).
- Expanded pure-logic C++20 unit tests to 301 suites.

## v3.6.7
- Added **Auto-Translate Website Pages to English** inside the **Tools** flyout (`src/core_logic.hpp`, `src/core_shield.cpp`, `src/config.hpp/.cpp`, `src/tab_manager.hpp`, `src/tab_manager_downloads.cpp`, `src/tab_manager_events.cpp`, `src/browser_window.hpp/.cpp`, `src/window_async.cpp`, `src/window_actions.cpp`, `src/internal_pages.hpp/.cpp`):
  - Added a **Translate to English** row in the Tools flyout with both a one-click **Translate** button (translates or restores the current page) and a persistent **Auto: On / Off** toggle (`auto_translate_en` in `config.ini`).
  - CSP-safe native architecture: page text nodes are batched via a nonce-authenticated WebMessage bridge (`ParseTranslateChunkMessage()`), translated asynchronously on `GlobalBgWorker()` via WinHTTP (`FetchGoogleTranslateToEnglish()`, `BuildGoogleTranslateGtxPath()`, `ParseGoogleTranslateGtxJson()`), and applied back in-place with original text preserved in a `WeakMap` for instant restore without reload.
  - Smart English detection skips already-English pages automatically when Auto-Translate is enabled.
- Removed cookies from **Clear Cache on Exit** (`src/tab_manager.hpp`, `src/tab_manager_downloads.cpp`, `src/window_input.cpp`, `src/internal_pages.cpp`):
  - Replaced `ClearCacheAndCookiesOnExit()` with `ClearCacheOnExit()` using strictly `COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE` so exiting BrowseBai clears only disk cache and keeps all cookies, active logins, history, saved passwords, downloads, and site storage intact.
- Expanded pure-logic C++20 unit tests to 299 suites.

## v3.6.6
- Upgraded **Tools Flyout** (`src/internal_pages.hpp/.cpp`, `src/window_actions.cpp`, `src/tab_manager_flyouts.cpp`):
  - Added a compact **4-button Quick Strip** at the top (**Find**, **Split**, **PiP**, **Print / PDF**).
  - Added a **Copy Clean** button inside the host bar to strip tracking parameters and copy the active URL in one click.
  - Compacted the **Social Seen Blocker (FB / IG)** into a dedicated card with a **Master All On / All Off** switch (`toggle_seen_all`) and a horizontal 3-pill row (**Stories**, **Seen**, **Typing**).
  - Added inline **Page Zoom** (`-` / `%` reset / `+`) and **Tab Auto-Refresh** (`Off` / `30s` / `1m` / `5m`) controls alongside **Native Dark Mode**, **Copy & Paste Unlock**, and **Keep Awake (RAM Guard)**.
  - Fixed toolbar flyout auto-close for `open_find_bar`, `toggle_split_view`, `trigger_pip`, `print_page`, and `copy_clean_link` inside `OpenToolbarFlyout()`, and raised flyout max-height to 436dp so all tools fit cleanly without scrolling.
- Expanded pure-logic C++20 unit tests to 293 suites (all existing tests preserved intact).

## v3.6.5
- Revised **Toolbar Shield Icon -> Tools Icon** (`src/chrome_renderer_tabs.cpp`, `src/chrome_renderer_hits.cpp`, `src/internal_pages.cpp`, `src/window_actions.cpp`, `src/tab_manager_flyouts.cpp`):
  - Replaced the shield icon with a crisp native Direct2D 3-slider **Tools** icon (tooltip: `Tools & Social Seen Blocker`).
  - Clicking **Tools** always exposes the native **FB / IG / Messenger Seen Blocker** toggles (`Hide Story Seen`, `Hide Read Receipts`, `Hide Typing Indicator`) alongside **Native Dark Mode**, **Copy & Paste Unlock**, **Keep Awake (RAM Guard)**, **Find**, **Split View**, and **Clear Site Data & Reload**.
- Added **Per-Preset Ambient Start Page UI Effects for All 9 Presets** (`src/core_logic.hpp`, `src/core_ui_math.hpp/.cpp`, `src/chrome_renderer_start.cpp`, `src/browser_window.cpp`, `src/window_input.cpp`):
  - **Winter Snow:** falling 3-layer snowflakes with frost halos.
  - **Midnight Sakura:** falling, gently fluttering cherry blossom petals.
  - **Northern Aurora:** shimmering vertical aurora light curtains + rising cyan stardust.
  - **Nordic Pine:** drifting warm glowing forest fireflies.
  - **Frosted Slate:** slow-drifting translucent glass bokeh orbs.
  - **Midnight Indigo:** twinkling night starfield with 4-point star glints.
  - **Aurora Emerald:** rising bioluminescent emerald mist motes.
  - **Crimson Dusk:** rising warm crimson/amber embers.
  - **Obsidian OLED:** ultra-subtle slow-breathing micro-stardust.
  - Strictly gated to the Start Page only (`ShouldAnimateStartBgEffect()`) with zero CPU/GPU cost on web tabs, Split View, fullscreen, or minimize.
- Refined **Clear Cache & Cookies on Exit** (`src/tab_manager.hpp`, `src/tab_manager_downloads.cpp`, `src/window_input.cpp`):
  - Added `ClearCacheAndCookiesOnExit()` using strictly `COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE | COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES` so exiting never wipes browsing history, saved passwords, downloads, autofill, or site DOM storage.
- Expanded pure-logic C++20 unit tests to 289 suites (all existing tests preserved intact).

## v3.6.4
- Fixed **Facebook Messenger Social Seen Blocker** (`src/tab_manager_events.cpp`, `src/core_logic.hpp`, `src/core_shield.cpp`):
  - Fixed outgoing Facebook/Messenger messages failing to send when **Hide Message Read Receipts** was toggled ON by removing the `MessagePort.prototype.postMessage` hook and adding a strict Send-Safe Allowlist (`IsMetaMessageSendPayload` / `ShouldDropMetaSeenPayload`) that never drops frames carrying send-message tasks (`label:"46"`, `29`, `30`, `otid`, `send_message`, `broadcast/text`).
- Streamlined Privacy & Downloads (zero unused overhead):
  - Removed all Privacy & Protection features (Ad & Tracker Shield, Cosmetic Ad Element Hiding, auto URL Tracking Parameter stripping, Tracking Prevention, Ad Shield Rules & Custom Blocklist, Shield Whitelist, and Site Permissions card) while keeping **Clear Cache & Cookies on Exit** and **Social Seen Blocker**.
  - Removed **IDM Handoff** completely (Auto-Handoff to IDM, IDM Minimum File Size, IDM File Types, `FindIdmExePath`, `TryHandoffToExternalDownloader`, `DownloadStatus::HandedOff`, and all related config/UI code).
  - Converted the URL-bar flyout into a clean **Site Controls** menu (Social Seen Blocker on IG/FB/Messenger, Native Dark Mode, Copy & Paste Unlock, Keep Awake, Clear Site Data).
  - Engine speedup: `WebResourceRequested` is now attached **only** on Instagram/Facebook/Messenger tabs when a Seen Blocker toggle is enabled — zero network-interception IPC overhead on all other websites.
- Appearance Customization Upgrades & Winter Snow Default:
  - Set **Winter Snow** (`winter`) as the default Start Page theme.
  - Added **Start Page Card Style** (`Glass` / `Solid` / `Outline`), **Tab & Chrome Corner Style** (`Sharp` / `Rounded` / `Pill`), and **Start Page Brand Header** (`Logo` / `Greeting` / `Hidden`).
  - Added 3 new Start Page presets (**Northern Aurora**, **Midnight Sakura**, **Nordic Pine** — 9 presets total), 2 new Accent Colors (**Frost** `#7DD3FC`, **Violet** `#A855F7` — 8 accents total), **Snowfall Intensity** (`Gentle` / `Normal` / `Blizzard`), **Show Start Page Clock**, and **Show Quick Links Grid** toggles.
- Updated pure-logic C++20 test suite to 283 suites.

## v3.6.3
- Added **Winter Snow Theme (Startup / Start Page Only)**:
  - New `winter` (**Winter Snow**) Start Page background preset (`0x0B1526` deep winter sky + `0x7DD3FC` icy aurora glow) with a 3-depth-layer GPU Direct2D snowfall animation (`52` soft/mid/near snowflakes with gentle wind sway, near-layer frost halos, and a subtle icy top hairline) rendered strictly behind the Start Page logo, search pill, and quick links.
  - Zero-overhead gating (`ShouldAnimateStartSnow()`): runs on a dedicated refresh-aware timer (`kStartSnowTimerId`) **only** while the native Start Page is visible (automatically pauses on web tabs, Split View, fullscreen, minimize, or other presets) and uses targeted `InvalidateStartPageArea()` dirty-rect invalidation so the top tab strip and vertical rail are never repainted during snowfall.
  - Accessible via **Settings -> Appearance -> Start Page Background -> Winter Snow** or by right-clicking any empty area on the Start Page -> **Winter Snow Theme**.
- Bug Fixes & Optimizations:
  - Fixed empty horizontal tab-strip middle-click and double-click new-tab creation (`src/window_input.cpp`) to call `FocusNewTabSearch()` consistently with `+` and `Ctrl+T`.
  - Added dirty-rect region culling (`ShouldPaintRegion()`) to the fallback GDI DC strip paint path in `ChromeRenderer::Paint()` (`src/chrome_renderer.cpp`) so Start Page animations skip repainting top chrome and sidebar strips on fallback GPUs too.
  - Released snow particle buffers in `ChromeRenderer::TrimCaches()` when another Start Page preset is active.
- Expanded pure-logic C++20 unit tests to 276 suites (all existing tests preserved intact).

## v3.6.2
- Bug Fixes & Stability:
  - Fixed recycled WebView2 controller script accumulation (`src/tab_manager.hpp/.cpp`, `src/tab_manager_events.cpp`): `AddScriptToExecuteOnDocumentCreated` IDs (`cosmetic_script_id`, `helper_script_id`) are now captured and removed in `UnregisterTabTokens()` whenever a tab closes or recycles into `m_pooledCtrl`, preventing duplicate script registration and stale settings on reused tabs.
  - Fixed Find-in-Page highlight leak on tab switch (`src/tab_manager.hpp`, `src/tab_manager_ram.cpp`, `src/browser_window.cpp`): added `StopFindInTabById()` so closing the Find bar on a tab switch clears highlights on the *previous* tab (`m_lastFindTabId`) instead of the newly activated tab.
  - Fixed Start Page shortcut grid density (`4 Columns` <-> `5 Columns`) animation reset (`src/chrome_renderer_hits.cpp`): checked `m_lastQlGridCols != cols` so switching grid columns resets spring positions cleanly.
  - Fixed live Ad Shield & Cosmetic Hiding sync (`src/window_actions.cpp`, `src/tab_manager_ram.cpp`): calling **Resume Shield** (`unwhitelist_site`), toggling Shield from an internal page, or toggling **Cosmetic Hiding** now immediately updates `WebResourceRequested` filters and `bb-cosmetic-hide` styles across all open web tabs (`SyncCosmeticHidingToTabs()`).
  - Fixed Quick Switcher (`Ctrl+K`) Option 3 input background seam (`RGB(15, 22, 35)`), added DWM dark frame attribute, and clamped position inside `mi.rcWork` (`src/ui_popups_menus.cpp`).
  - Tracked `m_lastNativeStartVisible` in `BrowserWindow` so navigating back to `browsebai://newtab` always repositions `m_startSearchEdit` after window resizes, and killed `kHoverWakeTimerId` & `kConfigSaveTimerId` cleanly on `WM_DESTROY`.
  - Added `D2D1_DRAW_TEXT_OPTIONS_CLIP` to remaining banner and placeholder text draws in `chrome_renderer_tabs.cpp` and `chrome_renderer_start.cpp`.
- Deep Optimizations & Code Cleanup:
  - Fixed host-boundary parsing in `ShouldBlockMetaSeenUrl()` and added zero-allocation `ShouldBlockMetaSeenUrlWide()` so lookalike domains (e.g. `fakefacebook.com`) never false-positive and `WebResourceRequested` skips per-request `WideToUtf8()` conversions. (`src/core_logic.hpp`, `src/core_shield.cpp`, `src/tab_manager_events.cpp`) to eliminate per-request `WideToUtf8()` heap conversions inside `WebResourceRequested` on Instagram/Facebook/Messenger.
  - Replaced remaining `IsInternalPageUrl(WideToUtf8(tab->url))` calls in `src/tab_manager.cpp` with zero-allocation `IsInternalPageUrlWide()`.
  - Cached Start Page brand, date-pill, and Recent Tabs text widths in `ChromeRenderer` (`m_cachedBrandTextW`, `m_cachedStartDateWidth`, `m_cachedRecentLblW`), removing 3 DirectWrite layout measurements per Start Page paint frame.
  - Removed dead `GetSearchEngineHomeUrl()` (0 callers in `src/` and `tests/`).
- Expanded pure-logic C++20 unit tests to 270 suites (all existing tests preserved intact).

## v3.6.1
- Added **Native Instagram, Facebook & Messenger Seen Blocker** inside BrowseBai's Shield & Settings:
  - Three independent persistent toggles (`seen_block_stories`, `seen_block_messages`, `seen_block_typing` in `config.ini` and Backup export/import): **Hide Story Seen**, **Hide Message Read Receipts**, and **Hide Typing Indicator**.
  - Accessible directly inside the **Shield flyout** whenever you are on Instagram, Facebook, or Messenger, and globally under **Settings -> Privacy & Shield -> Social Seen Blocker**.
  - Two-layer Meta-only interception (zero overhead on non-Meta websites): native C++ `WebResourceRequested` (`ShouldBlockMetaSeenUrl()`) + pre-paint main-world interceptor covering `fetch`, `XMLHttpRequest`, `navigator.sendBeacon`, MQTT-over-WebSocket (`WebSocket.prototype.send`), and `SharedWorker` `MessagePort.prototype.postMessage`, with instant live toggling on already-open tabs via `SyncMetaSeenBlockerToTabs()`.
- Fixed **Microsoft Edge Add-ons ("Incompatible with your browser") & Chrome Web Store one-click installs**:
  - Injects a floating **+ Add to BrowseBai** pill button on Edge Add-ons and Chrome Web Store detail pages (with SPA navigation tracking and per-session nonce authentication via `ParseStoreInstallMessage()`).
  - Bumped CRX store `prodversion` and WinHTTP User-Agent to Chrome `145.0.0.0` and added automatic cross-store fallback on HTTP 204/404.
- Improved **MV3 Extension Compatibility**:
  - Auto-reloads open web tabs after store installs, re-enabled background startup `WakeEnabledExtensions()` when enabled extensions exist, and added a non-destructive `chrome.tabs` compatibility shim (`query`, `reload`, `create`) inside `OpenExtensionPopup()`.
- Expanded pure-logic C++20 unit tests to 264 suites.

## v3.6.0
- Added **Custom Dark Direct2D Find-in-Page Bar (`Ctrl+F`)**:
  - Built `FindBarPopup` (`src/ui_popups.hpp`, `src/ui_popups_menus.cpp`) in Option 3 dark pill styling (`0x131B29` shell, `0x0F1623` recessed input, `0x28364B` border) with live match count (`3 / 12`), Match Case (`Aa`) toggle, Next/Previous arrows (`Enter`/`Shift+Enter`, `F3`/`Shift+F3`), and `Esc` close.
  - Wired WebView2's native `ICoreWebView2Find` (`ICoreWebView2_28` + `ICoreWebView2Environment15::CreateFindOptions`) with `put_SuppressDefaultFindDialog(TRUE)` and live `ActiveMatchIndexChanged` / `MatchCountChanged` updates.
  - Added **Find in page (`Ctrl+F`)** to the App Menu under **Page & Tools**.
- Upgraded **Link Preview Modal (`Shift+Click`)**:
  - Added Back (`←`), Forward (`→`), and **Copy** (with brief `Copied` confirmation) buttons plus live `HistoryChanged` navigation state.
  - Enabled Ad & Tracker Shield (`WebResourceRequested`) inside Link Preview windows using the shared cached 204 response.
  - Fixed re-entrant teardown in `NewWindowRequested` by deferring close and tab open via `PostMessageW(WM_APP + 77)`.
  - Eliminated header flicker and per-paint GDI allocations using `DibBackBuffer` + stock `DC_BRUSH`/`DC_PEN`.
- Engine & Responsiveness Optimizations:
  - Switched DirectComposition `Present1()` to `sync_interval = 0` (`src/chrome_renderer.cpp`) to eliminate UI-thread VBlank stalls while staying DWM VSync tear-free.
  - Cached the Ad Shield 204 COM response (`m_cachedBlockedResp`) and added a per-tab `shield_bypassed` flag for O(1) whitelist bypass on subresources.
  - Applied shared `ICoreWebView2Profile` preferences once per default profile instead of on every tab attach, and pre-configured pooled controllers (`DefaultBackgroundColor`, `IsStatusBarEnabled`, `IsSwipeNavigationEnabled`) at prewarm time.
  - Added safe `--renderer-process-limit=6` in Ultra-Light memory mode (`DefaultWebView2BrowserArgs(true)`).
  - Hardened `HandleBrowserProcessCrash()` to reset the cached 204 response, profile flag, Link Preview modal, and per-tab find wiring; removed dead `m_origFindProc` field and duplicate minimize cleanup line.
- Expanded pure-logic C++20 unit tests to 255 suites.

## v3.5.9
- Added **Quick Split-View Link Open**:
  - Right-click any link -> **Open link in Split View** (or click **Split View** inside the Link Preview Modal) to open the link directly beside your active tab via `TabManager::OpenLinkInSplitView()`.
- Added **Force-Paste & Copy-Unlock Toggle (`Ctrl+Shift+U`)**:
  - Persists per-site unlock rules (`copy_unlock=<host>` in `config.ini` and Backup export/import).
  - Unlocks right-click, text selection (`user-select: text !important`), copy, cut, paste, drag, and `Ctrl+C/V/X/A` on restrictive sites, and cleanly reverts without reload when toggled off.
  - Accessible from the **Shield flyout**, **App Menu -> Page & Tools**, and `Ctrl+Shift+U`.
- Added **Link Preview Modal (`Shift+Click`)**:
  - Hold `Shift` and click any `http`/`https` link (or right-click -> **Preview link**) to peek at it in a centered, rounded dark modal (`BrowseBaiLinkPreview`) with a native Option 3 header bar (**Split View**, **Open Tab**, **Close** / `Esc` / click-outside).
  - Authenticated with a per-session nonce + native `VK_SHIFT` check + `IsPreviewableLinkUrl()` validation, and releases 100% of its WebView2 controller RAM on close.
- Bug fixes & optimizations:
  - Fixed dangling pointers in `m_tabsById` on tab close (`CloseTab()` and `CloseTabEntryUnnotified()`).
  - Tracked `m_lastSplitViewVisible` in `BrowserWindow` so Split View layout and divider sync immediately when toggled from context menus or the preview modal.
  - Refreshed `cached_page_host` on SPA `SourceChanged` navigations and re-applied per-site Dark Mode / Copy-Unlock rules when the host changes.
  - Reused cached RAM metrics in `ShowAppMenuAt()` to avoid synchronous process enumeration when opening the App Menu.
- Expanded pure-logic C++20 unit tests to 249 suites.

## v3.5.8
- Upgraded **Windows Default Browser Setup** (`Settings -> General -> Browser Defaults`):
  - Full per-user (`HKCU`, no admin required) registration for `http`/`https` (`BrowseBaiURL` with `URL Protocol`), `.htm`/`.html`/`.shtml`/`.xhtml`/`.svg`/`.webp` (`BrowseBaiHTML`), and `.pdf` (`BrowseBaiPDF`) under `StartMenuInternet\BrowseBai\Capabilities` + `RegisteredApplications`, followed by `SHChangeNotify(SHCNE_ASSOCCHANGED)` so Windows recognizes BrowseBai immediately.
  - Opens Windows 11 directly to BrowseBai's Default Apps page (`ms-settings:defaultapps?registeredAppUser=BrowseBai`) with automatic fallback to `ms-settings:defaultapps` on Windows 10.
  - Added live status detection (`Default`, `Registered`, or `Not Set`) via `QueryDefaultBrowserStatus()` and a one-click **Unregister** button (`UnregisterDefaultBrowserUser()`) to cleanly remove all per-user registry entries.
  - Added `NormalizeShellLaunchTarget()` in `main.cpp` and `WM_COPYDATA` so links from apps like Discord and double-clicked local `.html`/`.pdf` files open cleanly in BrowseBai.
- Expanded pure-logic C++20 unit tests to 244 suites.

## v3.5.7
- Stability & lifetime safety:
  - Added `m_alive` lifetime guards to all remaining async extension callbacks (`EnableDetectedAt`, `enable_all_detected`, `install_ext_folder`, `toggle_ext`, `remove_ext`) and `IsWindow(hwnd)` + `m_alive` guard to the clear-on-exit `WM_CLOSE` callback.
  - Added `D2D1_DRAW_TEXT_OPTIONS_CLIP` across variable-length text draws in `AutocompletePopup`, `TabHoverCardPopup`, `ToastPopup`, `DarkContextMenuPopup`, `QuickSwitcherPopup`, and `MruStripPopup` so long strings never bleed outside popup frames.
  - Removed duplicate `#include <string_view>` in `src/chrome_renderer.hpp`.
- Unified Option 3 UI design & UX polish:
  - Matched Bookmarks Bar (`0x141C2B`), Vertical Tabs sidebar (`0x0C111C` rail, `0x0F1623` filter input, `0x161F2E` active tab), native popups (`0x131B29` / `0x28364B`), and internal pages + flyouts (`#0c111c` / `#131b29` / `#161f2e` / `#253247`) to one cohesive dark slate design system.
  - Added the cached 4-point sparkle icon (`m_sparkleGeom`) and `[Split]` / `[zZ]` indicators to Vertical Tabs, dimmed inactive tab close `X` buttons for calmer multi-tab strips, and gave the horizontal `+` button a rounded hover pill.
  - Added type-to-search anywhere on the native Start Page (`WM_CHAR` -> `FocusStartSearchEdit()`) and auto-focused search on Home / `Alt+Home`.
- Deeper runtime optimizations:
  - Replaced all 12 `std::to_string()` heap allocations in `SerializeSnapshotJson()` with zero-allocation `std::to_chars`.
  - Added zero-allocation `IsInternalPageUrlWide()` for `DocumentTitleChanged`, `WebMessageReceived`, and `OpenTabForNewWindowRequest`.
  - Cached the detected extension prompt banner string in `ChromeRenderer` and reused `t->cached_page_host` in tab hover cards.
- Expanded pure-logic C++20 unit tests to 240 suites.

## v3.5.6
- Made the native Start Page search bar directly typeable (`m_startSearchEdit` / `StartSearchEditProc`) with matching pill styling, accent focus ring, I-beam hover cursor, and full live autocomplete + web search suggestions anchored directly underneath the centered pill.
- Auto-focuses search immediately with zero clicks whenever you open a New Tab (`+` button, `Ctrl+T`, App Menu New Tab / InPrivate, or launching directly onto the Start Page) via `FocusNewTabSearch()`.
- Expanded pure-logic C++20 unit tests to 236 suites.

## v3.5.5
- Fixed right-edge clipping inside narrow scrollable web panels (such as Facebook Reels comment reactions) on Windows 10 by enabling 0px-layout-width overlay scrollbars (`FluentOverlayScrollbar`, `FluentScrollbar`, `OverlayScrollbar:mode/overlay`) via `DefaultWebView2BrowserArgs()` instead of classic 17px non-overlay scrollbars.
- Expanded pure-logic C++20 unit tests to 233 suites.

## v3.5.4
- GPU & Direct2D geometry optimizations:
  - Cached the Option 3 connected active tab fill and open shoulder/flare rim `ID2D1PathGeometry` (`EnsureActiveTabGeometry()`) keyed by quarter-pixel dimensions, eliminating per-frame `CreatePathGeometry` and tessellation while adding a crisp 1px edge highlight along the rounded shoulders and concave flares with zero bottom seam.
  - Pre-built the New Tab 4-point sparkle icon (`m_sparkleGeom`) in `BuildCachedGeometries()`, replacing 8 `DrawLine` calls per paint with a single `DrawGeometry`.
- Zero-allocation frame state & layout pass:
  - Converted all 12 read-only text fields in `ChromeRenderState` (and `TabManager::ActiveExtensionPopupId()`, `GetOrCreateTextLayout()`, `MeasureTextWidth()`, `GetOrLoadStartWallpaper()`) to `std::wstring_view` / `std::string_view`, removing per-frame heap copies during paints, animations, and drags.
  - Reused a single `BuildRenderState()` inside `LayoutControls()`, cached `m_cachedNavBarY` / `m_cachedNavBarH` so 60-144Hz `InvalidateLoadingProgressBar()` ticks run with zero layout recomputation, and added O(1) active-tab bookmark caching backed by `AppConfig::bookmarks_gen`.
- WebView2 COM/IPC & Win32 churn reduction:
  - Cached `last_bounds` and `last_visible` on `BrowserTab` (`ShouldSkipRectUpdate`, `ShouldSkipVisibilityUpdate`) so `LayoutVisibleControllers()` skips unchanged cross-process `put_Bounds()` and `put_IsVisible()` calls, and cached `m_lastUrlEditRect` / `m_lastVertFilterRect` to skip redundant `MoveWindow()` repaints.
  - Disabled unused desktop swipe navigation overhead via `ICoreWebView2Settings6::put_IsSwipeNavigationEnabled(FALSE)`.
- UX polish:
  - Added 150ms hover-to-wake (`kHoverWakeTimerId` + `TabManager::PreResumeTabById()`) for soft-suspended `[zZ]` tabs so clicking into sleeping background tabs feels instant.
- Expanded pure-logic C++20 unit tests to 232 suites.

## v3.5.3
- Implemented **Option 3 (Connected Tab + Grouped Nav Capsule)** top chrome redesign:
  - Connected rounded-shoulder active tab (`ID2D1PathGeometry` with smooth concave base flares) merging seamlessly into the unified `0x161F2E` slate navigation bar, with flat borderless inactive tabs on the `0x0C111C` tab strip and a crisp accent sparkle icon on New Tab.
  - Grouped the four navigation buttons (`Back`, `Forward`, `Reload`, `Home`) inside a recessed rounded pill capsule (`nav_group_pill`) with uniform thin-stroke (`1.35px`) minimalist icons and soft pill hover highlights.
  - Updated the address bar to a deep recessed full-pill (`0x0F1623`) with a subtle accent-tinted border and matched the native `EDIT` control background (`RGB(15, 22, 35)`) for seamless focus transitions.
- Expanded pure-logic C++20 unit tests to 227 suites.

## v3.5.2
- Fixed the App Menu **Bookmarks** quick-action tile text wrapping onto two lines (`Bookmark` / `s`) and colliding with the star icon: widened `AppMenuPopup` to `284px`, increased tile height to `46px` via `ComputeAppMenuQuickTileMetrics()`, set `m_tileFmt` to `10.5px` with `DWRITE_WORD_WRAPPING_NO_WRAP` and clipping, and enforced `NO_WRAP` on every remaining DirectWrite format in `app_menu.cpp` and `chrome_renderer.cpp`.
- Deep resource & memory optimizations (RAM, GPU VRAM, GDI handles, and background CPU):
  - Added `TrimSharedGpuMemory()` (`IDXGIDevice3::Trim()`) on window minimize to let the GPU driver reclaim D3D11/DXGI scratch VRAM immediately.
  - Released offscreen DIB back-buffers and Direct2D targets/brushes in `AutocompletePopup::Hide()`, `TabHoverCardPopup::Hide()`, and `ToastPopup::Hide()`, added `TrimResources()` across all 7 popup classes, and hid/trimmed every popup plus `m_autoPoolCache` on `WM_SIZE (SIZE_MINIMIZED)`.
  - Released the Start Page wallpaper D2D bitmap (~15 MB VRAM at 2560px) on minimize and added automatic async reload recovery (`NeedsStartWallpaperDecode()`) on restore or GPU device reset (`D2DERR_RECREATE_TARGET`).
  - Dropped both the active tab and split-view partner tab to `COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW` when minimized (preserving protected and audible tabs), capped WebView2 `--media-cache-size` to 32 MB, freed per-tab CPU buffers (`blocked_domains`, `last_stripped_url`) and pruned renderer favicons on Stage 2 hard-discard, skipped 30-second RAM counter polling while minimized, and removed a duplicate `TabHostUtf8()` call in `ApplySiteDarkMode()`.
- Expanded pure-logic C++20 unit tests to 225 suites.

## v3.5.1
- Cold startup & first-paint speedups:
  - Replaced the duplicate synchronous startup runtime scan in `wWinMain` with a fast `HasLocalWebView2LoaderDll()` check so the single async runtime scan runs after launch.
  - Moved `ShowWindow()` and `UpdateWindow()` ahead of background prep in `BrowserWindow::Create()`, and offloaded `SyncNativeMessagingHostsToEdge()`, UI sound WAV synthesis (`UiSoundEngine::AdoptPrewarmed`), custom Start Page wallpaper WIC decoding (`DecodeStartWallpaperFilePbgra`), and staged extension folder scanning onto `GlobalBgWorker()`.
- Rendering & hot-path responsiveness:
  - Replaced full-chrome invalidation during page loads (`kLoadAnimTimerId`) with a tight `InvalidateLoadingProgressBar()` strip via `ComputeLoadingBarDirtyRect()`.
  - Upgraded `ChromeRenderer::GetOrCreateTextLayout()` to an O(1) `std::list` LRU cache (192 entries).
  - Removed redundant 200ms chrome repaints on blocked ad requests now that the URL bar Shield button is icon-only.
- WebView2 network, IPC & memory optimizations:
  - Added zero-allocation stack-buffer host parsing (`ExtractAsciiHostFromWide()`) inside `WebResourceRequested`.
  - Eliminated triple `WideToUtf8()` conversion in `NavigationCompleted`, capped in-memory session history at 500 entries (`kMaxRuntimeHistoryItems`), and gated dark-mode/cosmetic removal `ExecuteScript` calls on per-tab injection flags (`dark_css_injected`, `cosmetic_css_injected`).
  - Restricted `kPreconnectScript` hover listeners to top-level frames (`window === window.top`) and gated cosmetic style injection when disabled.
  - Switched `PushSnapshotToInternalTabs()` to update only active/visible internal tabs and flyouts (marking background internal tabs dirty for lazy refresh on `ActivateTab()`).
  - Added O(1) `TabManager::FindTabById()` backed by `m_tabsById` and idle `PrewarmPooledController()` when on the native Start Page (outside `ultralight` mode).
- Bug fixes & structural refactors:
  - Added `m_alive` lifetime guards to async `GetInstalledExtensions` and `InstallExtensionFromFolder` callbacks and removed remaining UI-thread synchronous `SaveConfig()` calls.
  - Extracted `src/core_extensions.hpp` and `src/core_ui_math.hpp`, decomposed `ConfigureAttachedController()` into 5 `Wire*Events` helpers, split `src/tab_manager_flyouts.cpp` from `src/tab_manager_downloads.cpp`, and split `src/window_async.cpp` from `src/window_input.cpp`.
- Expanded pure-logic C++20 unit tests to 220 suites.

## v3.5.0
- Minimal icon-only Shield button in the URL bar: removed the `Shield: Active (N blocked)` pill text for a cleaner 24px icon-only button while moving the live blocked count into the hover tooltip.
- Codebase modularization for faster parallel MSVC `/MP` builds:
  - Split CRX/ZIP/PE archive helpers from `src/core_logic.cpp` into `src/core_extensions.cpp`.
  - Split `AttachWebViewToTab()` event wiring from `src/tab_manager.cpp` into `src/tab_manager_events.cpp`.
  - Split extension/quick-link/bookmark icon loaders and the Quick Link popup dialog from `src/browser_window.cpp` into `src/browser_window_icons.cpp`.
  - Split animation stepping and hit-region layout from `src/chrome_renderer_tabs.cpp` into `src/chrome_renderer_hits.cpp`.
  - Split `DarkContextMenuPopup` and `QuickSwitcherPopup` from `src/ui_popups.cpp` into `src/ui_popups_menus.cpp`.
  - Split `tests/test_browsebai.cpp` into modular test files (`test_main.cpp`, `test_core_logic.cpp`, `test_chrome_ui.cpp`, `test_v350_hygiene.cpp`).
- Runtime memory & safety improvements:
  - Replaced all 13 manual `new`/`delete` `PostMessageW` heap payloads with RAII `PostOwnedMessage<T>` (`src/win_msg_util.hpp`).
  - Added `TabHostUtf8()` to reuse `tab->cached_page_host` across zoom, dark mode, shield, and site-permission paths, and removed a duplicate `WideToUtf8()` conversion in `SaveSessionTabs()`.
  - Bounded `ChromeRenderer` Direct2D icon caches (`m_faviconCache` <= 128, `m_extIconCache` <= 64, `m_qlIconCache` <= 64) via `ShouldEvictCacheEntry()`.
  - Added a shared UI-thread `IWICImagingFactory` in `src/d2d_shared.hpp` (released cleanly on shutdown) for Start Page logo and wallpaper decoding.
- Compiler & CI hardening:
  - Resolved MSVC `/W4` warnings (`C4100` in `app_menu.cpp` and `chrome_renderer_tabs.cpp`, `C4018` in `config.cpp`) and enabled `/W4` on both `BrowseBai` and `BrowseBaiTests`.
  - Added `actions/cache@v4` for the pinned WebView2 SDK (`1.0.4402.50`) in `.github/workflows/release.yml` while preserving Authenticode verification on every run.
- Expanded pure-logic C++20 unit tests to 213 suites.

## v3.4.3
- Cleaned up the native Start Page bottom bar by removing the redundant Shield pill and Downloads button, leaving a single centered **Recent Tabs** capsule.
- Enlarged the Start Page inline brand header (`46px` BrowseBai logo + `44px` SemiBold title) with measured optical centering and updated grid spacing.
- Minimized and refined active tab indicator lines: removed the bulky 5.5px glow slab and 2.3px bar in favor of a subtle `0.85px` border and a razor-thin `1.25px` inset accent hairline, plus slimmer group-color and vertical-tab active indicators.
- Eliminated a temporary `std::wstring` allocation in pinned-tab fallback rendering.

## v3.4.2
- Fixed URL bar Shield pill text wrapping/clipping (`Shield: Active`) by enforcing `DWRITE_WORD_WRAPPING_NO_WRAP` across all badge/pill DirectWrite formats, adding `m_pillTextFormat` (11.5px Medium) and `MeasureTextWidth()` optical centering, and sizing the inline Shield pill cleanly for all blocked counts.
- Removed the extra Split View toolbar icon so the right toolbar stays minimal (`Downloads`, `Extensions`, `Menu`); **Split view** (`Ctrl+Shift+V`) remains cleanly accessible in the App Menu under **Tabs & Window**.
- Refined native Start Page placements and text alignment: mathematically centered the inline `[Logo] BrowseBai` header via DirectWrite metrics, harmonized the 580px search bar with the 620px 4-column shortcut grid, tightened the bottom **Recent Tabs** / **Downloads** dock to a compact 348px capsule with centered icon+label buttons, aligned the bottom-left **Shield** pill to the exact vertical center of the bottom dock, auto-sized the top-right date pill, and added a clean unfocused `"Search or enter address..."` placeholder in the Start Page URL bar.
- Fixed `Filter tabs...` left alignment in Vertical Tabs, added an `m_alive` lifetime guard on `Ctrl+Shift+Delete`, fixed `Ctrl+T` URL bar focus visibility, and synced Bookmarks Bar favicons immediately on `Ctrl+D`.
- Expanded pure-logic C++20 unit tests to 207 suites.

## v3.4.1
- Fixed self-updater `Win32 error 13` (`ERROR_INVALID_DATA`) rollback bug caused by `GetFileVersionInfoW` reading the running `BrowseBai.exe` image from memory via `LoadLibraryExW`: replaced with a pure-C++ PE `VS_FIXEDFILEINFO` parser (`ExtractPeFileVersionFromBytes`), direct SHA-256 post-copy verification, `FILE_SHARE_DELETE` shared reads with 5-attempt antivirus-lock retries, `ERROR_USER_MAPPED_FILE` deferred fallback, and exact stage diagnostics.
- Matched the native URL `EDIT` control background (`0x182233`) seamlessly to the v3.4.0 rounded address bar pill.
- Unified Start Page grid geometry (`ComputeStartPageGridLayout`) across paint, hit-testing, and 2D spring drag to eliminate vertical centering drift, cached wide Shield pill labels for zero-allocation 250Hz repaints, bounded `m_qlIconCache` to 64 entries, and removed string copies in `IsTabProtectedFromSleep()`.
- Expanded pure-logic C++20 unit tests to 204 suites.

## v3.4.0
- Redesigned top chrome and native Start Page around a compact, rounded minimal dark slate layout:
  - Sleek horizontal rounded tabs with a dual-layer glowing bottom accent bar on the active tab and minimal flat hover nav buttons.
  - Moved the Ad & Tracker Shield status pill inside the right side of the rounded address bar (`Shield: Active (N blocked)` on wide windows, adapting smoothly to a compact badge on narrow windows) and added a one-click **Split View** toggle button to the toolbar.
  - Rebuilt the native Start Page with an inline BrowseBai logo and title header, full-pill search bar (`Search...`), compact 42px horizontal pill shortcuts with `+ Add`, a bottom-centered **Recent Tabs** / **Downloads** quick-access dock, and a bottom-left Shield status pill.
- Expanded pure-logic C++20 unit tests to 200 suites.

## v3.3.2
- Fixed self-updater looping by closing all open BrowseBai windows (`CloseAllWindowsForUpdate`) before relaunching, always targeting `BrowseBai.exe` in the install folder, and extending `--updated-from-pid` wait to 15s.
- Hardened `DownloadAndApplyUpdate()` to skip unchanged files (`WebView2Loader.dll`) via SHA-256 comparison, verify the extracted and installed `BrowseBai.exe` PE file version (`DoesExeVersionSatisfyTag`) before restarting, and fall back cleanly to the deferred updater script if a file is locked.
- Expanded pure-logic C++20 unit tests to 195 suites.

## v3.3.1
- Routed webpage right-click menus through BrowseBai's compact, rounded `DarkContextMenuPopup` (24px rows, true Win10/Win11 rounded corners, 75ms fade-in, and in-place submenu navigation for extensions) with zero idle resource impact.
- Placed **Open link in new tab** in the first menu slot and made it open links in a background tab in the same window without switching away from the active page.
- Added OLE `IDropTarget` (`src/drop_target.hpp`) so websites, video links, and local files can be dragged directly onto both the **`+` New Tab** button (opens in a new tab) and the Start Page **`+ Add shortcut`** tile (saves a new shortcut) with live accent hover feedback.
- Expanded pure-logic C++20 unit tests to 193 suites.

## v3.3.0
- Added cross-window live tab merging: drag any tab into another open BrowseBai window's horizontal or vertical tab strip without reloading.
- Persisted pinned tab states, tab group names, group colors, and collapsed group states across session restarts (backward-compatible with legacy plain-URL sessions).
- Added one-click **Close Duplicate Tabs** to the tab right-click menu and Quick Switcher (`Ctrl+K`).
- Added Bookmarks Bar favicons powered by the async `.bbic` disk cache with zero network or WIC decode overhead.
- Major codebase and build hygiene upgrade: split `src/chrome_renderer.cpp` and `src/core_logic.cpp` into 3 modules each, extracted `BrowserWindow` methods into `src/browser_window.cpp`, added CMake precompiled headers (`target_precompile_headers`) and strict `/permissive-` conformance, deduplicated 6 popup DIB back-buffers into `src/dib_buffer.hpp`, added RAII `ScopedGdiObject` handle guards (`src/gdi_raii.hpp`), and switched vertical tab filtering to zero-allocation `MatchesTabFilterW`.
- Expanded pure-logic C++20 unit tests to 188 suites.

## v3.2.3
- Moved PC Runtime & Dependency Health scans and installers onto the background worker pool (`WM_APP_RUNTIME_RESULT`) so the UI never freezes.
- Expanded runtime health checks to 6 items: added D3D11/DirectComposition verification, `WebView2Loader.dll` PE version & size checks, and `%LocalAppData%\BrowseBai` storage writability probing.
- Hardened runtime installer downloads with HTTPS-only redirects, atomic `.part` writes, `"MZ"` PE header checks, exit-code validation, and temp cleanup.
- Added **Copy Diagnostics** button, dismissible Settings notice banner, Cosmetic Ad Element Hiding toggle, live RAM refresh, `Enter`-key submit on Settings inputs, and Registry-based IDM auto-detection.
- Expanded pure-logic C++20 unit tests to 181 suites.

## v3.2.2
- Added targeted DXGI dirty-rect hover and press invalidation (`InvalidateChromeRect` / `InvalidateHoverTransition`) to avoid full-window repaints on mouse movement.
- Upgraded hover hit-testing and active drag paint pacing to 250Hz (`4ms`) and tightened animation curves across tabs, sidebar, wheel scroll inertia, Start Page tiles, and 75ms popup fades.
- Fixed `kAutoRefreshTimerId` routing so auto-refresh tabs tick properly in `WM_TIMER`.

## v3.2.1
- Fixed Start Page shortcut and search bar horizontal alignment when Vertical Tabs are open.
- Added monitor refresh-rate-aware animation pacing (`DwmGetCompositionTimingInfo`), scoped 1ms timer precision (`timeBeginPeriod(1)` only while animating), and sub-millisecond QPC cubic ease-out popup fades.

## v3.2.0
- Added layered popup entrance animations across `AppMenuPopup`, `DarkContextMenuPopup`, `QuickSwitcherPopup`, and `MruStripPopup`.
- Added binary `.bbic` disk-cached favicons with async background loading and bounded 256-file cache pruning.
- Modularized `src/main.cpp` into `src/browser_window.hpp`, `src/window_actions.cpp`, and `src/window_input.cpp`.
- Added Start Page 4-column / 5-column grid density and Light/Medium/Deep wallpaper dimmer presets.
- Optimized JSON serialization (`AppendJsonEscaped` + `std::to_chars`), autocomplete filtering, and Release-safe CTest assertions.

## v3.1.0 - v3.1.2
- Upgraded chrome rendering to D3D11 + DirectComposition flip-model presentation with dirty-rect updates.
- Added smooth wheel scroll inertia, visual tab detach cue, floating `Ctrl+Tab` MRU strip, and a 16-shortcut Start Page with 2D spring drag-to-arrange.
- Restored `ExclusiveUserDataFolderAccess(TRUE)` with a non-blocking sharing-violation retry loop so WebView2 processes stay cleanly grouped under `BrowseBai.exe`.

## v3.0.0
- Rebuilt multi-window architecture into a true single-process model sharing one WebView2 environment and `AppConfig`.
- Replaced `.detach()` threads with `GlobalBgWorker()` and added browser process crash recovery.

## v1.x - v2.x
- Initial Win32 + Direct2D + WebView2 browser, native Chromium extension installer & local detector, two-stage RAM Guard, built-in Ad & Tracker Shield, Vertical Tabs, Split View, Compact Mode, custom Start Page, and GitHub Releases CNG SHA-256 auto-updater.
