#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "bg_worker.hpp"
#include "window_dialogs.hpp"
#include "extension_store.hpp"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <shlwapi.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <fstream>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

void TabManager::ToggleTabMute(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    auto& tab = m_tabs[index];
    if (!tab->webview) return;
    ComPtr<ICoreWebView2_8> wv8;
    if (SUCCEEDED(tab->webview.As(&wv8)) && wv8) {
        const bool next = !tab->is_muted;
        wv8->put_IsMuted(next ? TRUE : FALSE);
        tab->is_muted = next;
        NotifyChanged(false);
    }
}

bool TabManager::HasAnyAudibleTab() const {
    for (const auto& t : m_tabs) {
        if (t && (t->is_playing_audio || t->is_muted)) return true;
    }
    return false;
}

void TabManager::TriggerActivePictureInPicture() {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page) return;
    tab->webview->ExecuteScript(
        L"(() => {"
        L"  if (document.pictureInPictureElement) { document.exitPictureInPicture().catch(()=>{}); return; }"
        L"  const v = document.querySelector('video');"
        L"  if (v && v.requestPictureInPicture) { v.requestPictureInPicture().catch(()=>{}); }"
        L"})();",
        nullptr);
}

const PendingPermissionPrompt* TabManager::ActivePermissionPrompt() const {
    return m_permQueue.empty() ? nullptr : &m_permQueue.front();
}

void TabManager::ResolvePendingPermission(bool allow, bool remember) {
    if (m_permQueue.empty()) return;
    auto prompt = std::move(m_permQueue.front());
    m_permQueue.erase(m_permQueue.begin());

    if (remember) {
        m_config.site_permissions[MakePermissionKey(prompt.host, prompt.kind)] = allow;
        if (m_onConfigDirty) m_onConfigDirty();
        else SaveConfig(m_config);
        PushSnapshotToInternalTabs();
    }
    if (prompt.args) {
        prompt.args->put_State(allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                                     : COREWEBVIEW2_PERMISSION_STATE_DENY);
    }
    if (prompt.deferral) {
        prompt.deferral->Complete();
    }
    NotifyChanged(false);
}

void TabManager::ToggleTabPin(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->is_pinned = !m_tabs[index]->is_pinned;
    NotifyChanged(false);
    SyncSessionTabsDebounced();
}

void TabManager::DuplicateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    CreateTab(m_tabs[index]->url, true, m_tabs[index]->is_private);
}

void TabManager::CloseTabEntryUnnotified(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_tabs.size()) || !m_tabs[static_cast<size_t>(idx)]) return;
    auto& tab = m_tabs[static_cast<size_t>(idx)];
    const int cid = tab->id;
    if (!tab->is_private && !tab->is_internal_page && !tab->is_native_start &&
        IsRestorableTabUrl(WideToUtf8(tab->url))) {
        m_closedTabs.push_back(tab->url);
        if (m_closedTabs.size() > 30) m_closedTabs.erase(m_closedTabs.begin());
    }
    RecycleOrCloseController(*tab);
    std::erase(m_mruTabIds, cid);
    m_tabsById.erase(cid);
    m_tabs.erase(m_tabs.begin() + idx);
    if (m_onTabClosed) m_onTabClosed(cid);
}

void TabManager::CloseOtherTabs(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int keep_id = m_tabs[static_cast<size_t>(index)]->id;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[static_cast<size_t>(i)]->id != keep_id && !m_tabs[static_cast<size_t>(i)]->is_pinned) {
            CloseTabEntryUnnotified(i);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)]->id == keep_id) { new_active = i; break; }
    }
    ActivateTab(new_active);
    SyncSessionTabsDebounced();
}

void TabManager::CloseTabsToRight(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    bool removed_any = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i > index; --i) {
        if (!m_tabs[static_cast<size_t>(i)]->is_pinned) {
            CloseTabEntryUnnotified(i);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    int new_active = std::min<int>(index, static_cast<int>(m_tabs.size()) - 1);
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)]->id == active_id) { new_active = i; break; }
    }
    ActivateTab(new_active);
    SyncSessionTabsDebounced();
}

