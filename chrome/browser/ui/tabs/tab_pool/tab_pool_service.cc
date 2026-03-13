// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_pool/tab_pool_service.h"

#include <algorithm>

#include "base/logging.h"
#include "chrome/browser/favicon/favicon_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_pool/mirror_tab_data.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/sessions/content/session_tab_helper.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"

namespace tab_pool {

TabPoolService::TabPoolService(Profile* profile) : profile_(profile) {
  LOG(ERROR) << "[TabPool] Service created for profile=" << profile;

  // Observe all existing browser windows for this profile.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [this](BrowserWindowInterface* browser) {
        OnBrowserCreated(browser);
        return true;
      });

  LOG(ERROR) << "[TabPool] After init, tracked_windows="
             << window_tab_strip_map_.size();

  // Start observing for new browser windows.
  browser_collection_observation_.Observe(
      GlobalBrowserCollection::GetInstance());
}

TabPoolService::~TabPoolService() = default;

void TabPoolService::Shutdown() {
  // Cancel any pending deferred tasks.
  weak_factory_.InvalidateWeakPtrs();

  // Stop observing browser collection.
  browser_collection_observation_.Reset();

  // Remove ourselves as observer from all tracked tab strips.
  for (const auto& [tab_strip, window_id] : window_tab_strip_map_) {
    tab_strip->RemoveObserver(this);
  }
  window_tab_strip_map_.clear();
  tab_active_window_map_.clear();
}

std::optional<SessionID> TabPoolService::GetActiveWindowForTab(
    SessionID tab_id) const {
  auto it = tab_active_window_map_.find(tab_id);
  if (it != tab_active_window_map_.end()) {
    return it->second;
  }
  return std::nullopt;
}

bool TabPoolService::IsTabActiveInOtherWindow(SessionID tab_id,
                                              SessionID window_id) const {
  auto it = tab_active_window_map_.find(tab_id);
  if (it != tab_active_window_map_.end()) {
    return it->second != window_id;
  }
  return false;
}

bool TabPoolService::TransferTabToWindow(
    content::WebContents* mirror_contents,
    TabStripModel* target_tab_strip) {
  if (processing_depth_ > 0) {
    return false;
  }

  MirrorTabData* mirror_data =
      MirrorTabData::FromWebContents(mirror_contents);
  if (!mirror_data) {
    return false;
  }

  SessionID source_tab_id = mirror_data->source_tab_id();
  SessionID source_window_id = mirror_data->source_window_id();

  // Find the source tab strip that owns the real tab.
  TabStripModel* source_tab_strip = nullptr;
  for (const auto& [tab_strip, window_id] : window_tab_strip_map_) {
    if (window_id == source_window_id) {
      source_tab_strip = tab_strip;
      break;
    }
  }

  if (!source_tab_strip) {
    return false;
  }

  // Find the real tab by session ID.
  int source_index = -1;
  for (int i = 0; i < source_tab_strip->count(); ++i) {
    content::WebContents* contents = source_tab_strip->GetWebContentsAt(i);
    if (!contents || MirrorTabData::IsMirrorTab(contents)) {
      continue;
    }
    SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
    if (tab_id == source_tab_id) {
      source_index = i;
      break;
    }
  }

  if (source_index == -1) {
    return false;
  }

  ++processing_depth_;

  // Remove all mirrors for this source tab across all windows.
  // This invalidates any previously captured indices.
  RemoveMirrorsForTab(source_tab_id);

  // Re-find source_index since RemoveMirrorsForTab may have shifted indices
  // by closing mirrors in the source window.
  source_index = -1;
  for (int i = 0; i < source_tab_strip->count(); ++i) {
    content::WebContents* contents = source_tab_strip->GetWebContentsAt(i);
    if (!contents || MirrorTabData::IsMirrorTab(contents)) {
      continue;
    }
    SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
    if (tab_id == source_tab_id) {
      source_index = i;
      break;
    }
  }

  if (source_index == -1) {
    --processing_depth_;
    return false;
  }

  std::unique_ptr<tabs::TabModel> real_tab =
      source_tab_strip->DetachTabAtForInsertion(source_index);

  // Insert the real tab at the end of the target strip (mirrors were removed,
  // so any previously captured mirror_index would be stale).
  target_tab_strip->InsertDetachedTabAt(
      target_tab_strip->count(), std::move(real_tab),
      ADD_ACTIVE | ADD_INHERIT_OPENER);

  --processing_depth_;

  // Update active window tracking for the transferred tab.
  auto target_window_it = window_tab_strip_map_.find(target_tab_strip);
  if (target_window_it != window_tab_strip_map_.end()) {
    SessionID target_window_id = target_window_it->second;
    std::optional<SessionID> old_window_id;
    auto existing = tab_active_window_map_.find(source_tab_id);
    if (existing != tab_active_window_map_.end()) {
      old_window_id = existing->second;
    }
    tab_active_window_map_.insert_or_assign(source_tab_id, target_window_id);

    for (TabPoolObserver& observer : observers_) {
      observer.OnTabActiveWindowChanged(source_tab_id, old_window_id,
                                        target_window_id);
    }
  }

  // Schedule deferred mirror sync to update all windows.
  ScheduleMirrorSync();

  return true;
}

