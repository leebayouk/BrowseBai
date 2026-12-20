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

BrowseBai strips away Chromium browser bloat by pairing a custom, hardware-accelerated Win32 + DirectComposition UI shell with the system Microsoft Edge WebView2 Evergreen Runtime. All windows run inside a single native process sharing one WebView2 environment, keeping idle RAM low and interactions responsive.

## Highlights

### Rendering & Interface
- **D3D11 + DirectComposition Flip-Model Chrome:** Frameless dark-mode UI with targeted DXGI dirty-rect hover/press repaints, refresh-aware frame pacing, and 250Hz input/drag responsiveness.
- **Horizontal & Vertical Tabs (`Ctrl+Shift+Y`):** Collapsible left tab rail with live tab search, Compact Mode, smooth wheel inertia, visual tab detach cues, and a floating `Ctrl+Tab` MRU switcher.
- **Native Start Page:** Up to 16 shortcuts (4-column or 5-column grid density) with 2D spring drag-to-arrange, custom wallpapers with Light/Medium/Deep dimmer presets, and frosted accent themes.
- **Smooth Native Popups:** Layered 75ms cubic ease-out entrance fades across the app menu, dark context menus, Quick Switcher (`Ctrl+K`), and MRU strip.

### Memory & Speed
- **Single-Process Multi-Window & Live Tab Merging:** Open new windows (`Ctrl+N`), tear tabs out into standalone windows, or drag tabs back into another window's tab strip without reloading pages.
- **Two-Stage RAM Guard:** Stage 1 soft-suspends idle tabs via WebView2 `TrySuspend()` (preserving scroll and form state); Stage 2 hard-discards long-sleeping tabs to reclaim renderer RAM, with a per-site **Never Sleep** exception list.
- **Binary `.bbic` Favicon Disk Cache:** Async background loading and bounded caching of decoded favicons so restored tabs and shortcuts render icons immediately on launch.

### Privacy, Downloads & Extensions
- **Built-in Ad & Tracker Shield:** Native third-party ad/tracker request blocking, custom domain blocklist, optional cosmetic ad element hiding, per-site shield toggle, and automatic URL tracking-parameter stripping (`utm_*`, `fbclid`, `gclid`, `si`).
- **Native Chromium Extensions:** Install directly from the Chrome Web Store or Microsoft Edge Add-ons (URL or ID), `.zip` archives, or unpacked folders, plus automatic local extension detection.
- **Downloads & IDM Handoff:** Built-in download manager with custom download folder selection and optional automatic handoff to Internet Download Manager (auto-detected via Windows Registry) with size and file-type filters.

### System & Auto-Updater
- **Async 6-Point PC Runtime & Dependency Health:** Non-blocking scanner in **Settings -> System & Updates** that verifies WebView2 Evergreen, `WebView2Loader.dll` (size & PE version), Visual C++ v14 x64, D3D11/DirectComposition/Direct2D, WinHTTP/BCrypt, and Profile Storage writability, with one-click diagnostics copy and official installer launch.
- **Verified Auto-Updater:** Checks GitHub Releases on launch and verifies downloads with Windows CNG SHA-256 (`SHA256SUMS.txt`) before applying updates.

## Download & Quick Start

1. Download the latest `BrowseBai-v*-win64.zip` from [GitHub Releases](https://github.com/leebayouk/BrowseBai/releases/latest).
2. Extract the archive to any folder (keep `BrowseBai.exe` and `WebView2Loader.dll` together) and run `BrowseBai.exe`.

**Requirements:** Windows 10 or Windows 11 (64-bit) with [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section) (pre-installed on most Windows 10/11 PCs; BrowseBai can scan and install it from Settings if missing).

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+T` / `Ctrl+W` | Open new tab / Close active tab |
| `Ctrl+Shift+T` | Reopen last closed tab |
| `Ctrl+N` / `Ctrl+Shift+N` | Open new window / New InPrivate tab |
| `Ctrl+K` | Open Quick Switcher (tabs, bookmarks, commands) |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Cycle recently used tabs with MRU strip |
| `Ctrl+Shift+Y` | Toggle Vertical Tabs sidebar |
| `Ctrl+Shift+B` | Toggle Bookmarks Bar |
| `Ctrl+L` / `Alt+D` | Focus address bar |
| `Ctrl+F` | Find in page |
| `F11` | Toggle borderless fullscreen |

## Build & Test from Source

BrowseBai uses CMake, C++20, and MSVC x64 (Visual Studio 2022/2026) with the Microsoft Edge WebView2 SDK (`1.0.4402.50`).

```powershell
# 1. Extract Microsoft.Web.WebView2 1.0.4402.50 NuGet package into third_party/webview2
# 2. Configure and build Release x64
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

# 3. Run all 220 pure-logic C++20 unit test suites
ctest --test-dir build -C Release --output-on-failure
```

## License

Released under the [MIT License](LICENSE).