void TabManager::AdjustZoom(double delta) {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    const double next_z = ClampZoomFactor(std::round((tab->zoom_factor + delta) * 100.0) / 100.0);
    tab->zoom_factor = next_z;
    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
    m_applyingZoom = true;
    tab->controller->put_ZoomFactor(next_z);
    m_applyingZoom = false;
    if (!tab->is_internal_page && !tab->is_native_start) {
        const std::string host = TabHostUtf8(*tab);
        if (!host.empty()) {
            const double def_z = ClampDefaultZoom(m_config.default_zoom);
            if (std::abs(next_z - def_z) <= 0.005) {
                m_config.zoom_by_host.erase(host);
            } else {
                m_config.zoom_by_host[host] = next_z;
            }
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::ResetZoom() {
    auto* tab = ActiveTab();
    if (!tab || !tab->controller) return;
    const double def_z = tab->is_internal_page ? 1.0 : ClampDefaultZoom(m_config.default_zoom);
    tab->zoom_factor = def_z;
    tab->suppress_zoom_until_ms = GetTickCount64() + 350;
    m_applyingZoom = true;
    tab->controller->put_ZoomFactor(def_z);
    m_applyingZoom = false;
    if (!tab->is_internal_page && !tab->is_native_start) {
        const std::string host = TabHostUtf8(*tab);
        if (!host.empty()) {
            m_config.zoom_by_host.erase(host);
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::SetDefaultZoom(double factor) {
    m_config.default_zoom = ClampDefaultZoom(factor);
    for (auto& tab : m_tabs) {
        if (!tab || !tab->controller || tab->is_internal_page || tab->is_native_start) continue;
        const std::string host = TabHostUtf8(*tab);
        if (!m_config.zoom_by_host.contains(host)) {
            tab->zoom_factor = m_config.default_zoom;
            tab->suppress_zoom_until_ms = GetTickCount64() + 350;
            m_applyingZoom = true;
            tab->controller->put_ZoomFactor(tab->zoom_factor);
            m_applyingZoom = false;
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::ClearSiteZoom(const std::string& host) {
    if (host.empty()) return;
    m_config.zoom_by_host.erase(host);
    const double def_z = ClampDefaultZoom(m_config.default_zoom);
    for (auto& tab : m_tabs) {
        if (!tab || !tab->controller || tab->is_internal_page || tab->is_native_start) continue;
        if (TabHostUtf8(*tab) == host) {
            tab->zoom_factor = def_z;
            tab->suppress_zoom_until_ms = GetTickCount64() + 350;
            m_applyingZoom = true;
            tab->controller->put_ZoomFactor(def_z);
            m_applyingZoom = false;
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

double TabManager::ActiveZoomFactor() const {
    const auto* tab = ActiveTab();
    return tab ? tab->zoom_factor : 1.0;
}

std::vector<BookmarkItem>& TabManager::ActiveBookmarks() {
    return (m_profileName.empty() || !m_profileData) ? m_config.bookmarks : m_profileData->bookmarks;
}

const std::vector<BookmarkItem>& TabManager::ActiveBookmarks() const {
    return (m_profileName.empty() || !m_profileData) ? m_config.bookmarks : m_profileData->bookmarks;
}

std::vector<HistoryItem>& TabManager::ActiveHistory() {
    return (m_profileName.empty() || !m_profileData) ? m_config.history : m_profileData->history;
}

const std::vector<HistoryItem>& TabManager::ActiveHistory() const {
    return (m_profileName.empty() || !m_profileData) ? m_config.history : m_profileData->history;
}

std::wstring& TabManager::ActiveDownloadDir() {
    return (m_profileName.empty() || !m_profileData) ? m_config.custom_download_dir : m_profileData->custom_download_dir;
}

const std::wstring& TabManager::ActiveDownloadDir() const {
    return (m_profileName.empty() || !m_profileData) ? m_config.custom_download_dir : m_profileData->custom_download_dir;
}

void TabManager::SaveProfileDataAsync() {
    if (m_profileName.empty() || !m_profileData) return;
    const uint64_t gen = NextProfileSaveGen(m_profileName);
    std::string pname = m_profileName;
    ProfileLocalData snap = *m_profileData;
    GlobalConfigWorker().Enqueue([pname = std::move(pname), snap = std::move(snap), gen]() {
        SaveProfileLocalDataIfLatest(pname, snap, gen);
    });
}

bool TabManager::IsActiveTabBookmarked() const {
    const auto& bms = ActiveBookmarks();
    if (bms.empty()) return false;
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start || tab->url.empty()) return false;
    if (m_bmCacheGen == m_config.bookmarks_gen && m_bmCacheUrl == tab->url) {
        return m_bmCacheResult;
    }
    bool found = false;
    for (const auto& bm : bms) {
        if (bm.url == tab->url) { found = true; break; }
    }
    m_bmCacheUrl = tab->url;
    m_bmCacheGen = m_config.bookmarks_gen;
    m_bmCacheResult = found;
    return found;
}

bool TabManager::ToggleActiveTabBookmark() {
    const auto* tab = ActiveTab();
    if (!tab || !IsRestorableTabUrl(WideToUtf8(tab->url))) return false;
    auto& bms = ActiveBookmarks();
    auto it = std::find_if(bms.begin(), bms.end(),
                           [&](const BookmarkItem& b) { return b.url == tab->url; });
    if (it != bms.end()) {
        bms.erase(it);
    } else {
        bms.push_back({tab->title, tab->url});
    }
    ++m_config.bookmarks_gen;
    if (!m_profileName.empty()) {
        SaveProfileDataAsync();
    } else if (m_onConfigDirty) {
        m_onConfigDirty();
    } else {
        SaveConfig(m_config);
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    return true;
}

const DownloadItem* TabManager::LatestDownload() const {
    return m_downloads.empty() ? nullptr : m_downloads.back().get();
}

void TabManager::ToggleDownloadPauseById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d || !d->op) return;
    if (d->status == DownloadStatus::InProgress) {
        if (SUCCEEDED(d->op->Pause())) {
            d->status = DownloadStatus::Paused;
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
        }
    } else if (d->status == DownloadStatus::Paused) {
        if (SUCCEEDED(d->op->Resume())) {
            d->status = DownloadStatus::InProgress;
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
        }
    }
}

bool TabManager::RetryDownloadById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d) return false;
    if (d->op) {
        BOOL can_resume = FALSE;
        if (SUCCEEDED(d->op->get_CanResume(&can_resume)) && can_resume) {
            if (SUCCEEDED(d->op->Resume())) {
                d->status = DownloadStatus::InProgress;
                d->speed_sample_ms = GetTickCount64();
                d->speed_sample_bytes = d->bytes_received;
                NotifyChanged(false);
                PushSnapshotToInternalTabs();
                return true;
            }
        }
    }
    if (d->url.empty()) return false;
    const std::wstring retry_url = d->url;
    CreateTab(retry_url, false, false, false);
    return true;
}

void TabManager::ShowPrintDialog() {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview) return;
    ComPtr<ICoreWebView2_16> wv16;
    if (SUCCEEDED(tab->webview.As(&wv16)) && wv16) {
        wv16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
    } else {
        tab->webview->ExecuteScript(L"window.print();", nullptr);
    }
}

void TabManager::ViewPageSource() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page) return;
    const std::string u = WideToUtf8(tab->url);
    if (u.starts_with("http://") || u.starts_with("https://")) {
        CreateTab(L"view-source:" + tab->url, true, tab->is_private);
    }
}

void TabManager::OpenDownloadFileById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d) return;
    std::error_code ec;
    const bool exists = !d->save_path.empty() && std::filesystem::exists(d->save_path, ec);
    if (CanOpenDownloadFile(d->status == DownloadStatus::Completed, !d->save_path.empty(), exists)) {
        ShellExecuteW(nullptr, L"open", d->save_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void TabManager::OpenDownloadFolderById(int dl_id) {
    auto* d = FindDownloadById(dl_id);
    if (!d || d->save_path.empty()) return;
    std::error_code ec;
    const std::filesystem::path p(d->save_path);
    if (std::filesystem::exists(p, ec)) {
        std::wstring arg = L"/select,\"" + d->save_path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    } else if (const auto dir = p.parent_path(); !dir.empty() && std::filesystem::exists(dir, ec)) {
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void TabManager::DismissDownloadById(int dl_id) {
    auto it = std::find_if(m_downloads.begin(), m_downloads.end(),
                           [&](const auto& ptr) { return ptr->id == dl_id; });
    if (it == m_downloads.end()) return;
    auto& d = *it;
    UnregisterDownloadTokens(*d);
    if (d->op && (d->status == DownloadStatus::InProgress || d->status == DownloadStatus::Paused)) {
        d->op->Cancel();
    }
    const std::wstring rem_path = d->save_path;
    m_downloads.erase(it);
    if (!rem_path.empty()) {
        auto sit = std::remove_if(m_config.saved_downloads.begin(), m_config.saved_downloads.end(),
                                  [&](const SavedDownloadItem& s) { return s.save_path == rem_path; });
        if (sit != m_config.saved_downloads.end()) {
            m_config.saved_downloads.erase(sit, m_config.saved_downloads.end());
            if (m_onConfigDirty) m_onConfigDirty();
        }
    }
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
}

void TabManager::SaveSessionTabs(bool flush_profile_disk) {
    auto& dst = (m_profileName.empty() || !m_profileData) ? m_config.session_tabs : m_profileData->session_tabs;
    std::vector<std::wstring> next;
    if (m_config.restore_session) {
        next.reserve(m_tabs.size());
        for (const auto& tab : m_tabs) {
            if (tab && !tab->is_private) {
                const std::string tab_u8 = WideToUtf8(tab->url);
                if (!IsRestorableTabUrl(tab_u8)) continue;
                SessionTabRecord rec;
                rec.url = tab_u8;
                rec.pinned = tab->is_pinned;
                const std::string encoded = SerializeSessionTabRecord(rec);
                if (!encoded.empty()) {
                    next.push_back(Utf8ToWide(encoded));
                }
            }
        }
    }
    const bool changed = (next != dst);
    if (changed) {
        dst = std::move(next);
    }
    if (!m_profileName.empty() && m_profileData) {
        if (flush_profile_disk) {
            SaveProfileLocalData(m_profileName, *m_profileData);
        } else if (changed) {
            SaveProfileDataAsync();
        }
    } else if (changed && m_onConfigDirty) {
        m_onConfigDirty();
    }
}

void TabManager::SyncSessionTabsDebounced() {
    const auto& dst = (m_profileName.empty() || !m_profileData) ? m_config.session_tabs : m_profileData->session_tabs;
    if (!m_config.restore_session && dst.empty()) return;
    SaveSessionTabs(false);
}

size_t TabManager::CloseDuplicateTabs() {
    if (m_tabs.size() <= 1) return 0;
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    std::vector<std::string> urls;
    urls.reserve(m_tabs.size());
    for (const auto& t : m_tabs) {
        urls.push_back(t ? WideToUtf8(t->url) : std::string{});
    }
    const auto dup_indices = FindDuplicateTabIndices(urls, m_activeIndex);
    size_t closed = 0;
    for (auto it = dup_indices.rbegin(); it != dup_indices.rend(); ++it) {
        const int idx = *it;
        if (idx < 0 || idx >= static_cast<int>(m_tabs.size()) || m_tabs.size() <= 1) continue;
        if (m_tabs[static_cast<size_t>(idx)] && m_tabs[static_cast<size_t>(idx)]->is_pinned) continue;
        CloseTabEntryUnnotified(idx);
        ++closed;
    }
    if (closed > 0) {
        int new_active = std::clamp(m_activeIndex, 0, static_cast<int>(m_tabs.size()) - 1);
        for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
            if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->id == active_id) {
                new_active = i;
                break;
            }
        }
        ActivateTab(new_active);
        SyncSessionTabsDebounced();
    }
    return closed;
}

void TabManager::ClearCacheOnExit(std::function<void(bool ok)> on_done) {
    auto profile2 = GetActiveProfile2();
    if (!profile2) {
        if (on_done) on_done(false);
        return;
    }
    // Strictly clear ONLY disk cache on exit (preserves cookies, active logins, history, saved passwords, downloads & DOM storage)
    const auto kinds = COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE;
    auto alive = m_alive;
    profile2->ClearBrowsingData(
        kinds,
        Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>(
            [alive, on_done](HRESULT err) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (on_done) on_done(SUCCEEDED(err));
                return S_OK;
            }).Get());
}

void TabManager::ClearBrowsingDataNow(std::function<void(bool ok)> on_done) {
    auto profile2 = GetActiveProfile2();
    if (!profile2) {
        if (on_done) on_done(false);
        return;
    }
    const auto kinds = static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(
        COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES |
        COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE |
        COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_DOM_STORAGE |
        COREWEBVIEW2_BROWSING_DATA_KINDS_DOWNLOAD_HISTORY);
    auto alive = m_alive;
    profile2->ClearBrowsingData(
        kinds,
        Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>(
            [this, alive, on_done](HRESULT err) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                const bool ok = SUCCEEDED(err);
                if (ok) {
                    m_config.saved_downloads.clear();
                    m_downloads.erase(
                        std::remove_if(m_downloads.begin(), m_downloads.end(),
                                       [](const std::unique_ptr<DownloadItem>& d) {
                                           return !d || (d->status != DownloadStatus::InProgress && d->status != DownloadStatus::Paused);
                                       }),
                        m_downloads.end());
                    if (m_onConfigDirty) m_onConfigDirty();
                }
                if (on_done) on_done(ok);
                return S_OK;
            }).Get());
}

ComPtr<ICoreWebView2Profile> TabManager::GetActiveProfile() const {
    auto extract_profile = [](ICoreWebView2* wv) -> ComPtr<ICoreWebView2Profile> {
        if (!wv) return nullptr;
        ComPtr<ICoreWebView2_13> wv13;
        if (FAILED(wv->QueryInterface(IID_PPV_ARGS(&wv13))) || !wv13) return nullptr;
        ComPtr<ICoreWebView2Profile> profile;
        if (FAILED(wv13->get_Profile(&profile))) return nullptr;
        return profile;
    };

    if (const auto* tab = ActiveTab(); tab && tab->webview) {
        if (auto p = extract_profile(tab->webview.Get())) return p;
    }
    for (const auto& t : m_tabs) {
        if (t && t->webview) {
            if (auto p = extract_profile(t->webview.Get())) return p;
        }
    }
    if (m_pooledWebView) {
        if (auto p = extract_profile(m_pooledWebView.Get())) return p;
    }
    if (m_extPopupWebView) {
        if (auto p = extract_profile(m_extPopupWebView.Get())) return p;
    }
    return nullptr;
}

ComPtr<ICoreWebView2Profile7> TabManager::GetActiveProfile7() const {
    auto profile = GetActiveProfile();
    if (!profile) return nullptr;
    ComPtr<ICoreWebView2Profile7> profile7;
    if (FAILED(profile.As(&profile7))) return nullptr;
    return profile7;
}

ComPtr<ICoreWebView2Profile2> TabManager::GetActiveProfile2() const {
    auto profile = GetActiveProfile();
    if (!profile) return nullptr;
    ComPtr<ICoreWebView2Profile2> profile2;
    if (FAILED(profile.As(&profile2))) return nullptr;
    return profile2;
}

void TabManager::InstallExtensionFromFolder(
    const std::filesystem::path& folder_path,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready yet.");
        return;
    }

    const auto manifest_dir = FindManifestFolder(folder_path);
    if (manifest_dir.empty()) {
        if (on_done) on_done(false, L"No manifest.json found in the selected extension folder.");
        return;
    }

    const auto clean_dir = PrepareCleanExtensionFolder(manifest_dir);
    if (clean_dir.empty()) {
        if (on_done) on_done(false, L"Failed to prepare clean extension folder.");
        return;
    }
    auto alive = m_alive;
    profile7->AddBrowserExtension(
        clean_dir.c_str(),
        Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
            [alive, on_done](HRESULT err, ICoreWebView2BrowserExtension* ext) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ext) {
                    LPWSTR name_raw = nullptr;
                    ext->get_Name(&name_raw);
                    std::wstring name = (name_raw && name_raw[0]) ? name_raw : L"Extension";
                    if (name_raw) CoTaskMemFree(name_raw);
                    if (on_done) {
                        on_done(true, L"Enabled extension: " + name + L". Reload open tabs to activate.");
                    }
                } else {
                    if (on_done) {
                        on_done(false, L"Failed to install extension (HRESULT " + std::to_wstring(err) + L").");
                    }
                }
                return S_OK;
            }).Get());
}

