#include "browser_window.hpp"

namespace browsebai {

void BrowserWindow::HandleRightClickContextMenu(int px, int py) {
    if (!m_tabs) return;
    const auto hit = m_renderer.HitTestPoint(static_cast<float>(px), static_cast<float>(py));
    POINT pt{px, py};
    ClientToScreen(m_hwnd, &pt);
    const float sc = m_renderer.Metrics().scale;
    const uint32_t acc = ActiveAccentRgb();

    if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
        hit.index < static_cast<int>(ActiveBookmarks().size())) {
        const int bm_idx = hit.index;
        std::vector<DarkContextMenuItem> items = {
            {1, L"Open in New Tab", L"", false, false, false, false},
            {2, L"Edit Bookmark...", L"", false, false, false, false},
            {3, L"Copy Link", L"", false, false, false, false},
            {0, L"", L"", true, false, false, false},
            {4, L"Remove Bookmark", L"", false, false, true, false},
        };
        m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, bm_idx](int cmd) {
            auto& bms = ActiveBookmarks();
            if (!m_tabs || bm_idx < 0 || bm_idx >= static_cast<int>(bms.size())) return;
            if (cmd == 1) {
                m_tabs->CreateTab(bms[static_cast<size_t>(bm_idx)].url, false, false);
            } else if (cmd == 2) {
                m_editingBookmarkIndex = bm_idx;
                ShowAddQuickLinkPopup();
            } else if (cmd == 3) {
                CopyTextToClipboard(m_hwnd, bms[static_cast<size_t>(bm_idx)].url);
                ShowToast(L"Copied bookmark link.");
            } else if (cmd == 4) {
                bms.erase(bms.begin() + bm_idx);
                SaveActiveBookmarks();
                RebuildBookmarkIcons();
                m_renderer.MarkHitsDirty();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
            }
        });
        return;
    }
    if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
        hit.index < static_cast<int>(m_config.quick_links.size())) {
        const int ql_idx = hit.index;
        std::vector<DarkContextMenuItem> items = {
            {1, L"Open in New Tab", L"", false, false, false, false},
            {4, L"Edit Quick Link...", L"", false, false, false, false},
            {2, L"Remove Quick Link", L"", false, false, true, false},
            {0, L"", L"", true, false, false, false},
            {3, L"Reset Default Quick Links", L"", false, false, false, false},
        };
        m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, ql_idx](int cmd) {
            if (!m_tabs) return;
            if (cmd == 1 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(ql_idx)].url, true, false);
            } else if (cmd == 4 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                m_editingQuickLinkIndex = ql_idx;
                ShowAddQuickLinkPopup();
            } else if (cmd == 2 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                m_config.quick_links.erase(m_config.quick_links.begin() + ql_idx);
                m_config.quick_links_customized = true;
                ScheduleConfigSave();
                RebuildQuickLinkIcons();
                m_renderer.MarkHitsDirty();
                InvalidateAllChrome();
            } else if (cmd == 3) {
                m_config.quick_links = DefaultQuickLinks();
                m_config.quick_links_customized = false;
                ScheduleConfigSave();
                RebuildQuickLinkIcons();
                m_renderer.MarkHitsDirty();
                InvalidateAllChrome();
            }
        });
        return;
    }
    if (hit.kind == HitKind::ShieldToggle) {
        POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
        ClientToScreen(m_hwnd, &anc);
        m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "shield", sc);
        return;
    }
    if (hit.kind == HitKind::Bookmark) {
        m_tabs->ToggleActiveTabBookmark();
        InvalidateAllChrome();
        return;
    }
    if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
        const auto pe = m_pinnedBadges[static_cast<size_t>(hit.index)];
        const D2D1_RECT_F badge_rc = hit.rect;
        std::vector<DarkContextMenuItem> items = {
            {1, L"Open Extension Popup", L"", false, false, false, false},
            {4, L"Open in New Tab", L"", false, false, false, false},
            {0, L"", L"", true, false, false, false},
            {2, pe.enabled ? L"Disable Extension" : L"Enable Extension", L"", false, false, false, false},
        };
        if (IsValidExtensionId(WideToUtf8(pe.id))) {
            items.push_back({5, L"Repair / Reinstall", L"", false, false, false, false});
        }
        items.push_back({3, L"Unpin from Toolbar", L"", false, false, true, false});
        m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, true, sc, acc, std::move(items), [this, pe, badge_rc](int cmd) {
            if (!m_tabs) return;
            if (cmd == 1) {
                auto info = GetCachedExtensionLaunchInfo(pe.id, pe.name);
                POINT anc{static_cast<LONG>(badge_rc.right), static_cast<LONG>(badge_rc.bottom + 4.0f)};
                ClientToScreen(m_hwnd, &anc);
                m_tabs->OpenExtensionPopup(m_hInst, anc.x, anc.y, pe.id, pe.name, pe.enabled, info.url, m_renderer.Metrics().scale);
            } else if (cmd == 4) {
                auto info = GetCachedExtensionLaunchInfo(pe.id, pe.name);
                if (!info.url.empty()) m_tabs->CreateTab(info.url, true, false);
                else m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
            } else if (cmd == 2) {
                HandleInternalUiAction("toggle_ext", WideToUtf8(pe.id) + (pe.enabled ? "::0" : "::1"));
            } else if (cmd == 5) {
                StartStoreExtensionInstall(WideToUtf8(pe.id), ExtensionStoreKind::ChromeWebStore, true);
            } else if (cmd == 3) {
                HandleInternalUiAction("pin_ext", WideToUtf8(pe.id) + "::0");
            }
        });
        return;
    }
    if ((hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) &&
        hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
        const int tidx = hit.index;
        const auto& tab = m_tabs->Tabs()[static_cast<size_t>(tidx)];
        std::vector<DarkContextMenuItem> items = {
            {1, tab->is_pinned ? L"Unpin Tab" : L"Pin Tab", L"", false, tab->is_pinned, false, false},
            {2, tab->is_muted ? L"Unmute Tab" : L"Mute Tab", L"", false, tab->is_muted, false, false},
            {3, L"Duplicate Tab", L"", false, false, false, false},
            {17, L"Keep Site Awake (RAM Guard)", L"", false, m_tabs->IsTabProtectedFromSleep(tab.get()), false, false},
            {6, L"New InPrivate Tab", L"Ctrl+Shift+N", false, false, false, false},
        };
        if (tidx != m_tabs->ActiveIndex() && !tab->is_suspended && !tab->is_internal_page && !tab->is_native_start) {
            items.push_back({16, L"Put Tab to Sleep", L"", false, false, false, false});
        }
        items.push_back({0, L"", L"", true, false, false, false});
        items.push_back({4, L"Close Other Tabs", L"", false, false, true, false});
        items.push_back({5, L"Close Tabs to Right", L"", false, false, true, false});
        items.push_back({18, L"Close Duplicate Tabs", L"", false, false, true, false});

        m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, tidx](int cmd) {
            if (!m_tabs || tidx < 0 || tidx >= static_cast<int>(m_tabs->Tabs().size())) return;
            if (cmd == 1) { m_tabs->ToggleTabPin(tidx); LayoutControls(); }
            else if (cmd == 2) m_tabs->ToggleTabMute(tidx);
            else if (cmd == 3) m_tabs->DuplicateTab(tidx);
            else if (cmd == 4) m_tabs->CloseOtherTabs(tidx);
            else if (cmd == 5) m_tabs->CloseTabsToRight(tidx);
            else if (cmd == 18) {
                const size_t closed_dups = m_tabs->CloseDuplicateTabs();
                ShowToast(closed_dups > 0 ? (L"Closed " + std::to_wstring(closed_dups) + L" duplicate tab(s).") : L"No duplicate tabs found.");
            }
            else if (cmd == 6) m_tabs->CreateTab(m_config.home_url, true, true);
            else if (cmd == 16) { if (m_tabs->SleepTab(tidx)) ShowToast(L"Tab put to sleep to free RAM."); }
            else if (cmd == 17) { const bool prot = m_tabs->ToggleSiteProtectedForTab(tidx); ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management."); }
        });
        return;
    }
    if (hit.kind == HitKind::None && m_tabs->IsActiveTabNativeStart()) {
        const int top_h = m_renderer.TopChromeTotalHeight(false, EffectiveBookmarksBarVisible(), HasUpdateBanner(),
                                                          HasPermissionBanner(), HasExtensionPromptBar(),
                                                          m_config.vertical_tabs_enabled, m_config.compact_mode);
        const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
        if (py >= top_h && px >= left_w) {
            std::vector<DarkContextMenuItem> items = {
                {2, L"Choose Custom Wallpaper...", L"", false, false, false, false},
                {3, L"Customize Start Page...", L"", false, false, false, false},
            };
            m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this](int cmd) {
                if (!m_tabs) return;
                if (cmd == 2) {
                    HandleInternalUiAction("pick_start_wallpaper", "");
                } else if (cmd == 3) {
                    m_settingsCatTarget = "appearance";
                    ++m_settingsCatSeq;
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                }
            });
        }
    }
}