void TabPoolService::AddObserver(TabPoolObserver* observer) {
  observers_.AddObserver(observer);
}

void TabPoolService::RemoveObserver(TabPoolObserver* observer) {
  observers_.RemoveObserver(observer);
}

void TabPoolService::OnBrowserCreated(BrowserWindowInterface* browser) {
  LOG(ERROR) << "[TabPool] OnBrowserCreated: profile=" << browser->GetProfile()
             << " expected=" << profile_
             << " type=" << static_cast<int>(browser->GetType())
             << " session=" << browser->GetSessionID().id();

  if (browser->GetProfile() != profile_ ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return;
  }

  TabStripModel* tab_strip_model = browser->GetTabStripModel();
  SessionID window_id = browser->GetSessionID();
  window_tab_strip_map_.insert_or_assign(tab_strip_model, window_id);
  tab_strip_model->AddObserver(this);

  LOG(ERROR) << "[TabPool] Registered window " << window_id.id()
             << " total_windows=" << window_tab_strip_map_.size()
             << " tab_count=" << tab_strip_model->count();

  // Record ALL real tabs in this window (not just the active one).
  for (int i = 0; i < tab_strip_model->count(); ++i) {
    content::WebContents* contents = tab_strip_model->GetWebContentsAt(i);
    if (!contents || MirrorTabData::IsMirrorTab(contents)) {
      continue;
    }
    SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
    if (tab_id.is_valid()) {
      tab_active_window_map_.insert_or_assign(tab_id, window_id);
    }
  }

  // Schedule deferred mirror sync — don't create mirrors synchronously
  // because the window may be mid-session-restore.
  ScheduleMirrorSync();
}

void TabPoolService::OnBrowserClosed(BrowserWindowInterface* browser) {
  if (browser->GetProfile() != profile_ ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return;
  }

  TabStripModel* tab_strip_model = browser->GetTabStripModel();
  SessionID window_id = browser->GetSessionID();

  LOG(ERROR) << "[TabPool] OnBrowserClosed: window " << window_id.id();

  // Remove mirrors from this window before we lose track of it.
  // Use processing_depth_ guard to prevent observer re-entrancy.
  ++processing_depth_;
  RemoveMirrorsFromWindow(tab_strip_model);
  --processing_depth_;

  // Stop observing this tab strip.
  tab_strip_model->RemoveObserver(this);

  // Remove from our tracking map.
  window_tab_strip_map_.erase(tab_strip_model);

  // Clean up active window tracking for tabs that were in this window.
  std::erase_if(tab_active_window_map_, [&window_id](const auto& entry) {
    return entry.second == window_id;
  });

  // Schedule mirror sync so remaining windows remove stale mirrors.
  ScheduleMirrorSync();
}