void TabManager::GetInstalledExtensions(std::function<void(std::vector<ExtensionInfo>)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done({});
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                std::vector<ExtensionInfo> out;
                if (SUCCEEDED(err) && list) {
                    UINT count = 0;
                    list->get_Count(&count);
                    for (UINT i = 0; i < count; ++i) {
                        ComPtr<ICoreWebView2BrowserExtension> ext;
                        if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                            ExtensionInfo info;
                            LPWSTR id_raw = nullptr, name_raw = nullptr;
                            BOOL enabled = TRUE;
                            ext->get_Id(&id_raw);
                            ext->get_Name(&name_raw);
                            ext->get_IsEnabled(&enabled);
                            if (id_raw) { info.id = id_raw; CoTaskMemFree(id_raw); }
                            if (name_raw) { info.name = name_raw; CoTaskMemFree(name_raw); }
                            info.enabled = (enabled == TRUE);
                            out.push_back(std::move(info));
                        }
                    }
                }
                if (on_done) on_done(std::move(out));
                return S_OK;
            }).Get());
}

void TabManager::SetExtensionEnabledById(
    const std::wstring& ext_id, bool enable,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready.");
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, enable, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false, L"Could not query installed extensions.");
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Enable(
                                enable ? TRUE : FALSE,
                                Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                    [alive, enable, on_done](HRESULT en_err) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (on_done) {
                                            on_done(SUCCEEDED(en_err),
                                                    SUCCEEDED(en_err)
                                                        ? (enable ? L"Extension enabled." : L"Extension disabled.")
                                                        : L"Failed to update extension state.");
                                        }
                                        return S_OK;
                                    }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false, L"Extension not found.");
                return S_OK;
            }).Get());
}

