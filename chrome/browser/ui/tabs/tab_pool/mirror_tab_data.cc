// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_pool/mirror_tab_data.h"

namespace tab_pool {

MirrorTabData::MirrorTabData(content::WebContents* contents,
                             SessionID source_window_id,
                             SessionID source_tab_id,
                             int source_tab_index,
                             const std::u16string& source_title,
                             const ui::ImageModel& source_favicon)
    : content::WebContentsUserData<MirrorTabData>(*contents),
      source_window_id_(source_window_id),
      source_tab_id_(source_tab_id),
      source_tab_index_(source_tab_index),
      source_title_(source_title),
      source_favicon_(source_favicon) {}

MirrorTabData::~MirrorTabData() = default;

// static
bool MirrorTabData::IsMirrorTab(content::WebContents* contents) {
  return FromWebContents(contents) != nullptr;
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(MirrorTabData);

}  // namespace tab_pool