void TabPoolService::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (processing_depth_ > 0) {
    return;
  }

  // Find the window ID for this tab strip.
  auto window_it = window_tab_strip_map_.find(tab_strip_model);
  if (window_it == window_tab_strip_map_.end()) {
    return;
  }
  SessionID window_id = window_it->second;

  // Handle new tabs being inserted — track them and schedule mirror sync.
  if (change.type() == TabStripModelChange::kInserted) {
    for (const auto& inserted_tab : change.GetInsert()->contents) {
      if (inserted_tab.contents &&
          !MirrorTabData::IsMirrorTab(inserted_tab.contents)) {
        SessionID tab_id =
            sessions::SessionTabHelper::IdForTab(inserted_tab.contents);
        if (tab_id.is_valid()) {
          tab_active_window_map_.insert_or_assign(tab_id, window_id);
        }
        LOG(ERROR) << "[TabPool] Real tab inserted in window " << window_id.id()
                   << ", scheduling mirror sync";
        ScheduleMirrorSync();
        break;
      }
    }
  }

  // Handle tab removal.
  if (change.type() == TabStripModelChange::kRemoved) {
    for (const auto& removed_tab : change.GetRemove()->contents) {
      if (!removed_tab.contents) {
        continue;
      }

      MirrorTabData* mirror_data =
          MirrorTabData::FromWebContents(removed_tab.contents);
      if (mirror_data) {
        // A mirror tab was closed. Only propagate to the real source tab
        // if the user explicitly closed this mirror — NOT if the entire
        // tab strip is closing (e.g., window shutdown).
        if (!tab_strip_model->closing_all()) {
          SessionID source_tab_id = mirror_data->source_tab_id();
          LOG(ERROR) << "[TabPool] Mirror closed in window " << window_id.id()
                     << ", closing source tab " << source_tab_id.id();
          base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
              FROM_HERE,
              base::BindOnce(&TabPoolService::CloseRealTabAndMirrors,
                             weak_factory_.GetWeakPtr(), source_tab_id));
        }
      } else {
        // A real tab was removed. Clean up tracking and mirrors.
        SessionID tab_id =
            sessions::SessionTabHelper::IdForTab(removed_tab.contents);
        if (tab_id.is_valid()) {
          tab_active_window_map_.erase(tab_id);
        }
        LOG(ERROR) << "[TabPool] Real tab removed from window "
                   << window_id.id() << ", scheduling mirror sync";
        ScheduleMirrorSync();
      }
    }
  }

  // Handle active tab change.
  if (selection.active_tab_changed() && selection.new_contents) {
    // Check if the newly activated tab is a mirror — if so, transfer.
    // But only if the user deliberately clicked the mirror, not if it
    // auto-activated because the previous tab was closed/removed.
    bool was_auto_activated =
        (change.type() == TabStripModelChange::kRemoved);

    MirrorTabData* mirror_data =
        MirrorTabData::FromWebContents(selection.new_contents);
    if (mirror_data && !was_auto_activated) {
      LOG(ERROR) << "[TabPool] Mirror tab clicked, scheduling transfer";
      content::WebContents* mirror = selection.new_contents;
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(
              [](base::WeakPtr<TabPoolService> service,
                 content::WebContents* mirror_contents,
                 TabStripModel* target_strip) {
                if (service) {
                  service->TransferTabToWindow(mirror_contents, target_strip);
                }
              },
              weak_factory_.GetWeakPtr(), mirror, tab_strip_model));
      return;
    }

    // Normal tab activation — update tracking.
    if (!MirrorTabData::IsMirrorTab(selection.new_contents)) {
      SessionID new_tab_id =
          sessions::SessionTabHelper::IdForTab(selection.new_contents);
      if (new_tab_id.is_valid()) {
        std::optional<SessionID> old_window_id;
        auto existing = tab_active_window_map_.find(new_tab_id);
        if (existing != tab_active_window_map_.end()) {
          old_window_id = existing->second;
        }

        tab_active_window_map_.insert_or_assign(new_tab_id, window_id);

        if (!old_window_id.has_value() || *old_window_id != window_id) {
          for (TabPoolObserver& observer : observers_) {
            observer.OnTabActiveWindowChanged(new_tab_id, old_window_id,
                                              window_id);
          }
        }
      }
    }
  }
}

