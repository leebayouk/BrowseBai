#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "bg_worker.hpp"
#include "window_dialogs.hpp"
#include "extension_store.hpp"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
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
}

void TabManager::DuplicateTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    CreateTab(m_tabs[index]->url, true, m_tabs[index]->is_private);
}

void TabManager::CloseTabEntryUnnotified(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_tabs.size()) || !m_tabs[static_cast<size_t>(idx)]) return;
    auto& tab = m_tabs[static_cast<size_t>(idx)];
    const int cid = tab->id;
    if (cid == m_splitTabId) m_splitTabId = -1;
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

bool TabManager::IsActiveTabBookmarked() const {
    if (m_config.bookmarks.empty()) return false;
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start || tab->url.empty()) return false;
    if (m_bmCacheGen == m_config.bookmarks_gen && m_bmCacheUrl == tab->url) {
        return m_bmCacheResult;
    }
    bool found = false;
    for (const auto& bm : m_config.bookmarks) {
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
    auto it = std::find_if(m_config.bookmarks.begin(), m_config.bookmarks.end(),
                           [&](const BookmarkItem& b) { return b.url == tab->url; });
    if (it != m_config.bookmarks.end()) {
        m_config.bookmarks.erase(it);
    } else {
        m_config.bookmarks.push_back({tab->title, tab->url});
    }
    if (m_onConfigDirty) m_onConfigDirty();
    else SaveConfig(m_config);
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

void TabManager::SaveSessionTabs() {
    m_config.session_tabs.clear();
    if (!m_config.restore_session) return;
    m_config.session_tabs.reserve(m_tabs.size());
    for (const auto& tab : m_tabs) {
        if (tab && !tab->is_private) {
            const std::string tab_u8 = WideToUtf8(tab->url);
            if (!IsRestorableTabUrl(tab_u8)) continue;
            SessionTabRecord rec;
            rec.url = tab_u8;
            rec.pinned = tab->is_pinned;
            rec.group_name = WideToUtf8(tab->group_name);
            rec.group_color_rgb = tab->group_color;
            rec.group_collapsed = (!tab->group_name.empty() && IsGroupCollapsed(tab->group_name));
            const std::string encoded = SerializeSessionTabRecord(rec);
            if (!encoded.empty()) {
                m_config.session_tabs.push_back(Utf8ToWide(encoded));
            }
        }
    }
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
            h = WinHttpOpen(L"BrowseBai/3.7", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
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
                L"BrowseBai/3.7", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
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

bool DownloadFacebookCdnToFile(const std::string& url, const std::filesystem::path& dest, int64_t& bytes_out) {
    bytes_out = 0;
    if (!IsAllowedFacebookMediaUrl(url)) return false;

    const std::wstring wurl = Utf8ToWide(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[4096]{};
    wchar_t extra_buf[4096]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = extra_buf;
    uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return false;

    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    static HINTERNET s_fbSess = []() -> HINTERNET {
        HINTERNET h = WinHttpOpen(
            L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) {
            h = WinHttpOpen(L"BrowseBai/3.7", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (h) WinHttpSetTimeouts(h, 8000, 10000, 15000, 45000);
        return h;
    }();
    if (!s_fbSess) return false;

    HINTERNET hConn = WinHttpConnect(s_fbSess, host.c_str(), uc.nPort, 0);
    if (!hConn) return false;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path.c_str(), nullptr,
                                        L"https://www.facebook.com/", WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hReq) { WinHttpCloseHandle(hConn); return false; }

    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
    static constexpr const wchar_t* kHdrs =
        L"Origin: https://www.facebook.com\r\nAccept: */*\r\nSec-Fetch-Dest: video\r\nSec-Fetch-Mode: no-cors\r\n";

    bool ok = false;
    if (WinHttpSendRequest(hReq, kHdrs, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0;
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 300) {
            constexpr size_t kMaxStoryBytes = 128ULL * 1024ULL * 1024ULL;
            int64_t expected_cl = 0;
            wchar_t cl_buf[64]{};
            DWORD cl_sz = sizeof(cl_buf);
            if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH,
                                    WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
                try {
                    const long long cl = std::stoll(cl_buf);
                    if (cl > 0 && static_cast<size_t>(cl) <= kMaxStoryBytes) expected_cl = cl;
                } catch (...) {}
            }

            std::error_code ec;
            std::filesystem::create_directories(dest.parent_path(), ec);
            const auto part = std::filesystem::path(dest.wstring() + L".part");
            size_t total = 0;
            bool read_ok = true;
            bool write_ok = false;
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                if (out.is_open()) {
                    char buf[65536];
                    for (;;) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(hReq, &avail)) { read_ok = false; break; }
                        if (avail == 0) break;
                        if (total + avail > kMaxStoryBytes) { read_ok = false; break; }
                        const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
                        DWORD got = 0;
                        if (!WinHttpReadData(hReq, buf, to_read, &got)) { read_ok = false; break; }
                        if (got == 0) break;
                        out.write(buf, static_cast<std::streamsize>(got));
                        total += got;
                    }
                    out.flush();
                    write_ok = out.good();
                }
            }
            if (read_ok && write_ok && total >= 1024u && IsDownloadedBodyComplete(total, expected_cl)) {
                if (MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    bytes_out = static_cast<int64_t>(total);
                    ok = true;
                } else {
                    std::filesystem::remove(part, ec);
                }
            } else {
                std::filesystem::remove(part, ec);
            }
        }
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    return ok;
}

bool RemuxMp4VideoAndAudioMF(const std::filesystem::path& video_in,
                             const std::filesystem::path& audio_in,
                             const std::filesystem::path& out_mp4) {
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
    struct MfGuard { ~MfGuard() { MFShutdown(); } } mf_guard;

    ComPtr<IMFSourceReader> v_reader, a_reader;
    if (FAILED(MFCreateSourceReaderFromURL(video_in.c_str(), nullptr, v_reader.GetAddressOf())) || !v_reader) return false;
    if (FAILED(MFCreateSourceReaderFromURL(audio_in.c_str(), nullptr, a_reader.GetAddressOf())) || !a_reader) return false;

    v_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    v_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
    a_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    a_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

    ComPtr<IMFMediaType> v_type, a_type;
    if (FAILED(v_reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, v_type.GetAddressOf())) || !v_type) return false;
    if (FAILED(a_reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, a_type.GetAddressOf())) || !a_type) return false;
    if (FAILED(v_reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, v_type.Get()))) return false;
    if (FAILED(a_reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, a_type.Get()))) return false;

    ComPtr<IMFAttributes> sink_attrs;
    if (SUCCEEDED(MFCreateAttributes(sink_attrs.GetAddressOf(), 1)) && sink_attrs) {
        sink_attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    }
    ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(out_mp4.c_str(), nullptr, sink_attrs.Get(), writer.GetAddressOf())) || !writer) return false;

    DWORD out_v = 0, out_a = 0;
    if (FAILED(writer->AddStream(v_type.Get(), &out_v))) return false;
    if (FAILED(writer->AddStream(a_type.Get(), &out_a))) return false;
    if (FAILED(writer->SetInputMediaType(out_v, v_type.Get(), nullptr))) return false;
    if (FAILED(writer->SetInputMediaType(out_a, a_type.Get(), nullptr))) return false;
    if (FAILED(writer->BeginWriting())) return false;

    bool v_eof = false, a_eof = false;
    LONGLONG v_ts = 0, a_ts = 0;
    bool wrote_v = false;
    auto pump_one = [&](IMFSourceReader* rdr, DWORD in_idx, DWORD out_idx, bool& eof_flag, LONGLONG& last_ts, bool& wrote_flag) -> bool {
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(rdr->ReadSample(in_idx, 0, nullptr, &flags, &ts, sample.GetAddressOf()))) {
            eof_flag = true;
            return false;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            eof_flag = true;
            return true;
        }
        if (sample) {
            if (ts < 0) ts = 0;
            last_ts = ts;
            if (FAILED(writer->WriteSample(out_idx, sample.Get()))) return false;
            wrote_flag = true;
        }
        return true;
    };

    bool wrote_a = false;
    while (!v_eof || !a_eof) {
        const bool pick_video = !v_eof && (a_eof || v_ts <= a_ts);
        if (pick_video) {
            if (!pump_one(v_reader.Get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), out_v, v_eof, v_ts, wrote_v)) {
                return false;
            }
        } else {
            if (!pump_one(a_reader.Get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), out_a, a_eof, a_ts, wrote_a)) {
                return false;
            }
        }
    }
    if (!wrote_v || FAILED(writer->Finalize())) return false;
    std::error_code ec;
    const auto sz = std::filesystem::file_size(out_mp4, ec);
    return !ec && sz >= 1024u;
}

} // namespace

