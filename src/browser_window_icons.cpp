#include "browser_window.hpp"

namespace browsebai {

std::wstring BrowserWindow::MakeMonogram(const std::wstring& name) {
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

void BrowserWindow::StartStoreExtensionInstall(const std::string& url_or_id, ExtensionStoreKind store, bool auto_pin) {
    m_autoPinNextExt = auto_pin;
    m_bannerNotice = L"Installing extension from " +
        std::wstring(store == ExtensionStoreKind::EdgeAddons ? L"Microsoft Edge Add-ons..." : L"Chrome Web Store...");
    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, url_or_id, store]() {
        if (!alive->load(std::memory_order_acquire)) return;
        PostOwnedMessage(hwnd, WM_APP_STORE_RESULT, std::make_unique<StoreDownloadResult>(DownloadExtensionFromStore(url_or_id, store)), alive);
    });
}

void BrowserWindow::RememberSavedExtensionFolder(const std::filesystem::path& folder_path) {
    if (folder_path.empty()) return;
    const auto mf_dir = FindManifestFolder(folder_path);
    if (mf_dir.empty()) return;
    const auto clean = PrepareCleanExtensionFolder(mf_dir);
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

void BrowserWindow::ForgetSavedExtensionFolder(const std::string& ext_id, const std::string& ext_name) {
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

void BrowserWindow::DeduplicateInstalledExtensions(const std::string& preferred_id) {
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
            m_tabs->RemoveExtensionById(dup_w, [this, alive = m_alive, dup_id](bool ok, const std::wstring&) {
                if (!alive->load(std::memory_order_acquire)) return;
                if (ok) {
                    ForgetSavedExtensionFolder(dup_id, "");
                    PurgeStagedExtensionFiles(dup_id, "");
                }
            });
        }
    }
}

void BrowserWindow::RebuildPinnedExtensionBadges() {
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
            auto decoded = std::make_unique<std::vector<DecodedExtIcon>>();
            for (const auto& [id, name] : items) {
                if (!alive->load(std::memory_order_acquire)) break;
                DecodedExtIcon d;
                d.id = id;
                if (LoadExtensionIconPbgra(id, name, d.w, d.h, d.bgra)) {
                    decoded->push_back(std::move(d));
                }
            }
            PostOwnedMessage(hwnd, WM_APP_EXT_ICONS_READY, std::move(decoded), alive);
        });
    }
}

void BrowserWindow::RebuildQuickLinkIcons() {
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
            auto decoded = std::make_unique<std::vector<DecodedQuickLinkIcon>>();
            for (const auto& host : hosts) {
                if (!alive->load(std::memory_order_acquire)) break;
                DecodedQuickLinkIcon d;
                d.host = host;
                if (LoadQuickLinkFaviconPbgra(host, d.w, d.h, d.bgra)) {
                    decoded->push_back(std::move(d));
                }
            }
            PostOwnedMessage(hwnd, WM_APP_QL_ICONS_READY, std::move(decoded), alive);
        });
    }
}

void BrowserWindow::RebuildBookmarkIcons() {
    std::vector<std::string> to_load;
    std::vector<QuickLinkIconBadge> next;
    next.reserve(m_config.bookmarks.size());
    for (const auto& bm : m_config.bookmarks) {
        const std::string host = ExtractHost(WideToUtf8(bm.url));
        QuickLinkIconBadge badge;
        badge.host = host;
        bool found_prev = false;
        if (!host.empty()) {
            for (const auto& old_b : m_bookmarkIcons) {
                if (old_b.host == host && !old_b.icon_bgra.empty()) {
                    badge.icon_w = old_b.icon_w;
                    badge.icon_h = old_b.icon_h;
                    badge.icon_gen = old_b.icon_gen;
                    badge.icon_bgra = old_b.icon_bgra;
                    found_prev = true;
                    break;
                }
            }
            if (!found_prev && std::find(to_load.begin(), to_load.end(), host) == to_load.end()) {
                to_load.push_back(host);
            }
        }
        next.push_back(std::move(badge));
    }
    m_bookmarkIcons = std::move(next);
    if (!to_load.empty() && m_hwnd) {
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, hosts = std::move(to_load)]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto decoded = std::make_unique<std::vector<DecodedQuickLinkIcon>>();
            for (const auto& host : hosts) {
                if (!alive->load(std::memory_order_acquire)) break;
                DecodedQuickLinkIcon d;
                d.host = host;
                if (LoadCachedFaviconPbgra(host, d.w, d.h, d.bgra)) {
                    decoded->push_back(std::move(d));
                }
            }
            if (!decoded->empty()) {
                PostOwnedMessage(hwnd, WM_APP_BM_ICONS_READY, std::move(decoded), alive);
            }
        });
    }
}

