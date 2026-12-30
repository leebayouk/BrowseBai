<div align="center">

<img src="docs/assets/browsebai-logo.png" alt="BrowseBai Logo" width="84" height="84" />

# BrowseBai

**Ultra-light, native C++20 Windows browser built with Win32, Direct3D 11 / DirectComposition, and Microsoft Edge WebView2.**

[![Latest Release](https://img.shields.io/github/v/release/leebayouk/BrowseBai?style=flat-square&color=38bdf8)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![Build Status](https://img.shields.io/github/actions/workflow/status/leebayouk/BrowseBai/release.yml?style=flat-square&label=MSVC%20x64%20CI)](https://github.com/leebayouk/BrowseBai/actions/workflows/release.yml)
[![Downloads](https://img.shields.io/github/downloads/leebayouk/BrowseBai/total?style=flat-square&color=818cf8)](https://github.com/leebayouk/BrowseBai/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-0ea5e9?style=flat-square)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-1e293b?style=flat-square)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![License: MIT](https://img.shields.io/github/license/leebayouk/BrowseBai?style=flat-square)](LICENSE)

[Download Latest Release](https://github.com/leebayouk/BrowseBai/releases/latest) · [Changelog](CHANGELOG.md) · [Report a Bug](https://github.com/leebayouk/BrowseBai/issues/new?template=bug_report.yml) · [Request a Feature](https://github.com/leebayouk/BrowseBai/issues/new?template=feature_request.yml)

</div>

---

BrowseBai strips away Chromium browser bloat by pairing a custom, hardware-accelerated Win32 + DirectComposition UI shell with the system Microsoft Edge WebView2 Evergreen Runtime. All windows run inside a single native process sharing one WebView2 environment, keeping idle RAM low and interactions fast.

## Highlights

### True OLED Stealth Interface & Motion
- **D3D11 + DirectComposition Flip-Model Chrome:** Frameless True OLED Stealth UI (with Classic Slate option), unified Navigation and Performance Capsules, 1px specular highlights, surgical DXGI dirty-rect hover repaints, and 60fps eased transitions.
- **Horizontal & Vertical Tabs (`Ctrl+Shift+Y`):** Collapsible left tab rail with live tab search, Compact Mode, Split View (`Ctrl+Shift+V`), animated 60fps favicon loading rings, tab groups, smooth wheel inertia, visual detach cues, and a `Ctrl+Tab` MRU switcher.
- **Smart Omnibox & Quick Switcher (`Ctrl+K`):** Accent focus halo, hover-only one-click Copy URL button, custom search keywords (`yt`, `gh`, `rd`, `w`), and clickable or `Tab`-cycled Quick Switcher filter chips (`All`, `Audio`, `Sleeping`, `Bookmarks`).
- **Native Start Page:** Up to 16 shortcuts (4- or 5-column grid) with 2D spring drag-to-arrange, custom wallpapers with Light/Medium/Deep dimmer presets, and ambient background effects.
- **Layered Native Popups:** 75ms ease-out entrance fades across the App Menu, dark context menus, Quick Switcher, MRU strip, Tab Hover Cards, and toasts.

### Active RAM & Performance Engine
- **Instant Low-Memory Background Tabs:** Non-audible background tabs drop to WebView2 `MemoryUsageTargetLevel::LOW` immediately on tab switch, followed by Stage 1 `TrySuspend()` (preserving scroll and form state) and Stage 2 hard-discard, with a per-site **Never Sleep** exception list.
- **LRU Live-Tab Cap & Pressure Auto-Trim:** Automatically hard-discards the oldest eligible idle tab when live WebView2 controllers exceed the cap (default 10), and automatically trims host + GPU/D2D caches when system RAM reaches 88%+ (with a 3-minute cooldown).
- **Live Performance Capsule & Task Manager (`Shift+Esc`):** One-click **Boost Mode (HighQoS)** and a live 5-second **RAM Badge** with hover breakdown (click for `browsebai://tasks`, right-click to trim RAM and GPU caches immediately with visual pulse feedback).
- **Fullscreen Game Auto-EcoQoS:** Detects external fullscreen apps and games (`SHQueryUserNotificationState`) to pause Start Page effects, drop background tabs to `LOW`, and enable host EcoQoS automatically until you switch back.
- **Memory Modes & Fast Caching:** Switch between **Balanced** and **Ultralight** right inside the Tools flyout, backed by an async binary `.bbic` favicon disk cache and coalesced WebView2 IPC snapshot updates.

### Privacy, Media, Downloads & Extensions
- **Built-in Ad Shield & YouTube Ad Guard:** Native third-party ad/tracker request blocking, custom domain blocklist, cosmetic ad hiding, and toggleable YouTube Ad Guard.
- **Tools Flyout & Social Utilities:** Quick access to Find, Reader Mode (`Alt+R`), Split View, Picture-in-Picture (`Ctrl+Shift+P`), Screenshot/PNG/PDF/Print, Volume Boost (100%/150%/200%), Page Translation, Native Dark Mode, Copy & Paste Unlock (`Ctrl+Shift+U`), and FB/IG Seen Blocker + Facebook Story saver.
- **Native Chromium Extensions:** Install directly from the Chrome Web Store or Microsoft Edge Add-ons (URL or ID), `.zip` archives, or unpacked folders, with automatic local extension detection.
- **Downloads & IDM Handoff:** Built-in download manager with custom folder support and optional automatic handoff to Internet Download Manager (auto-detected via Windows Registry) with size and file-type filters.

### System Health & Verified Updates
- **Async 6-Point PC Runtime Health:** Non-blocking scanner in **Settings -> System & Updates** that verifies WebView2 Evergreen, `WebView2Loader.dll`, Visual C++ v14 x64, D3D11/DirectComposition/Direct2D, WinHTTP/BCrypt, and Profile Storage writability.
- **SHA-256 Verified Auto-Updater:** Checks GitHub Releases on launch and verifies downloads against `SHA256SUMS.txt` using Windows CNG before updating.

## Download & Quick Start

1. Download the latest `BrowseBai-v*-win64.zip` from [GitHub Releases](https://github.com/leebayouk/BrowseBai/releases/latest).
2. Extract the archive to any folder (keep `BrowseBai.exe` and `WebView2Loader.dll` together) and run `BrowseBai.exe`.

**Requirements:** Windows 10 or Windows 11 (64-bit) with [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section) (pre-installed on most Windows 10/11 PCs; BrowseBai can scan and launch the official installer from Settings if missing).

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+T` / `Ctrl+W` | Open new tab / Close active tab |
| `Ctrl+Shift+T` | Reopen last closed tab |
| `Ctrl+N` / `Ctrl+Shift+N` | Open new window / New InPrivate tab |
| `Ctrl+K` | Open Quick Switcher (`Tab` cycles All / Audio / Sleeping / Bookmarks) |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Cycle recently used tabs with MRU strip |
| `Ctrl+Shift+V` | Toggle Split View |
| `Ctrl+Shift+Y` | Toggle Vertical Tabs sidebar |
| `Ctrl+Shift+B` | Toggle Bookmarks Bar |
| `Ctrl+L` / `Alt+D` | Focus address bar |
| `Ctrl+F` | Find in page |
| `Alt+R` | Toggle Reader Mode |
| `Alt+M` | Mute / unmute active tab |
| `Ctrl+Shift+P` | Picture-in-Picture video |
| `Ctrl+Shift+U` | Toggle Copy & Paste Unlock |
| `Shift+Click` | Open Link Preview modal |
| `Shift+Esc` | Open BrowseBai Task Manager |
| `Ctrl+/` | Open Keyboard Shortcuts cheat sheet |
| `F11` | Toggle borderless fullscreen |

## Build & Test from Source

BrowseBai uses CMake, C++20, and MSVC x64 (Visual Studio 2022/2026) with the Microsoft Edge WebView2 SDK (`1.0.4402.50`).

```powershell
# 1. Extract Microsoft.Web.WebView2 1.0.4402.50 NuGet package into third_party/webview2
# 2. Configure and build Release x64
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

# 3. Run all 417 pure-logic C++20 unit test suites
ctest --test-dir build -C Release --output-on-failure
```

## License

Released under the [MIT License](LICENSE).