void DownloadFacebookStoryToDisk(const FbStoryDownloadRequest& req,
                                 const std::wstring& custom_dl_dir,
                                 bool& ok_out,
                                 std::wstring& filename_out,
                                 std::wstring& save_path_out,
                                 int64_t& bytes_out,
                                 std::wstring& msg_out) {
    ok_out = false;
    bytes_out = 0;
    const auto dl_dir = ResolveDownloadsTargetDir(custom_dl_dir);
    const std::wstring base_name = Utf8ToWide(req.filename.empty() ? "FB-Story.mp4" : req.filename);
    const auto final_path = MakeUniqueDownloadPath(dl_dir, base_name);
    filename_out = final_path.filename().wstring();
    save_path_out = final_path.wstring();

    std::error_code ec;
    if (req.kind == "dash" && !req.audio_url.empty()) {
        const auto tmp_dir = GetAppDataDir() / L"fb_story_tmp";
        std::filesystem::create_directories(tmp_dir, ec);
        const std::wstring stamp = std::to_wstring(GetTickCount64());
        const auto v_tmp = tmp_dir / (L"v_" + stamp + L".mp4");
        const auto a_tmp = tmp_dir / (L"a_" + stamp + L".mp4");
        int64_t v_bytes = 0, a_bytes = 0;
        const bool v_ok = DownloadFacebookCdnToFile(req.primary_url, v_tmp, v_bytes);
        const bool a_ok = v_ok && DownloadFacebookCdnToFile(req.audio_url, a_tmp, a_bytes);
        if (v_ok && a_ok) {
            if (RemuxMp4VideoAndAudioMF(v_tmp, a_tmp, final_path)) {
                const auto fsz = std::filesystem::file_size(final_path, ec);
                bytes_out = ec ? (v_bytes + a_bytes) : static_cast<int64_t>(fsz);
                ok_out = true;
                msg_out = L"Saved HD Facebook Story (video + audio): " + filename_out;
            } else {
                std::filesystem::remove(final_path, ec);
                if (MoveFileExW(v_tmp.c_str(), final_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                    bytes_out = v_bytes;
                    ok_out = true;
                    msg_out = L"Saved Facebook Story (video track): " + filename_out;
                } else {
                    msg_out = L"Could not save Facebook Story file.";
                }
            }
        } else if (v_ok) {
            if (MoveFileExW(v_tmp.c_str(), final_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                bytes_out = v_bytes;
                ok_out = true;
                msg_out = L"Saved Facebook Story: " + filename_out;
            } else {
                msg_out = L"Could not save Facebook Story file.";
            }
        } else {
            msg_out = L"Failed to download Facebook Story stream.";
        }
        std::filesystem::remove(v_tmp, ec);
        std::filesystem::remove(a_tmp, ec);
        return;
    }

    if (DownloadFacebookCdnToFile(req.primary_url, final_path, bytes_out)) {
        ok_out = true;
        msg_out = L"Saved Facebook Story: " + filename_out;
    } else {
        msg_out = L"Failed to download Facebook Story media.";
    }
}

bool TabManager::TriggerActiveFbStoryDownload() {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = TabHostUtf8(*tab);
    if (!IsFacebookStoryHost(host)) return false;
    EnsureFbStoryScriptOnTab(*tab, true);
    return true;
}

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

void TabManager::SyncMouseGesturesToTabs() {
    const std::wstring js = m_config.mouse_gestures
        ? L"(() => { window.__bbGesturesOn = true; })();"
        : L"(() => { window.__bbGesturesOn = false; })();";
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) continue;
        tab->webview->ExecuteScript(js.c_str(), nullptr);
    }
}