void BrowserWindow::ClearDismissedForExtension(const std::string& ext_id, const std::string& ext_name) {
    if (!ext_id.empty()) m_config.dismissed_extensions.erase("id:" + ToLowerAscii(ext_id));
    if (!ext_name.empty()) m_config.dismissed_extensions.erase("name:" + ToLowerAscii(ext_name));
}

double BrowserWindow::ActiveTabBaselineZoom() const {
    if (!m_tabs) return 1.0;
    const auto* tab = m_tabs->ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return 1.0;
    return ClampDefaultZoom(m_config.default_zoom);
}


void BrowserWindow::HideAddQuickLinkPopup() {
    if (m_qlAddWnd && IsWindowVisible(m_qlAddWnd)) {
        ShowWindow(m_qlAddWnd, SW_HIDE);
    }
}

void BrowserWindow::ShowAddQuickLinkPopup() {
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
        SendMessageW(m_qlTitleEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
        SendMessageW(m_qlTitleEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. YouTube"));
        SetWindowLongPtrW(m_qlTitleEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origQlEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_qlTitleEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc)));

        m_qlUrlEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            static_cast<int>(26 * s), static_cast<int>(142 * s), pw - static_cast<int>(52 * s), static_cast<int>(22 * s),
            m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_qlUrlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
        SendMessageW(m_qlUrlEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. https://youtube.com"));
        SetWindowLongPtrW(m_qlUrlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowLongPtrW(m_qlUrlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc));

        HWND cancel_btn = CreateWindowExW(
            0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pw - static_cast<int>(226 * s), static_cast<int>(188 * s), static_cast<int>(88 * s), static_cast<int>(32 * s),
            m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlCancelBtnId)), m_hInst, nullptr);
        SendMessageW(cancel_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);

        HWND save_btn = CreateWindowExW(
            0, L"BUTTON", L"Save Shortcut",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pw - static_cast<int>(130 * s), static_cast<int>(188 * s), static_cast<int>(112 * s), static_cast<int>(32 * s),
            m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlSaveBtnId)), m_hInst, nullptr);
        SendMessageW(save_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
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

void BrowserWindow::SaveQuickLinkFromPopup() {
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
        ++m_config.bookmarks_gen;
        RebuildBookmarkIcons();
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


LRESULT CALLBACK BrowserWindow::QuickLinkEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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

LRESULT CALLBACK BrowserWindow::QuickLinkAddWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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

        FillRect(dc, &rc, self->m_qlBgBrush ? self->m_qlBgBrush.Get() : self->m_editBgBrush.Get());

        HGDIOBJ old_pen = SelectObject(dc, self->m_qlBorderPen ? static_cast<HGDIOBJ>(self->m_qlBorderPen.Get()) : GetStockObject(DC_PEN));
        HGDIOBJ old_br = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);

        SelectObject(dc, self->m_qlFieldBrush ? self->m_qlFieldBrush.Get() : self->m_editBgBrush.Get());
        const int r_px = static_cast<int>(std::lround(10.0f * s));
        RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(78 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(112 * s), r_px, r_px);
        if (self->m_renamingGroupName.empty()) RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(136 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(170 * s), r_px, r_px);
        SelectObject(dc, old_br);
        SelectObject(dc, old_pen);

        SetBkMode(dc, TRANSPARENT);
        HFONT title_font = self->m_qlTitleFont.Get();
        HFONT lbl_font = self->m_qlLabelFont.Get();

        HGDIOBJ old_f = SelectObject(dc, title_font ? title_font : self->m_editFont.Get());
        SetTextColor(dc, RGB(241, 245, 249));
        RECT tr{static_cast<int>(18 * s), static_cast<int>(14 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(36 * s)};
        const wchar_t* hdr_t = !self->m_renamingGroupName.empty() ? L"Rename Tab Group"
            : (self->m_editingBookmarkIndex >= 0 ? L"Edit Bookmark"
            : (self->m_editingQuickLinkIndex >= 0 ? L"Edit Quick Link" : L"Add Start Page Shortcut"));
        DrawTextW(dc, hdr_t, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, lbl_font ? lbl_font : self->m_editFont.Get());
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
        return reinterpret_cast<LRESULT>(self->m_editBgBrush.Get());
    }
    if (msg == WM_DRAWITEM) {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (dis && (dis->CtlID == kQlSaveBtnId || dis->CtlID == kQlCancelBtnId)) {
            HDC dc = dis->hDC;
            RECT r = dis->rcItem;
            const float s = self->m_renderer.Metrics().scale;
            const bool is_save = (dis->CtlID == kQlSaveBtnId);
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

            FillRect(dc, &r, self->m_qlBgBrush ? self->m_qlBgBrush.Get() : reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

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
            HGDIOBJ old_f = SelectObject(dc, self->m_editFont.Get());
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


} // namespace browsebai