void TabManager::MarkExtensionsStartupComplete() {
    if (m_extensionsStartupReady) return;
    m_extensionsStartupReady = true;
    if (!m_extensionsWaking) {
        auto waiters = std::move(m_onExtensionsReady);
        m_onExtensionsReady.clear();
        for (auto& cb : waiters) {
            if (cb) cb();
        }
    }
}

void TabManager::WhenExtensionsReady(std::function<void()> cb) {
    if (!cb) return;
    if (!IsExtensionsWaking()) {
        cb();
        return;
    }
    m_onExtensionsReady.push_back(std::move(cb));
}

void TabManager::SoftReloadExtensionById(
    const std::wstring& ext_id,
    std::function<void(bool ok)> on_done) {
    if (m_extensionsWaking) {
        // Avoid colliding Enable(FALSE)/Enable(TRUE) calls: wait for active startup wake cycle to finish
        WhenExtensionsReady([on_done]() {
            if (on_done) on_done(true);
        });
        return;
    }
    auto profile7 = GetActiveProfile7();
    if (!profile7 || ext_id.empty()) {
        if (on_done) on_done(false);
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false);
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Enable(
                                FALSE,
                                Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                    [alive, ext, on_done](HRESULT dis_err) -> HRESULT {
                                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                                        if (FAILED(dis_err)) {
                                            if (on_done) on_done(false);
                                            return S_OK;
                                        }
                                        ext->Enable(
                                            TRUE,
                                            Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                                [alive, on_done](HRESULT en_err) -> HRESULT {
                                                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                                                    if (on_done) on_done(SUCCEEDED(en_err));
                                                    return S_OK;
                                                }).Get());
                                        return S_OK;
                                    }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false);
                return S_OK;
            }).Get());
}