void TabManager::ToggleActiveTabReaderMode() {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return;
    static constexpr const wchar_t* kReaderJs = LR"JS(
(() => {
  if (typeof window.__bbCloseReader === 'function') {
    window.__bbCloseReader();
    return;
  }
  const existing = document.getElementById('bb-reader-overlay');
  if (existing) {
    existing.remove();
    document.documentElement.style.overflow = window.__bbPrevOverflow || '';
    return;
  }
  const pickRoot = () => {
    const cands = ['article', 'main', '[role="main"]', '.markdown-body', '.post-content', '.article-content', '.entry-content'];
    let best = null, bestLen = 0;
    for (const sel of cands) {
      const els = document.querySelectorAll(sel);
      for (const el of els) {
        const len = (el.innerText || '').trim().length;
        if (len > bestLen) { bestLen = len; best = el; }
      }
    }
    return (best && bestLen > 120) ? best : document.body;
  };
  const srcRoot = pickRoot();
  if (!srcRoot || !document.body) return;
  const clone = srcRoot.cloneNode(true);
  const badSel = 'script,style,noscript,iframe,nav,aside,footer,header,form,button,input,select,textarea,svg,.ad,.ads,[class*="banner"],[class*="cookie"],[class*="popup"],[class*="sidebar"],[id*="sidebar"]';
  clone.querySelectorAll(badSel).forEach(n => n.remove());
  clone.querySelectorAll('*').forEach(el => {
    el.removeAttribute('style');
    el.removeAttribute('class');
    for (const a of Array.from(el.attributes)) {
      if (a.name.startsWith('on')) el.removeAttribute(a.name);
    }
  });
  const titleText = (document.querySelector('h1') && document.querySelector('h1').innerText.trim()) || document.title || location.hostname;
  window.__bbPrevOverflow = document.documentElement.style.overflow;
  document.documentElement.style.overflow = 'hidden';

  const ov = document.createElement('div');
  ov.id = 'bb-reader-overlay';
  ov.style.cssText = 'position:fixed;inset:0;z-index:2147483646;overflow-y:auto;background:#0f172a;color:#e2e8f0;font-family:Georgia,Cambria,"Segoe UI",serif;line-height:1.75;padding:0 20px 80px;box-sizing:border-box;';
  let fsz = 19, sepia = false;

  const bar = document.createElement('div');
  bar.style.cssText = 'position:sticky;top:0;z-index:10;display:flex;align-items:center;justify-content:space-between;gap:10px;max-width:780px;margin:0 auto 24px;padding:12px 16px;background:rgba(15,23,42,.92);backdrop-filter:blur(10px);border-bottom:1px solid rgba(148,163,184,.2);font-family:"Segoe UI",system-ui,sans-serif;font-size:13px;';
  const leftLbl = document.createElement('span');
  leftLbl.textContent = 'Reader Mode';
  leftLbl.style.cssText = 'font-weight:700;color:#38bdf8;letter-spacing:.3px;';
  const acts = document.createElement('div');
  acts.style.cssText = 'display:flex;align-items:center;gap:6px;';
  const mkBtn = (txt, fn) => {
    const b = document.createElement('button');
    b.type = 'button';
    b.textContent = txt;
    b.style.cssText = 'background:#1e293b;color:#f8fafc;border:1px solid #334155;border-radius:6px;padding:4px 10px;font-size:12px;font-weight:600;cursor:pointer;';
    b.onclick = fn;
    return b;
  };
  const wrap = document.createElement('article');
  wrap.style.cssText = 'max-width:740px;margin:0 auto;font-size:19px;word-wrap:break-word;';
  const applyTheme = () => {
    ov.style.background = sepia ? '#f5efe2' : '#0f172a';
    ov.style.color = sepia ? '#2c241b' : '#e2e8f0';
    bar.style.background = sepia ? 'rgba(245,239,226,.94)' : 'rgba(15,23,42,.92)';
    wrap.style.fontSize = fsz + 'px';
  };
  const onEsc = (e) => { if (e.key === 'Escape') { e.preventDefault(); closeReader(); } };
  const closeReader = () => {
    window.__bbCloseReader = null;
    ov.remove();
    document.documentElement.style.overflow = window.__bbPrevOverflow || '';
    window.removeEventListener('keydown', onEsc, true);
  };
  window.__bbCloseReader = closeReader;
  window.addEventListener('keydown', onEsc, true);
  acts.appendChild(mkBtn('A-', () => { fsz = Math.max(14, fsz - 2); applyTheme(); }));
  acts.appendChild(mkBtn('A+', () => { fsz = Math.min(28, fsz + 2); applyTheme(); }));
  acts.appendChild(mkBtn('Dark / Sepia', () => { sepia = !sepia; applyTheme(); }));
  acts.appendChild(mkBtn('Close', closeReader));
  bar.appendChild(leftLbl);
  bar.appendChild(acts);

  const st = document.createElement('style');
  st.textContent = '#bb-reader-overlay img{max-width:100%;height:auto;border-radius:8px;margin:14px 0}#bb-reader-overlay a{color:#38bdf8}#bb-reader-overlay pre,#bb-reader-overlay code{background:rgba(15,23,42,.45);border-radius:5px;padding:2px 5px;font-family:Consolas,monospace;font-size:.88em}#bb-reader-overlay pre{padding:12px;overflow-x:auto}#bb-reader-overlay blockquote{border-left:3px solid #38bdf8;margin:14px 0;padding:4px 14px;opacity:.9}#bb-reader-overlay h1,#bb-reader-overlay h2,#bb-reader-overlay h3{line-height:1.3;margin:1.1em 0 .45em;font-family:"Segoe UI",system-ui,sans-serif}';
  ov.appendChild(st);
  ov.appendChild(bar);

  const h1 = document.createElement('h1');
  h1.textContent = titleText;
  h1.style.cssText = 'font-size:1.65em;margin:0 0 8px;line-height:1.25;';
  const meta = document.createElement('div');
  meta.textContent = location.hostname;
  meta.style.cssText = 'font-family:"Segoe UI",system-ui,sans-serif;font-size:12.5px;opacity:.65;margin-bottom:22px;';
  wrap.appendChild(h1);
  wrap.appendChild(meta);
  wrap.appendChild(clone);
  ov.appendChild(wrap);
  document.body.appendChild(ov);
})();
)JS";
    tab->webview->ExecuteScript(kReaderJs, nullptr);
}

