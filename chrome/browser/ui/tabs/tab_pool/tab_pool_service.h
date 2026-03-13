// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_H_
#define CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_H_

#include <map>
#include <optional>
#include <set>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/scoped_observation.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/keyed_service/core/keyed_service.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/models/image_model.h"

class Browser;
class BrowserWindowInterface;
enum class TabChangeType;
class GlobalBrowserCollection;
class Profile;
class TabStripModel;

namespace tabs {
class TabInterface;
}

namespace content {
class WebContents;
}

namespace tab_pool {

// Observer interface for TabPoolService.
class TabPoolObserver : public base::CheckedObserver {
 public:
  virtual void OnTabActiveWindowChanged(
      SessionID tab_id,
      std::optional<SessionID> old_window_id,
      SessionID new_window_id) {}
  virtual void OnTabPoolChanged() {}
};

// Manages a unified tab pool across all browser windows for a profile.
// Creates mirror tabs in other windows so users can see and activate
// tabs from any window. Handles tab transfer when a mirror is clicked.
class TabPoolService : public BrowserCollectionObserver,
                       public TabStripModelObserver,
                       public KeyedService {
 public:
  explicit TabPoolService(Profile* profile);
  TabPoolService(const TabPoolService&) = delete;
  TabPoolService& operator=(const TabPoolService&) = delete;
  ~TabPoolService() override;

  // KeyedService:
  void Shutdown() override;

  // Returns the window ID where the given tab is currently active.
  std::optional<SessionID> GetActiveWindowForTab(SessionID tab_id) const;

  // Returns true if the tab is active in a window other than |window_id|.
  bool IsTabActiveInOtherWindow(SessionID tab_id, SessionID window_id) const;

  // Transfers a real tab from its source window to |target_window|,
  // replacing the mirror tab. Returns true on success.
  bool TransferTabToWindow(content::WebContents* mirror_contents,
                           TabStripModel* target_tab_strip);

  size_t tracked_window_count() const { return window_tab_strip_map_.size(); }

  void AddObserver(TabPoolObserver* observer);
  void RemoveObserver(TabPoolObserver* observer);

 private:
  // BrowserCollectionObserver:
  void OnBrowserCreated(BrowserWindowInterface* browser) override;
  void OnBrowserClosed(BrowserWindowInterface* browser) override;

  // TabStripModelObserver:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabChangedAt(tabs::TabInterface* tab,
                      int index,
                      TabChangeType change_type) override;

  // Schedules a deferred mirror sync. Multiple calls coalesce into one.
  void ScheduleMirrorSync();

  // Runs the actual mirror sync — ensures every window has mirrors for
  // all real tabs in other windows, and removes stale mirrors.
  void SyncAllMirrors();

  // Creates a single mirror tab in the target window. Posted as a separate
  // task from SyncAllMirrors to avoid view hierarchy conflicts during paint.
  void CreateSingleMirror(SessionID target_window_id,
                          SessionID source_window_id,
                          SessionID source_tab_id,
                          int source_index,
                          const std::u16string& title,
                          const ui::ImageModel& favicon);

  // Closes the real tab and all its mirrors across all windows.
  void CloseRealTabAndMirrors(SessionID source_tab_id);

  // Removes all mirror tabs that reference the given source tab.
  void RemoveMirrorsForTab(SessionID source_tab_id);

  // Removes all mirror tabs from a specific window.
  void RemoveMirrorsFromWindow(TabStripModel* tab_strip);

  // Guard to prevent re-entrant mirror creation. Uses a counter instead
  // of a boolean so nested callers don't prematurely clear the guard.
  int processing_depth_ = 0;

  // Whether a mirror sync is already scheduled.
  bool mirror_sync_pending_ = false;

  // Maps tab SessionID to the window SessionID where it is active.
  std::map<SessionID, SessionID> tab_active_window_map_;

  // Maps TabStripModel* to its owning window's SessionID.
  std::map<TabStripModel*, SessionID> window_tab_strip_map_;

  raw_ptr<Profile> profile_;

  base::ObserverList<TabPoolObserver> observers_;

  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver>
      browser_collection_observation_{this};

  base::WeakPtrFactory<TabPoolService> weak_factory_{this};
};

}  // namespace tab_pool

#endif  // CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_H_
