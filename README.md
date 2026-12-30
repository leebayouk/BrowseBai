<div align="center">

<img src="docs/assets/browsebai-logo.png" alt="BrowseBai Logo" width="84" height="84" />

# BrowseBai

**Ultra-light, minimalist native C++20 Windows browser built with Win32, Direct3D 11 / DirectComposition, and Microsoft Edge WebView2.**

[![Latest Release](https://img.shields.io/github/v/release/leebayouk/BrowseBai?style=flat-square&color=38bdf8)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![Build Status](https://img.shields.io/github/actions/workflow/status/leebayouk/BrowseBai/release.yml?style=flat-square&label=MSVC%20x64%20CI)](https://github.com/leebayouk/BrowseBai/actions/workflows/release.yml)
[![Downloads](https://img.shields.io/github/downloads/leebayouk/BrowseBai/total?style=flat-square&color=818cf8)](https://github.com/leebayouk/BrowseBai/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-0ea5e9?style=flat-square)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-1e293b?style=flat-square)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![License: MIT](https://img.shields.io/github/license/leebayouk/BrowseBai?style=flat-square)](LICENSE)

[Download Latest Release](https://github.com/leebayouk/BrowseBai/releases/latest) · [Changelog](CHANGELOG.md) · [Report a Bug](https://github.com/leebayouk/BrowseBai/issues/new?template=bug_report.yml) · [Request a Feature](https://github.com/leebayouk/BrowseBai/issues/new?template=feature_request.yml)

</div>

---

BrowseBai strips away Chromium browser bloat by pairing a custom, hardware-accelerated Win32 + DirectComposition UI shell with the system Microsoft Edge WebView2 Evergreen Runtime. All windows and isolated profiles run inside a single native process, keeping idle RAM low and interactions fast.

## Highlights

### Ultra-Compact True OLED Interface
- **D3D11 + DirectComposition Flip-Model Chrome:** Frameless True OLED Stealth UI (with Classic Slate option), 1px specular highlights, surgical DXGI dirty-rect repaints, and 60fps eased transitions.
- **Ultra-Compact Mode (56px Chrome):** Slim 26px tab strip + 30px nav bar (or a single 32px top bar with Vertical Tabs `Ctrl+Shift+Y`), 26dp toolbar buttons, and a merged mini RAM/Boost pill that reclaims over 100dp of omnibox width.
- **Minimalist Progressive Toolbar:** Domain-only idle address bar (expands to full URL on hover or click), auto-hiding Forward button when unavailable, optional Home button toggle, optional Downloads icon auto-hide, and 3-way Bookmarks Bar (`Hidden`, `Start Page`, `Always`).
- **Window-Level Isolated Profiles:** Separate cookies, logins, and site storage per profile inside one shared WebView2 process, with a compact toolbar profile switcher pill and management in **Settings -> General -> Isolated Profiles**.
- **Smart Omnibox & Quick Switcher (`Ctrl+K`):** Accent focus halo, hover-only one-click Copy URL button, built-in search bangs (`@yt`, `@gh`, `@rd`, `@w`), and filterable Quick Switcher (`All`, `Audio`, `Sleeping`, `Bookmarks`).
- **Native Start Page:** Up to 16 shortcuts (4- or 5-column grid) with 2D spring drag-to-arrange and custom wallpapers with Light/Medium/Deep dimmer presets.

### Active RAM & Performance Engine
- **Zero-Cost Native Start Launch:** Defers WebView2 environment creation until you navigate to a web page or open an internal HTML page.
- **Instant Low-Memory Background Tabs:** Non-audible background tabs drop to WebView2 `MemoryUsageTargetLevel::LOW` immediately on tab switch, followed by Stage 1 `TrySuspend()` and Stage 2 hard-discard (also freeing decoded favicon RAM and GPU bitmaps), with a per-site **Never Sleep** exception list.
- **LRU Live-Tab Cap & Adaptive Polling:** Automatically hard-discards the oldest eligible idle tab past the live cap (default 10), trims host + GPU/D2D caches under memory pressure, and scales RAM polling automatically (5s in Boost Mode, 8s active, 25s unfocused, paused when minimized).
- **Live Performance Capsule & Task Manager (`Shift+Esc`):** One-click **Boost Mode (HighQoS)** and a live **RAM Badge** (click for `browsebai://tasks`, right-click to trim RAM/GPU caches, middle-click to toggle Boost).
- **Fullscreen Game Auto-EcoQoS:** Detects external fullscreen apps and games (`SHQueryUserNotificationState`) to drop background tabs to `LOW` and enable host EcoQoS automatically until you switch back.

### Privacy, Translation, Downloads & Extensions
- **Social Seen Blocker (FB / IG / Messenger) & YouTube Ad Guard:** Toggleable story seen, message read receipt, and typing indicator blocking alongside YouTube Ad Guard right in the Tools flyout and Settings.
- **Built-in Page Translator:** One-click and automatic full-page translation with target language selection in the Tools flyout.
- **Native Chromium Extensions:** Install from Chrome Web Store or Microsoft Edge Add-ons (URL or ID), `.zip` archives, or unpacked folders, with toolbar pinning.
- **Downloads & IDM Handoff:** Built-in download manager with custom folder support and optional automatic handoff to Internet Download Manager.
- **SHA-256 Verified Auto-Updater:** Checks GitHub Releases on launch and verifies downloads against `SHA256SUMS.txt` using Windows CNG before updating.

## Download & Quick Start

1. Download the latest `BrowseBai-v*-win64.zip` from [GitHub Releases](https://github.com/leebayouk/BrowseBai/releases/latest).
2. Extract the archive to any folder (keep `BrowseBai.exe` and `WebView2Loader.dll` together) and run `BrowseBai.exe`.

**Requirements:** Windows 10 or Windows 11 (64-bit) with [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section) (pre-installed on most Windows 10/11 PCs).

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+T` / `Ctrl+W` | Open new tab / Close active tab |
| `Ctrl+Shift+T` | Reopen last closed tab |
| `Ctrl+N` / `Ctrl+Shift+N` | Open new window / New InPrivate tab |
| `Ctrl+K` | Open Quick Switcher (`Tab` cycles All / Audio / Sleeping / Bookmarks) |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Cycle recently used tabs (MRU) |
| `Ctrl+1` .. `Ctrl+9` | Jump directly to tab 1–9 |
| `Ctrl+Shift+Y` | Toggle Vertical Tabs sidebar |
| `Ctrl+Shift+B` | Toggle Bookmarks Bar |
| `Ctrl+L` / `Alt+D` | Focus address bar |
| `Ctrl+F` | Find in page |
| `Ctrl+D` | Bookmark active page |
| `Ctrl+H` / `Ctrl+J` / `Ctrl+,` | Open History / Downloads / Settings |
| `Alt+M` | Mute / unmute active tab |
| `Ctrl+Shift+P` | Picture-in-Picture video |
| `Shift+Esc` | Open BrowseBai Task Manager |
| `F11` | Toggle borderless fullscreen |

## Build & Test from Source

BrowseBai uses CMake, C++20, and MSVC x64 (Visual Studio 2022/2026) with the Microsoft Edge WebView2 SDK (`1.0.4402.50`).

```powershell
# 1. Extract Microsoft.Web.WebView2 1.0.4402.50 NuGet package into third_party/webview2
# 2. Configure and build Release x64
cmake -S . -B build -A x64
cmake --build build --config Release --parallel -- /nr:false

# 3. Run all 354 pure-logic C++20 unit test suites
ctest --test-dir build -C Release --output-on-failure
```

## License

Released under the [MIT License](LICENSE).
