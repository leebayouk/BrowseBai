<div align="center">

<img src="docs/assets/browsebai-logo.png" alt="BrowseBai Logo" width="88" height="88" />

# BrowseBai

**Fast, quiet, ultra-compact Windows browser built from scratch in C++20.**  
Native Win32 + Direct3D 11 / DirectComposition chrome paired with the system WebView2 Evergreen Runtime.

[![Latest Release](https://img.shields.io/github/v/release/leebayouk/BrowseBai?style=flat-square&color=38bdf8)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![Build Status](https://img.shields.io/github/actions/workflow/status/leebayouk/BrowseBai/release.yml?style=flat-square&label=MSVC%20x64%20CI)](https://github.com/leebayouk/BrowseBai/actions/workflows/release.yml)
[![Downloads](https://img.shields.io/github/downloads/leebayouk/BrowseBai/total?style=flat-square&color=818cf8)](https://github.com/leebayouk/BrowseBai/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-0ea5e9?style=flat-square)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-1e293b?style=flat-square)](https://github.com/leebayouk/BrowseBai/releases/latest)
[![License: MIT](https://img.shields.io/github/license/leebayouk/BrowseBai?style=flat-square)](LICENSE)

[Download Latest Release](https://github.com/leebayouk/BrowseBai/releases/latest) · [Changelog](CHANGELOG.md) · [Report a Bug](https://github.com/leebayouk/BrowseBai/issues/new?template=bug_report.yml) · [Request a Feature](https://github.com/leebayouk/BrowseBai/issues/new?template=feature_request.yml)

<br />

<img src="docs/assets/preview.png" alt="BrowseBai True OLED Ultra-Compact Preview" width="920" />

</div>

---

BrowseBai strips away Chromium desktop bloat by pairing a custom, hardware-accelerated Win32 + DirectComposition UI shell with the Microsoft Edge WebView2 Evergreen Runtime already on Windows. All windows and isolated profiles share a single native host process with zero-allocation hot-path rendering, active RAM trimming, and EcoQoS power management.

## Why BrowseBai?

| Pillar | What It Does |
| :--- | :--- |
| **Ultra-Compact OLED UI** | Frameless True OLED Stealth chrome (plus Classic Slate), **56px** Ultra-Compact horizontal bar (or **32px** single-row with Vertical Tabs), 26dp buttons, and a merged mini **RAM / Boost** pill. |
| **Quiet Progressive Toolbar** | Clean domain-only idle address bar (expands on hover or click), auto-hiding Forward button, optional Home/Downloads auto-hide, and 3-way Bookmarks Bar (`Hidden`, `Start Page`, `Always`). |
| **Active RAM & EcoQoS Engine** | Zero-cost Native Start launch, instant `LOW` memory target on background tabs, 2-stage suspend/discard with favicon GPU eviction, adaptive RAM polling, and automatic fullscreen game EcoQoS. |
| **Isolated Profiles** | Separate cookies, logins, and site storage per window inside one shared host process, switchable from the toolbar pill or **Settings -> General**. |
| **Daily Privacy & Utility** | Built-in **Meta / Social Seen Blocker** (Instagram, Facebook, Messenger stories, read receipts, and typing indicator), **YouTube Ad Guard**, **Page Translator**, **Chromium Extensions**, and **IDM handoff**. |

## Feature Breakdown

### Interface & Navigation
- **D3D11 + DirectComposition Flip-Model Chrome:** Surgical DXGI dirty-rect repaints, 1px specular highlights, zero-allocation omnibox and profile caching, and smooth 60fps transitions.
- **Horizontal & Vertical Tabs (`Ctrl+Shift+Y`):** Collapsible left tab rail with live tab filtering, pinned tabs, smooth wheel inertia, and direct `Ctrl+Tab` MRU switching.
- **Smart Omnibox & Quick Switcher (`Ctrl+K`):** Accent focus halo, hover-only Copy URL button, built-in search bangs (`@yt`, `@gh`, `@rd`, `@w`), and filterable Quick Switcher (`All`, `Audio`, `Sleeping`, `Bookmarks`).
- **Native Start Page:** Up to 16 quick links (4- or 5-column grid) with 2D spring drag-to-arrange, custom wallpapers with dimmer presets, and optional clock/header toggles.

### Performance & Memory
- **Instant Background Throttling:** Non-audible background tabs drop to `MemoryUsageTargetLevel::LOW` immediately, then step through Stage 1 `TrySuspend()` and Stage 2 hard-discard (also freeing decoded favicon RAM and D2D GPU bitmaps), with per-site **Never Sleep** protection.
- **Adaptive RAM Polling & Live Controls:** Scales background polling automatically (5s in Boost Mode, 8s active, 25s unfocused, paused when minimized). Left-click the RAM pill for `browsebai://tasks`, right-click to trim RAM and GPU caches immediately, or middle-click to toggle **Boost Mode (HighQoS)**.
- **LRU Live-Tab Cap & Pressure Trim:** Automatically discards the oldest eligible idle tab past the live cap (default 10) and trims host + GPU caches under system memory pressure.

### Privacy, Extensions & Updates
- **Social Seen Blocker & YouTube Ad Guard:** Toggle story seen, message read receipt, and typing indicator blocking alongside YouTube Ad Guard directly from the Tools flyout or Settings.
- **Built-in Page Translator:** One-click and automatic full-page translation with target language selection right inside the Tools flyout.
- **Native Chromium Extensions:** Install from Chrome Web Store or Microsoft Edge Add-ons (URL or ID), `.zip` archives, or unpacked folders, with toolbar pinning.
- **Downloads & SHA-256 Auto-Updater:** Custom download folder support, optional Internet Download Manager (IDM) auto-handoff, and Windows CNG SHA-256 verified GitHub Releases updates.

## Download & Quick Start

1. Download `BrowseBai-v*-win64.zip` from [GitHub Releases](https://github.com/leebayouk/BrowseBai/releases/latest).
2. Extract to any folder (keep `BrowseBai.exe` and `WebView2Loader.dll` together) and launch `BrowseBai.exe`.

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
| `Ctrl+Shift+M` | Open Isolated Profile switcher |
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

BrowseBai uses CMake, C++20, and MSVC x64 (Visual Studio 2022/2026) with the Microsoft Edge WebView2 SDK (`1.0.4443.33`).

```powershell
# 1. Extract Microsoft.Web.WebView2 1.0.4443.33 NuGet package into third_party/webview2
# 2. Configure and build Release x64
cmake -S . -B build -A x64
cmake --build build --config Release --parallel -- /nr:false

# 3. Run all 359 pure-logic C++20 unit test suites
ctest --test-dir build -C Release --output-on-failure
```

## License

Released under the [MIT License](LICENSE).