void TabManager::SetActiveTabMediaSpeed(double speed) {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return;
    const double clamped = ClampMediaPlaybackSpeed(speed);
    tab->media_speed = clamped;
    char sbuf[32]{};
    std::snprintf(sbuf, sizeof(sbuf), "%.2f", clamped);
    const std::string js =
        "(() => { window.__bbMediaSpeed = " + std::string(sbuf) + ";"
        " const apply = (el) => { try { el.playbackRate = window.__bbMediaSpeed; } catch {} };"
        " document.querySelectorAll('video,audio').forEach(apply);"
        " if (!window.__bbSpeedBound) { window.__bbSpeedBound = true;"
        "   document.addEventListener('play', e => { if (e.target && (e.target.tagName === 'VIDEO' || e.target.tagName === 'AUDIO')) apply(e.target); }, true);"
        "   document.addEventListener('loadedmetadata', e => { if (e.target && (e.target.tagName === 'VIDEO' || e.target.tagName === 'AUDIO')) apply(e.target); }, true);"
        " } })();";
    tab->webview->ExecuteScript(Utf8ToWide(js).c_str(), nullptr);
    NotifyChanged(false);
}

void TabManager::SetActiveTabVolumeBoost(int pct) {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) return;
    const int clamped = ClampVolumeBoostPct(pct);
    tab->media_boost_pct = clamped;
    const double gain = static_cast<double>(clamped) / 100.0;
    char gbuf[32]{};
    std::snprintf(gbuf, sizeof(gbuf), "%.2f", gain);
    const std::string js =
        "(() => { window.__bbVolGain = " + std::string(gbuf) + ";"
        " const AC = window.AudioContext || window.webkitAudioContext; if (!AC) return;"
        " window.__bbBoostMap = window.__bbBoostMap || new WeakMap();"
        " const boostEl = (el) => { try {"
        "   let rec = window.__bbBoostMap.get(el);"
        "   if (!rec) {"
        "     const ctx = window.__bbAudioCtx || (window.__bbAudioCtx = new AC());"
        "     const src = ctx.createMediaElementSource(el);"
        "     const gn = ctx.createGain();"
        "     src.connect(gn); gn.connect(ctx.destination);"
        "     rec = {ctx, gn}; window.__bbBoostMap.set(el, rec);"
        "   }"
        "   if (rec.ctx.state === 'suspended') rec.ctx.resume().catch(() => {});"
        "   rec.gn.gain.value = window.__bbVolGain;"
        " } catch {} };"
        " document.querySelectorAll('video,audio').forEach(boostEl);"
        " if (!window.__bbBoostBound) { window.__bbBoostBound = true;"
        "   document.addEventListener('play', e => { if (window.__bbVolGain > 1.01 && e.target && (e.target.tagName === 'VIDEO' || e.target.tagName === 'AUDIO')) boostEl(e.target); }, true);"
        " } })();";
    tab->webview->ExecuteScript(Utf8ToWide(js).c_str(), nullptr);
    NotifyChanged(false);
}

