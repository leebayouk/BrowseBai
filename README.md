# BrowseBai

Ultra-light Windows browser built with **Win32 + Direct2D (C++20)** and **Microsoft Edge WebView2**.

## Features
- Compact frameless dark-mode horizontal tab bar with double-buffered cached Direct2D rendering
- Native Chromium extension support: install directly from Chrome Web Store or Microsoft Edge Add-ons (URL or ID), `.zip`, or unpacked folders
- Automatic extension detector with in-browser Enable / Disable prompt
- RAM Guard using WebView2 `TrySuspend()` / `Resume()` (preserves scroll and form state while sleeping idle tabs)
- True borderless fullscreen video (`ContainsFullScreenElementChanged` + `F11`)
- Tab audio indicator with one-click mute, middle-click tab close, double-click new tab, and crash recovery
- Built-in Settings, Bookmarks, History, Extensions, Downloads (with optional IDM handoff), Find in Page (`Ctrl+F`), and Zoom controls
- GitHub Releases auto-updater with Windows CNG SHA-256 verification