bool BrowserWindow::HandleAsyncAppMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& out_res) {
    (void)wp;
    switch (msg) {
        case WM_APP_INTERNAL_ACTION: {
            std::unique_ptr<PendingInternalAction> act(reinterpret_cast<PendingInternalAction*>(lp));
            if (act) HandleInternalUiAction(act->action, act->value);
            out_res = 0;
            return true;
        }

        case WM_APP_UPDATE_RESULT: {
            std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lp));
            if (res) {
                m_lastUpdate = *res;
                if (m_lastUpdate.update_available) {
                    m_updateBannerDismissed = false;
                    if (!m_updateInProgress) {
                        if (!m_skipAutoUpdate &&
                            ShouldAutoInstallUpdate(kAppVersionUtf8, m_lastUpdate.latest_tag,
                                                    m_config.last_update_attempt_tag,
                                                    m_config.auto_install_updates)) {
                            StartUpdateDownloadAsync();
                        } else if (!m_config.last_update_attempt_tag.empty() &&
                                   m_config.last_update_attempt_tag == m_lastUpdate.latest_tag) {
                            m_lastUpdate.message = L"Previous auto-update to " +
                                                   Utf8ToWide(m_lastUpdate.latest_tag) +
                                                   L" did not finish. Click Update Now to retry.";
                        }
                    }
                } else if (m_lastUpdate.checked && !m_config.last_update_attempt_tag.empty()) {
                    m_config.last_update_attempt_tag.clear();
                    ScheduleConfigSave();
                }
                LayoutControls();
                InvalidateAllChrome();
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_UPDATE_PROGRESS: {
            std::unique_ptr<UpdateProgressInfo> info(reinterpret_cast<UpdateProgressInfo*>(lp));
            if (info) {
                m_updatePercent = info->percent;
                m_updateStageText = info->stage_text;
                if (info->finished) {
                    m_updateInProgress = false;
                    if (info->success) {
                        if (!info->needs_relaunch && m_config.apply_update_on_exit && HasStagedUpdateForExit()) {
                            m_updateStagedForExit = true;
                            m_updateBannerDismissed = true;
                            m_lastUpdate.message = info->stage_text;
                            ShowToast(info->stage_text);
                            LayoutControls();
                            InvalidateAllChrome();
                            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                            out_res = 0;
                            return true;
                        }
                        if (m_tabs) {
                            m_tabs->SaveSessionTabs(true);
                            m_tabs->FlushDirtyConfig();
                        }
                        FlushConfigSave(true, true);
                        ReleaseSingleInstanceMutex();
                        DisableJobKillOnCloseForUpdate();
                        if (info->needs_relaunch) {
                            if (!LaunchUpdatedBrowseBai(GetCurrentProcessId())) {
                                m_updateErrorText = L"Updated files installed, but could not auto-relaunch. Please reopen BrowseBai.";
                                m_lastUpdate.message = m_updateErrorText;
                                LayoutControls();
                                InvalidateAllChrome();
                                out_res = 0;
                                return true;
                            }
                        }
                        CloseAllWindowsForUpdate();
                        out_res = 0;
                        return true;
                    }
                    m_updateErrorText = info->stage_text;
                    m_lastUpdate.message = info->stage_text;
                    m_bannerNotice = info->stage_text;
                }
                if (info->finished) {
                    LayoutControls();
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                } else {
                    StartTabAnimTimer();
                    InvalidateAllChrome();
                    const uint64_t now_ms = GetTickCount64();
                    if (m_tabs && (now_ms - m_lastUpdatePushMs) >= 250ULL) {
                        m_lastUpdatePushMs = now_ms;
                        m_tabs->PushSnapshotToInternalTabs();
                    }
                }
            }
            out_res = 0;
            return true;
        }

        case WM_APP_EXT_ICONS_READY: {
            std::unique_ptr<std::vector<DecodedExtIcon>> decoded(reinterpret_cast<std::vector<DecodedExtIcon>*>(lp));
            if (decoded && !decoded->empty()) {
                for (auto& d : *decoded) {
                    for (auto& b : m_pinnedBadges) {
                        if (b.id == d.id) {
                            b.icon_w = d.w;
                            b.icon_h = d.h;
                            b.icon_bgra = std::move(d.bgra);
                            b.icon_gen = ++m_extIconGen;
                            break;
                        }
                    }
                }
                InvalidateAllChrome();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_BM_ICONS_READY: {
            std::unique_ptr<std::vector<DecodedQuickLinkIcon>> decoded(reinterpret_cast<std::vector<DecodedQuickLinkIcon>*>(lp));
            if (decoded && !decoded->empty()) {
                bool changed = false;
                for (const auto& d : *decoded) {
                    for (auto& badge : m_bookmarkIcons) {
                        if (badge.host == d.host && !d.bgra.empty()) {
                            badge.icon_w = d.w;
                            badge.icon_h = d.h;
                            badge.icon_bgra = d.bgra;
                            badge.icon_gen = ++m_bmIconGen;
                            changed = true;
                        }
                    }
                }
                if (changed) {
                    m_renderer.MarkHitsDirty();
                    InvalidateAllChrome();
                }
            }
            out_res = 0;
            return true;
        }

        case WM_APP_QL_ICONS_READY: {
            std::unique_ptr<std::vector<DecodedQuickLinkIcon>> decoded(reinterpret_cast<std::vector<DecodedQuickLinkIcon>*>(lp));
            if (decoded && !decoded->empty()) {
                for (auto& d : *decoded) {
                    for (auto& b : m_quickLinkIcons) {
                        if (b.host == d.host) {
                            b.icon_w = d.w;
                            b.icon_h = d.h;
                            b.icon_bgra = d.bgra;
                            b.icon_gen = ++m_qlIconGen;
                        }
                    }
                }
                InvalidateAllChrome();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_SUGGEST_READY: {
            std::unique_ptr<WebSuggestPayload> payload(reinterpret_cast<WebSuggestPayload*>(lp));
            if (payload && payload->gen == m_suggestGen && ActiveSearchEdit() != nullptr && !payload->suggestions.empty()) {
                const std::string search_tpl = ResolveSearchTemplate(m_config.search_engine, m_config.custom_search_url);
                std::unordered_set<std::string> seen;
                for (const auto& it : m_autoItems) {
                    seen.insert(ToLowerAscii(it.title));
                    seen.insert(ToLowerAscii(it.url));
                }
                for (const auto& sug : payload->suggestions) {
                    if (m_autoItems.size() >= 7) break;
                    const std::string sl = ToLowerAscii(sug);
                    if (seen.contains(sl)) continue;
                    seen.insert(sl);
                    m_autoItems.push_back({"Search: " + sug, FormatSearchQueryUrl(search_tpl, sug), false});
                }
                RenderAutocompleteList();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_STORE_RESULT: {
            std::unique_ptr<StoreDownloadResult> res(reinterpret_cast<StoreDownloadResult*>(lp));
            if (res && m_tabs) {
                if (res->ok) {
                    const std::string ext_id_copy = res->extension_id;
                    const auto unpacked_copy = res->unpacked_dir;
                    const bool should_pin = m_autoPinNextExt;
                    m_autoPinNextExt = false;
                    ClearDismissedForExtension(ext_id_copy, "");
                    RememberSavedExtensionFolder(unpacked_copy);
                    ScheduleConfigSave();
                    m_tabs->InstallExtensionFromFolder(unpacked_copy, [this, alive = m_alive, ext_id_copy, should_pin](bool ok, const std::wstring& msg) {
                        if (!alive->load(std::memory_order_acquire)) return;
                        m_bannerNotice = msg;
                        if (ok && m_tabs) {
                            m_tabs->GetInstalledExtensions([this, alive, ext_id_copy, should_pin](std::vector<ExtensionInfo> exts) {
                                if (!alive->load(std::memory_order_acquire)) return;
                                std::wstring installed_name;
                                std::string installed_id = ext_id_copy;
                                // Match newly installed extension (by ID or last added) to auto-pin its logo
                                if (!exts.empty()) {
                                    for (const auto& e : exts) {
                                        if (WideToUtf8(e.id) == ext_id_copy) {
                                            installed_name = e.name;
                                            break;
                                        }
                                    }
                                    if (installed_name.empty()) {
                                        // Find any extension not in m_cachedExtensions
                                        for (const auto& e : exts) {
                                            const bool existed = std::any_of(m_cachedExtensions.begin(), m_cachedExtensions.end(),
                                                [&](const ExtensionInfo& old_e) { return old_e.id == e.id; });
                                            if (!existed) {
                                                installed_id = WideToUtf8(e.id);
                                                installed_name = e.name;
                                                break;
                                            }
                                        }
                                    }
                                }
                                m_cachedExtensions = std::move(exts);
                                DeduplicateInstalledExtensions(installed_id);
                                if (should_pin && !installed_id.empty() &&
                                    std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), installed_id) == m_config.pinned_extensions.end()) {
                                    m_config.pinned_extensions.push_back(installed_id);
                                    ScheduleConfigSave();
                                }
                                SyncNativeMessagingHostsToEdge();
    RebuildPinnedExtensionBadges();
                                LayoutControls();
                                InvalidateAllChrome();
                                if (m_tabs) {
                                    m_tabs->NotifyActiveStorePageInstalled(installed_id, installed_name);
                                    m_tabs->ForceReloadWebTabs();
                                    m_tabs->PushSnapshotToInternalTabs();
                                }
                            });
                        } else {
                            RefreshExtensionsAndMaybeDetect(false);
                        }
                    });
                } else {
                    m_autoPinNextExt = false;
                    m_bannerNotice = res->message;
                    m_tabs->PushSnapshotToInternalTabs();
                }
            }
            out_res = 0;
            return true;
        }

        case WM_APP_DETECT_RESULT: {
            std::unique_ptr<std::vector<DetectedExtension>> found(reinterpret_cast<std::vector<DetectedExtension>*>(lp));
            if (found) {
                m_detectedExtensions = std::move(*found);
                if (m_detectedExtensions.empty() && m_bannerNotice == L"Scanning PC for extensions...") {
                    m_bannerNotice = L"No new extensions detected on this PC.";
                }
                LayoutControls();
                InvalidateAllChrome();
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_FAVICON_READY: {
            std::unique_ptr<DecodedTabFaviconPayload> fav(reinterpret_cast<DecodedTabFaviconPayload*>(lp));
            if (fav && m_tabs) {
                m_tabs->ApplyDecodedFavicon(fav->tab_id, fav->w, fav->h, std::move(fav->bgra));
            }
            out_res = 0;
            return true;
        }

        case WM_APP_TRANSLATE_RESULT: {
            std::unique_ptr<TranslateResultPayload> tr(reinterpret_cast<TranslateResultPayload*>(lp));
            if (tr && m_tabs) {
                m_tabs->DeliverTranslationResult(tr->tab_id, tr->req_id, tr->translated, tr->ok);
            }
            out_res = 0;
            return true;
        }

        case WM_APP_RAM_READY: {
            const uint64_t prev_mb = m_cachedRamMb;
            m_cachedRamMb = static_cast<uint64_t>(wp);
            if (m_cachedRamMb != prev_mb && !m_isFullscreen && !m_isMinimized) {
                if ((prev_mb == 0) != (m_cachedRamMb == 0)) {
                    m_renderer.MarkHitsDirty();
                    LayoutControls();
                    InvalidateAllChrome();
                } else {
                    D2D1_RECT_F rrc{};
                    if (m_renderer.GetHitRect(HitKind::RamBadge, rrc)) {
                        InvalidateChromeRect(rrc, 6);
                    }
                }
                if (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->url == kTasksUrlW) {
                    m_tabs->PushSnapshotToInternalTabs();
                }
            }
            out_res = 0;
            return true;
        }

        case WM_APP_TAB_RAM_READY: {
            std::unique_ptr<std::vector<TabManager::TabRamAttributionItem>> items(
                reinterpret_cast<std::vector<TabManager::TabRamAttributionItem>*>(lp));
            if (items && m_tabs) {
                m_tabs->ApplyTabRamResults(*items);
            }
            out_res = 0;
            return true;
        }

        case WM_APP_NETWORK_CHANGED: {
            const uint64_t now_ms = GetTickCount64();
            if (m_tabs && ShouldHandleNetworkChange(now_ms, m_lastNetRecoveryMs)) {
                m_lastNetRecoveryMs = now_ms;
                m_tabs->RecoverAfterNetworkChange();
            }
            out_res = 0;
            return true;
        }

case WM_APP_WALLPAPER_READY: {
            std::unique_ptr<DecodedWallpaperPayload> wp_res(reinterpret_cast<DecodedWallpaperPayload*>(lp));
            if (wp_res && wp_res->path == m_config.start_wallpaper_path) {
                m_renderer.SetDecodedStartWallpaper(wp_res->path, wp_res->w, wp_res->h, wp_res->pbgra);
                InvalidateAllChrome();
            }
            out_res = 0;
            return true;
        }

        case WM_APP_SOUNDS_READY: {
            std::unique_ptr<PrewarmedSoundsPayload> snd(reinterpret_cast<PrewarmedSoundsPayload*>(lp));
            if (snd) {
                m_sounds.AdoptPrewarmed(std::move(snd->wavs));
            }
            out_res = 0;
            return true;
        }

        case WM_APP_EXT_FOLDERS_SYNC: {
            std::unique_ptr<ExtFolderSyncPayload> sync_p(reinterpret_cast<ExtFolderSyncPayload*>(lp));
            if (sync_p) {
                for (const auto& dir : sync_p->folders_to_remember) {
                    RememberSavedExtensionFolder(dir);
                }
            }
            out_res = 0;
            return true;
        }
        default:
            return false;
    }
}

} // namespace browsebai