void TabManager::CaptureActiveTabScreenshot(const std::filesystem::path& save_path, bool copy_to_clipboard,
                                            std::function<void(bool ok, const std::wstring& msg)> on_done) {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_native_start) {
        if (on_done) on_done(false, L"Open a web page before taking a screenshot.");
        return;
    }
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(nullptr, 0));
    if (!stream) {
        if (on_done) on_done(false, L"Could not allocate screenshot stream.");
        return;
    }
    auto alive = m_alive;
    HWND owner = m_hwnd;
    const HRESULT hr = tab->webview->CapturePreview(
        COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,
        stream.Get(),
        Callback<ICoreWebView2CapturePreviewCompletedHandler>(
            [alive, owner, stream, save_path, copy_to_clipboard, on_done](HRESULT err) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (FAILED(err)) {
                    if (on_done) on_done(false, L"Screenshot capture failed.");
                    return S_OK;
                }
                STATSTG st{};
                if (FAILED(stream->Stat(&st, STATFLAG_NONAME)) || st.cbSize.QuadPart == 0 ||
                    st.cbSize.QuadPart > 64LL * 1024LL * 1024LL) {
                    if (on_done) on_done(false, L"Screenshot output was empty.");
                    return S_OK;
                }
                LARGE_INTEGER zero{};
                stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                std::vector<uint8_t> bytes(static_cast<size_t>(st.cbSize.QuadPart));
                size_t total = 0;
                while (total < bytes.size()) {
                    ULONG got = 0;
                    const ULONG chunk = static_cast<ULONG>(std::min<size_t>(bytes.size() - total, 65536u));
                    if (FAILED(stream->Read(bytes.data() + total, chunk, &got)) || got == 0) break;
                    total += got;
                }
                bytes.resize(total);
                bool ok = !bytes.empty();
                std::wstring msg;
                if (ok && !save_path.empty()) {
                    std::ofstream out(save_path, std::ios::binary | std::ios::trunc);
                    if (out.is_open()) {
                        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                        out.flush();
                        ok = out.good();
                        msg = ok ? (L"Saved screenshot: " + save_path.filename().wstring()) : L"Could not write screenshot file.";
                    } else {
                        ok = false;
                        msg = L"Could not create screenshot file.";
                    }
                }
                if (ok && copy_to_clipboard) {
                    const bool clip_ok = CopyPngBytesToClipboard(owner, bytes);
                    if (msg.empty()) {
                        ok = clip_ok;
                        msg = clip_ok ? L"Screenshot copied to clipboard." : L"Could not copy screenshot to clipboard.";
                    }
                }
                if (on_done) on_done(ok, msg);
                return S_OK;
            }).Get());
    if (FAILED(hr) && on_done) {
        on_done(false, L"Could not start screenshot capture.");
    }
}

