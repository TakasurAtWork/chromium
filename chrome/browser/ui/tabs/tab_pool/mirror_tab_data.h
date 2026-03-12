// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_TABS_TAB_POOL_MIRROR_TAB_DATA_H_
#define CHROME_BROWSER_UI_TABS_TAB_POOL_MIRROR_TAB_DATA_H_

#include <string>

#include "components/sessions/core/session_id.h"
#include "content/public/browser/web_contents_user_data.h"
#include "ui/base/models/image_model.h"

namespace tab_pool {

// UserData attached to mirror WebContents to identify them as mirrors
// of tabs in other windows. A mirror tab is a lightweight placeholder
// that shows the title/favicon of a real tab in another window.
class MirrorTabData
    : public content::WebContentsUserData<MirrorTabData> {
 public:
  ~MirrorTabData() override;

  // The window that owns the real (source) tab.
  SessionID source_window_id() const { return source_window_id_; }

  // The real tab's session ID in the source window.
  SessionID source_tab_id() const { return source_tab_id_; }

  // The index of the real tab in the source window's tab strip.
  int source_tab_index() const { return source_tab_index_; }
  void set_source_tab_index(int index) { source_tab_index_ = index; }

  // Cached title and favicon from the source tab.
  const std::u16string& source_title() const { return source_title_; }
  void set_source_title(const std::u16string& title) {
    source_title_ = title;
  }

  const ui::ImageModel& source_favicon() const { return source_favicon_; }
  void set_source_favicon(const ui::ImageModel& favicon) {
    source_favicon_ = favicon;
  }

  // Returns true if this WebContents is a mirror tab.
  static bool IsMirrorTab(content::WebContents* contents);

 private:
  friend class content::WebContentsUserData<MirrorTabData>;

  MirrorTabData(content::WebContents* contents,
                SessionID source_window_id,
                SessionID source_tab_id,
                int source_tab_index,
                const std::u16string& source_title,
                const ui::ImageModel& source_favicon);

  SessionID source_window_id_;
  SessionID source_tab_id_;
  int source_tab_index_;
  std::u16string source_title_;
  ui::ImageModel source_favicon_;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace tab_pool

#endif  // CHROME_BROWSER_UI_TABS_TAB_POOL_MIRROR_TAB_DATA_H_
