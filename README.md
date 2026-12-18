# BrowseBai

Ultra-light Windows browser built with **Win32 + Direct2D (C++20)**, **Microsoft Edge WebView2**, and **Brave's `adblock-rust` (v0.13.7)** engine.

## Features
- Compact top horizontal tab bar with frameless dark-mode window chrome and rounded corners
- Native Rust `adblock` network blocking + cosmetic CSS/scriptlet injection
- One-click per-site Shield toggle and EasyList + EasyPrivacy + uBlock Origin online filter sync
- Automatic idle tab suspender (frees background tab RAM after 10 minutes idle)
- Bookmarks, recent history, and keyboard shortcuts (`Ctrl+T`, `Ctrl+W`, `Ctrl+L`, `Ctrl+R`, `Ctrl+Tab`)
- Built-in GitHub Releases auto-updater with Windows CNG SHA-256 verification

## Building
GitHub Actions (`.github/workflows/release.yml`) automatically compiles the Rust adblock library and the Windows x64 `BrowseBai.exe` on `windows-latest`, runs both Rust and C++20 unit tests, and publishes `BrowseBai-vX.Y.Z-win64.zip` + `SHA256SUMS.txt` whenever a `v*` tag is pushed.