void TabManager::SaveActiveTabAsPdf(const std::filesystem::path& save_path,
                                    std::function<void(bool ok, const std::wstring& msg)> on_done) {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_native_start || save_path.empty()) {
        if (on_done) on_done(false, L"Open a web page before saving as PDF.");
        return;
    }
    ComPtr<ICoreWebView2_7> wv7;
    if (FAILED(tab->webview.As(&wv7)) || !wv7) {
        if (on_done) on_done(false, L"WebView2 runtime does not support direct PDF export.");
        return;
    }
    auto alive = m_alive;
    const HRESULT hr = wv7->PrintToPdf(
        save_path.c_str(),
        nullptr,
        Callback<ICoreWebView2PrintToPdfCompletedHandler>(
            [alive, save_path, on_done](HRESULT err, BOOL is_ok) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                const bool ok = SUCCEEDED(err) && is_ok == TRUE;
                if (on_done) {
                    on_done(ok, ok ? (L"Saved PDF: " + save_path.filename().wstring())
                                   : L"Could not save PDF (another print job may be running).");
                }
                return S_OK;
            }).Get());
    if (FAILED(hr) && on_done) {
        on_done(false, L"Could not start PDF export.");
    }
}

bool TabManager::SaveCurrentTabsAsWorkspace(const std::wstring& name) {
    const std::string clean_u8 = Trim(SanitizeConfigValue(WideToUtf8(name)));
    if (clean_u8.empty()) return false;
    std::vector<std::wstring> urls;
    for (const auto& t : m_tabs) {
        if (!t || t->is_private) continue;
        const std::string u8 = WideToUtf8(t->url);
        if (IsRestorableTabUrl(u8)) {
            urls.push_back(t->url);
            if (urls.size() >= 25) break;
        }
    }
    if (urls.empty()) return false;
    const std::wstring clean_w = Utf8ToWide(clean_u8);
    const std::string key_l = ToLowerAscii(clean_u8);
    for (auto& ws : m_config.workspaces) {
        if (ToLowerAscii(WideToUtf8(ws.name)) == key_l) {
            ws.name = clean_w;
            ws.urls = std::move(urls);
            if (m_onConfigDirty) m_onConfigDirty();
            PushSnapshotToInternalTabs();
            return true;
        }
    }
    if (m_config.workspaces.size() >= 12) {
        m_config.workspaces.erase(m_config.workspaces.begin());
    }
    m_config.workspaces.push_back({clean_w, std::move(urls)});
    if (m_onConfigDirty) m_onConfigDirty();
    PushSnapshotToInternalTabs();
    return true;
}