void TabManager::WakeEnabledExtensions(std::function<void(int woke_count)> on_done) {
    if (m_extensionsWaking) {
        if (on_done) {
            WhenExtensionsReady([on_done]() { on_done(0); });
        }
        return;
    }
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        MarkExtensionsStartupComplete();
        if (on_done) on_done(0);
        return;
    }

    m_extensionsWaking = true;
    auto finish_wake = [this, on_done](int woke) {
        m_extensionsWaking = false;
        m_extensionsStartupReady = true;
        auto waiters = std::move(m_onExtensionsReady);
        m_onExtensionsReady.clear();
        for (auto& cb : waiters) {
            if (cb) cb();
        }
        if (on_done) on_done(woke);
    };

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, finish_wake](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    finish_wake(0);
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                std::vector<ComPtr<ICoreWebView2BrowserExtension>> enabled_exts;
                enabled_exts.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        BOOL is_en = FALSE;
                        if (SUCCEEDED(ext->get_IsEnabled(&is_en)) && is_en == TRUE) {
                            enabled_exts.push_back(ext);
                        }
                    }
                }
                if (enabled_exts.empty()) {
                    finish_wake(0);
                    return S_OK;
                }

                struct WakeState {
                    int remaining = 0;
                    int woke = 0;
                };
                auto st = std::make_shared<WakeState>();
                st->remaining = static_cast<int>(enabled_exts.size());

                for (auto& ext : enabled_exts) {
                    ext->Enable(
                        FALSE,
                        Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                            [alive, ext, st, finish_wake](HRESULT dis_err) -> HRESULT {
                                if (!alive->load(std::memory_order_acquire)) return S_OK;
                                if (FAILED(dis_err)) {
                                    if (--st->remaining == 0) finish_wake(st->woke);
                                    return S_OK;
                                }
                                ext->Enable(
                                    TRUE,
                                    Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>(
                                        [alive, st, finish_wake](HRESULT en_err) -> HRESULT {
                                            if (!alive->load(std::memory_order_acquire)) return S_OK;
                                            if (SUCCEEDED(en_err)) ++st->woke;
                                            if (--st->remaining == 0) finish_wake(st->woke);
                                            return S_OK;
                                        }).Get());
                                return S_OK;
                            }).Get());
                }
                return S_OK;
            }).Get());
}