void TabPoolService::OnTabChangedAt(tabs::TabInterface* tab,
                                    int index,
                                    TabChangeType change_type) {
  if (processing_depth_ > 0) {
    return;
  }
  // A tab's title or favicon changed — schedule a mirror sync to update
  // mirror metadata in other windows.
  ScheduleMirrorSync();
}

void TabPoolService::ScheduleMirrorSync() {
  if (mirror_sync_pending_) {
    return;
  }
  mirror_sync_pending_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TabPoolService::SyncAllMirrors,
                                weak_factory_.GetWeakPtr()));
}

void TabPoolService::SyncAllMirrors() {
  mirror_sync_pending_ = false;

  // Don't create/destroy mirror tabs while session restore is still in
  // progress — modifying the tab strip during restore causes view hierarchy
  // inconsistencies that crash the paint system. Re-schedule for later.
  if (SessionRestore::IsRestoring(profile_)) {
    LOG(ERROR) << "[TabPool] SyncAllMirrors deferred — session restore active";
    ScheduleMirrorSync();
    return;
  }

  if (window_tab_strip_map_.size() < 2) {
    // Only one (or zero) windows — remove any stale mirrors from it.
    if (window_tab_strip_map_.size() == 1) {
      TabStripModel* sole_strip = window_tab_strip_map_.begin()->first;
      ++processing_depth_;
      // RemoveMirrorsFromWindow only closes mirror tabs, not real tabs,
      // so the window won't close and the pointer stays valid.
      RemoveMirrorsFromWindow(sole_strip);
      --processing_depth_;
    }
    return;
  }

  LOG(ERROR) << "[TabPool] SyncAllMirrors: " << window_tab_strip_map_.size()
             << " windows";

  ++processing_depth_;

  // Build a set of all real tab IDs across all windows, and which window
  // they belong to.
  struct RealTabInfo {
    SessionID tab_id;
    SessionID window_id;
    raw_ptr<TabStripModel> tab_strip;
    int index;  // Index among real tabs only (excludes mirrors).
    std::u16string title;
    ui::ImageModel favicon;
  };
  std::vector<RealTabInfo> real_tabs;

  for (const auto& [tab_strip, window_id] : window_tab_strip_map_) {
    int real_index = 0;
    for (int i = 0; i < tab_strip->count(); ++i) {
      content::WebContents* contents = tab_strip->GetWebContentsAt(i);
      if (!contents || MirrorTabData::IsMirrorTab(contents)) {
        continue;
      }
      SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
      if (!tab_id.is_valid()) {
        ++real_index;
        continue;
      }
      // Skip NTP tabs — don't mirror them to other windows.
      GURL url = contents->GetLastCommittedURL();
      if (url.is_empty() || url == GURL("chrome://newtab/") ||
          url == GURL("chrome://new-tab-page/")) {
        ++real_index;
        continue;
      }
      ui::ImageModel favicon;
      gfx::Image raw_favicon = favicon::TabFaviconFromWebContents(contents);
      if (!raw_favicon.IsEmpty()) {
        favicon = ui::ImageModel::FromImage(raw_favicon);
      }
      real_tabs.push_back(
          {tab_id, window_id, tab_strip, real_index, contents->GetTitle(),
           favicon});
      ++real_index;
    }
  }

  LOG(ERROR) << "[TabPool] Found " << real_tabs.size() << " real tabs";

  // Collect pending operations: removals and creations. We'll execute
  // removals synchronously (safe since they reduce the view count) and
  // post each mirror creation as a separate task to let the paint system
  // settle between view hierarchy additions.
  struct PendingMirrorCreate {
    SessionID target_window_id;
    SessionID source_window_id;
    SessionID source_tab_id;
    int source_index;
    std::u16string title;
    ui::ImageModel favicon;
  };
  std::vector<PendingMirrorCreate> pending_creates;

  // Build a lookup map for quick access to real tab info by tab ID.
  std::map<SessionID, const RealTabInfo*> real_tab_lookup;
  for (const auto& info : real_tabs) {
    real_tab_lookup[info.tab_id] = &info;
  }

  for (const auto& [tab_strip, window_id] : window_tab_strip_map_) {
    // Build set of tab IDs that should have mirrors in this window.
    std::set<SessionID> expected_mirrors;
    for (const auto& info : real_tabs) {
      if (info.window_id != window_id) {
        expected_mirrors.insert(info.tab_id);
      }
    }

    // Remove stale mirrors and update existing ones' metadata.
    for (int i = tab_strip->count() - 1; i >= 0; --i) {
      content::WebContents* contents = tab_strip->GetWebContentsAt(i);
      MirrorTabData* data =
          contents ? MirrorTabData::FromWebContents(contents) : nullptr;
      if (data) {
        if (expected_mirrors.count(data->source_tab_id()) == 0) {
          LOG(ERROR) << "[TabPool] Removing stale mirror in window "
                     << window_id.id();
          tab_strip->CloseWebContentsAt(i, TabCloseTypes::CLOSE_NONE);
        } else {
          // Mirror exists and is valid — update its metadata from source.
          auto it = real_tab_lookup.find(data->source_tab_id());
          if (it != real_tab_lookup.end()) {
            data->set_source_title(it->second->title);
            data->set_source_favicon(it->second->favicon);
            data->set_source_tab_index(it->second->index);
          }
          expected_mirrors.erase(data->source_tab_id());
        }
      }
    }

    // Collect missing mirrors for deferred creation.
    for (const auto& needed_id : expected_mirrors) {
      auto it = real_tab_lookup.find(needed_id);
      if (it != real_tab_lookup.end()) {
        pending_creates.push_back(
            {window_id, it->second->window_id, it->second->tab_id,
             it->second->index, it->second->title, it->second->favicon});
      }
    }
  }

  --processing_depth_;

  // Sort pending creations by source window then source index so mirrors
  // appear in the same order as real tabs in their source windows.
  std::sort(pending_creates.begin(), pending_creates.end(),
            [](const PendingMirrorCreate& a, const PendingMirrorCreate& b) {
              if (a.source_window_id != b.source_window_id) {
                return a.source_window_id < b.source_window_id;
              }
              return a.source_index < b.source_index;
            });

  // Post each mirror creation as a separate task so the view/paint system
  // can process each addition independently without hierarchy conflicts.
  for (const auto& op : pending_creates) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&TabPoolService::CreateSingleMirror,
                       weak_factory_.GetWeakPtr(), op.target_window_id,
                       op.source_window_id, op.source_tab_id,
                       op.source_index, op.title, op.favicon));
  }

  if (pending_creates.empty()) {
    for (TabPoolObserver& observer : observers_) {
      observer.OnTabPoolChanged();
    }
  }
}