bool TabManager::SwitchToWorkspace(const std::wstring& name) {
    const std::string key_l = ToLowerAscii(Trim(WideToUtf8(name)));
    if (key_l.empty()) return false;
    std::vector<std::wstring> target_urls;
    for (const auto& ws : m_config.workspaces) {
        if (ToLowerAscii(WideToUtf8(ws.name)) == key_l) {
            target_urls = ws.urls;
            break;
        }
    }
    if (target_urls.empty()) return false;
    CloseSplitView();
    const int old_count = static_cast<int>(m_tabs.size());
    bool had_fs = false;
    for (int i = 0; i < old_count; ++i) {
        if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->contains_fullscreen) {
            had_fs = true;
        }
    }
    int first_new_idx = -1;
    for (size_t i = 0; i < target_urls.size(); ++i) {
        const bool act = (i == 0);
        const int idx = CreateTab(target_urls[i], act, false, !act);
        if (i == 0) first_new_idx = idx;
    }
    if (first_new_idx < 0) return false;
    for (int i = old_count - 1; i >= 0; --i) {
        if (i < static_cast<int>(m_tabs.size())) {
            CloseTabEntryUnnotified(i);
        }
    }
    if (had_fs && m_onFullscreenChanged) m_onFullscreenChanged(false);
    m_activeIndex = 0;
    ActivateTab(0);
    return true;
}

bool TabManager::DeleteWorkspace(const std::wstring& name) {
    const std::string key_l = ToLowerAscii(Trim(WideToUtf8(name)));
    if (key_l.empty()) return false;
    auto it = std::remove_if(m_config.workspaces.begin(), m_config.workspaces.end(),
                             [&](const SavedWorkspace& ws) { return ToLowerAscii(WideToUtf8(ws.name)) == key_l; });
    if (it == m_config.workspaces.end()) return false;
    m_config.workspaces.erase(it, m_config.workspaces.end());
    if (m_onConfigDirty) m_onConfigDirty();
    PushSnapshotToInternalTabs();
    return true;
}

} // namespace browsebai