void TabManager::RemoveExtensionById(
    const std::wstring& ext_id,
    std::function<void(bool ok, const std::wstring& message)> on_done) {
    auto profile7 = GetActiveProfile7();
    if (!profile7) {
        if (on_done) on_done(false, L"WebView2 profile is not ready.");
        return;
    }

    auto alive = m_alive;
    profile7->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [alive, ext_id, on_done](HRESULT err, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err) || !list) {
                    if (on_done) on_done(false, L"Could not query installed extensions.");
                    return S_OK;
                }
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> ext;
                    if (SUCCEEDED(list->GetValueAtIndex(i, &ext)) && ext) {
                        LPWSTR id_raw = nullptr;
                        ext->get_Id(&id_raw);
                        std::wstring cur_id = id_raw ? id_raw : L"";
                        if (id_raw) CoTaskMemFree(id_raw);
                        if (cur_id == ext_id) {
                            ext->Remove(Callback<ICoreWebView2BrowserExtensionRemoveCompletedHandler>(
                                [alive, on_done](HRESULT rem_err) -> HRESULT {
                                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                                    if (on_done) {
                                        on_done(SUCCEEDED(rem_err),
                                                SUCCEEDED(rem_err) ? L"Extension removed." : L"Failed to remove extension.");
                                    }
                                    return S_OK;
                                }).Get());
                            return S_OK;
                        }
                    }
                }
                if (on_done) on_done(false, L"Extension not found.");
                return S_OK;
            }).Get());
}