void TabPoolService::CreateSingleMirror(SessionID target_window_id,
                                        SessionID source_window_id,
                                        SessionID source_tab_id,
                                        int source_index,
                                        const std::u16string& title,
                                        const ui::ImageModel& favicon) {
  // Find the target tab strip by window ID.
  TabStripModel* target_strip = nullptr;
  for (const auto& [tab_strip, window_id] : window_tab_strip_map_) {
    if (window_id == target_window_id) {
      target_strip = tab_strip;
      break;
    }
  }
  if (!target_strip) {
    return;  // Window was closed since we scheduled this.
  }

  // Check if a mirror for this source tab already exists in the target window.
  for (int i = 0; i < target_strip->count(); ++i) {
    content::WebContents* contents = target_strip->GetWebContentsAt(i);
    MirrorTabData* data =
        contents ? MirrorTabData::FromWebContents(contents) : nullptr;
    if (data && data->source_tab_id() == source_tab_id) {
      return;  // Mirror already exists, skip.
    }
  }

  ++processing_depth_;

  content::WebContents::CreateParams params(profile_);
  std::unique_ptr<content::WebContents> mirror =
      content::WebContents::Create(params);
  MirrorTabData::CreateForWebContents(mirror.get(), source_window_id,
                                      source_tab_id, source_index, title,
                                      favicon);
  LOG(ERROR) << "[TabPool] Creating mirror in window "
             << target_window_id.id() << " for tab " << source_tab_id.id();

  // Append mirrors at the end of the tab strip so new tabs always
  // appear at the bottom in every window.
  target_strip->InsertWebContentsAt(target_strip->count(), std::move(mirror),
                                    ADD_NONE);

  --processing_depth_;

  for (TabPoolObserver& observer : observers_) {
    observer.OnTabPoolChanged();
  }
}