BrowserTab* TabManager::FindTabById(int tab_id) {
    auto it = m_tabsById.find(tab_id);
    return (it != m_tabsById.end()) ? it->second : nullptr;
}

DownloadItem* TabManager::FindDownloadById(int dl_id) {
    for (auto& d : m_downloads) {
        if (d->id == dl_id) return d.get();
    }
    return nullptr;
}

BrowserTab* TabManager::ActiveTab() {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

const BrowserTab* TabManager::ActiveTab() const {
    if (m_activeIndex < 0 || m_activeIndex >= static_cast<int>(m_tabs.size())) return nullptr;
    return m_tabs[m_activeIndex].get();
}

size_t TabManager::SuspendedTabCount() const {
    size_t count = 0;
    for (const auto& t : m_tabs) {
        if (t && t->is_suspended && !t->is_discarded) ++count;
    }
    return count;
}

size_t TabManager::DiscardedTabCount() const {
    size_t count = 0;
    for (const auto& t : m_tabs) {
        if (t && t->is_discarded) ++count;
    }
    return count;
}

void TabManager::NotifyChanged(bool sync_url_bar) {
    if (m_onStateChanged) {
        m_onStateChanged(sync_url_bar);
    }
}




bool FetchGoogleTranslateText(const std::string& utf8_text, const std::string& target_lang,
                              std::string& out_translated, std::string& out_lang) {
    out_translated.clear();
    out_lang.clear();
    if (utf8_text.empty()) return false;

    static HINTERNET s_trSess = []() -> HINTERNET {
        HINTERNET h = WinHttpOpen(
            L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) {
            h = WinHttpOpen(L"BrowseBai/3.9", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (h) WinHttpSetTimeouts(h, 5000, 5000, 8000, 15000);
        return h;
    }();
    if (!s_trSess) return false;

    const std::string tl = NormalizeTranslateLangCode(target_lang);
    const std::wstring post_path = Utf8ToWide("/translate_a/single?client=gtx&sl=auto&tl=" + tl + "&dt=t&ie=UTF-8&oe=UTF-8");
    const std::string post_body = BuildGoogleTranslatePostBody(utf8_text);
    HINTERNET hConn = WinHttpConnect(s_trSess, L"translate.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConn) return false;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"POST", post_path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hReq) { WinHttpCloseHandle(hConn); return false; }

    static constexpr const wchar_t* kHeaders =
        L"Content-Type: application/x-www-form-urlencoded; charset=UTF-8\r\nAccept: application/json\r\n";
    bool ok = false;
    if (WinHttpSendRequest(hReq, kHeaders, static_cast<DWORD>(-1L),
                           const_cast<char*>(post_body.data()),
                           static_cast<DWORD>(post_body.size()),
                           static_cast<DWORD>(post_body.size()), 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0;
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            std::string body;
            body.reserve(2048);
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && body.size() < 262144u) {
                const DWORD to_read = std::min<DWORD>(avail, 16384u);
                const size_t prev = body.size();
                body.resize(prev + to_read);
                DWORD rd = 0;
                if (!WinHttpReadData(hReq, body.data() + prev, to_read, &rd) || rd == 0) {
                    body.resize(prev);
                    break;
                }
                body.resize(prev + rd);
            }
            out_translated = ParseGoogleTranslateGtxJson(body, &out_lang);
            ok = !out_translated.empty();
        }
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    return ok;
}

void TabManager::DeliverTranslationResult(int tab_id, int req_id, const std::string& translated_utf8, bool ok) {
    BrowserTab* tab = FindTabById(tab_id);
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return;
    const std::string js_u8 = "window.__bbTrApply&&window.__bbTrApply(" + std::to_string(req_id) + "," +
                              (ok ? "true" : "false") + "," + JsonQuoteString(translated_utf8) + ");";
    const std::wstring js_w = Utf8ToWide(js_u8);
    tab->webview->ExecuteScript(js_w.c_str(), nullptr);
}

void TabManager::TranslateActiveTabToEnglish() {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return;
    EnsureTranslatorScriptOnTab(*tab, false, true);
}

void TabManager::PreconnectOrigin(const std::string& origin) {
    if (origin.empty()) return;
    BrowserTab* tab = ActiveTab();
    if (tab && tab->webview && !tab->is_internal_page && !tab->is_native_start && !tab->is_suspended) {
        const std::string js = "(() => { try { const o = " + JsonQuoteString(origin) +
                               "; if (!document.head || document.querySelector('link[rel=preconnect][href=\"'+o+'\"]')) return;"
                               " const l = document.createElement('link'); l.rel = 'preconnect'; l.href = o; l.crossOrigin = '';"
                               " document.head.appendChild(l); } catch {} })();";
        tab->webview->ExecuteScript(Utf8ToWide(js).c_str(), nullptr);
        return;
    }
    const OriginHostPort hp = ParseOriginHostPort(origin);
    if (hp.host.empty() || hp.port == 0) return;
    GlobalBgWorker().Enqueue([hp]() {
        static HINTERNET s_preSess = []() -> HINTERNET {
            HINTERNET h = WinHttpOpen(
                L"BrowseBai/3.9", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (h) WinHttpSetTimeouts(h, 1500, 1500, 1500, 1500);
            return h;
        }();
        if (!s_preSess) return;
        HINTERNET hc = WinHttpConnect(s_preSess, Utf8ToWide(hp.host).c_str(),
                                      static_cast<INTERNET_PORT>(hp.port), 0);
        if (!hc) return;
        HINTERNET hr = WinHttpOpenRequest(hc, L"HEAD", L"/", nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, hp.is_https ? WINHTTP_FLAG_SECURE : 0);
        if (hr) {
            if (WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
                WinHttpReceiveResponse(hr, nullptr);
            }
            WinHttpCloseHandle(hr);
        }
        WinHttpCloseHandle(hc);
    });
}

void TabManager::SyncAutoTranslateToTabs() {
    const std::wstring lang_w = Utf8ToWide(NormalizeTranslateLangCode(m_config.translate_target_lang));
    const std::wstring js = L"(() => { if (window.__bbTrSetLang) window.__bbTrSetLang('" + lang_w +
                            L"'," + std::wstring(m_config.auto_translate_english ? L"true" : L"false") + L"); })();";
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) continue;
        if (m_config.auto_translate_english) {
            EnsureTranslatorScriptOnTab(*tab, false, false);
        }
        tab->webview->ExecuteScript(js.c_str(), nullptr);
    }
}


bool FetchGoogleTranslateToEnglish(const std::string& utf8_text, std::string& out_translated, std::string& out_lang) {
    return FetchGoogleTranslateText(utf8_text, "en", out_translated, out_lang);
}

namespace {

std::filesystem::path ResolveDownloadsTargetDir(const std::wstring& custom_dir) {
    std::error_code ec;
    if (!custom_dir.empty()) {
        std::filesystem::path p(custom_dir);
        std::filesystem::create_directories(p, ec);
        if (std::filesystem::exists(p, ec) && std::filesystem::is_directory(p, ec)) {
            return p;
        }
    }
    PWSTR dl_path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl_path)) && dl_path) {
        std::filesystem::path p(dl_path);
        CoTaskMemFree(dl_path);
        std::filesystem::create_directories(p, ec);
        if (std::filesystem::exists(p, ec) && std::filesystem::is_directory(p, ec)) {
            return p;
        }
    }
    std::filesystem::path fallback = GetAppDataDir() / L"Downloads";
    std::filesystem::create_directories(fallback, ec);
    return fallback;
}

std::filesystem::path MakeUniqueDownloadPath(const std::filesystem::path& dir, const std::wstring& filename) {
    std::error_code ec;
    std::filesystem::path cand = dir / filename;
    const std::wstring stem = cand.stem().wstring();
    const std::wstring ext = cand.extension().wstring();
    for (int suffix = 1; suffix < 200 && std::filesystem::exists(cand, ec); ++suffix) {
        cand = dir / (stem + L" (" + std::to_wstring(suffix) + L")" + ext);
    }
    return cand;
}

} // namespace

void TabManager::RecordCompletedNativeDownload(const std::wstring& filename, const std::wstring& url,
                                               const std::wstring& save_path, int64_t total_bytes) {
    if (filename.empty() || save_path.empty()) return;
    auto item = std::make_unique<DownloadItem>();
    const int dl_id = m_nextDownloadId++;
    item->id = dl_id;
    item->filename = filename;
    item->url = url;
    item->save_path = save_path;
    item->bytes_received = total_bytes;
    item->total_bytes = total_bytes;
    item->status = DownloadStatus::Completed;
    item->completed_at_ms = GetTickCount64();
    m_downloads.push_back(std::move(item));

    auto sit = std::remove_if(m_config.saved_downloads.begin(), m_config.saved_downloads.end(),
                              [&](const SavedDownloadItem& s) { return s.save_path == save_path; });
    m_config.saved_downloads.erase(sit, m_config.saved_downloads.end());
    m_config.saved_downloads.push_back({filename, url, save_path, total_bytes});
    if (m_config.saved_downloads.size() > 50) {
        m_config.saved_downloads.erase(
            m_config.saved_downloads.begin(),
            m_config.saved_downloads.begin() + static_cast<ptrdiff_t>(m_config.saved_downloads.size() - 50));
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    if (m_onDownloadEvent) {
        m_onDownloadEvent(dl_id, DownloadStatus::Completed, filename);
    }
}

} // namespace browsebai