void TabPoolService::CloseRealTabAndMirrors(SessionID source_tab_id) {
  ++processing_depth_;

  // First remove all mirrors for this tab across all windows.
  // Copy the map keys to avoid mutation during iteration.
  RemoveMirrorsForTab(source_tab_id);

  // Then find and close the real tab. Take a snapshot of the map
  // since CloseWebContentsAt can trigger OnBrowserClosed which
  // mutates window_tab_strip_map_.
  std::vector<std::pair<TabStripModel*, SessionID>> windows_snapshot(
      window_tab_strip_map_.begin(), window_tab_strip_map_.end());

  for (const auto& [tab_strip, window_id] : windows_snapshot) {
    // Verify this window still exists (may have been closed during
    // mirror removal if the mirror was the last tab).
    if (window_tab_strip_map_.find(tab_strip) == window_tab_strip_map_.end()) {
      continue;
    }
    for (int i = tab_strip->count() - 1; i >= 0; --i) {
      content::WebContents* contents = tab_strip->GetWebContentsAt(i);
      if (!contents || MirrorTabData::IsMirrorTab(contents)) {
        continue;
      }
      SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
      if (tab_id == source_tab_id) {
        LOG(ERROR) << "[TabPool] Closing real tab " << source_tab_id.id()
                   << " in window " << window_id.id();
        tab_strip->CloseWebContentsAt(i, TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
        --processing_depth_;
        return;
      }
    }
  }

  --processing_depth_;
}

void TabPoolService::RemoveMirrorsForTab(SessionID source_tab_id) {
  // Snapshot the map since CloseWebContentsAt can trigger OnBrowserClosed
  // which erases from window_tab_strip_map_ — iterating a map while it's
  // being mutated is undefined behavior.
  std::vector<std::pair<TabStripModel*, SessionID>> windows_snapshot(
      window_tab_strip_map_.begin(), window_tab_strip_map_.end());

  for (const auto& [tab_strip, window_id] : windows_snapshot) {
    // Verify this window still exists in the map.
    if (window_tab_strip_map_.find(tab_strip) == window_tab_strip_map_.end()) {
      continue;
    }
    for (int i = tab_strip->count() - 1; i >= 0; --i) {
      content::WebContents* contents = tab_strip->GetWebContentsAt(i);
      MirrorTabData* data =
          contents ? MirrorTabData::FromWebContents(contents) : nullptr;
      if (data && data->source_tab_id() == source_tab_id) {
        tab_strip->CloseWebContentsAt(i, TabCloseTypes::CLOSE_NONE);
      }
    }
  }
}

void TabPoolService::RemoveMirrorsFromWindow(TabStripModel* tab_strip) {
  for (int i = tab_strip->count() - 1; i >= 0; --i) {
    content::WebContents* contents = tab_strip->GetWebContentsAt(i);
    if (contents && MirrorTabData::IsMirrorTab(contents)) {
      tab_strip->CloseWebContentsAt(i, TabCloseTypes::CLOSE_NONE);
    }
  }
}

}  // namespace tab_pool
