// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_COMMAND_BAR_COMMAND_BAR_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_COMMAND_BAR_COMMAND_BAR_VIEW_H_

#include <memory>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "components/omnibox/browser/autocomplete_controller.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/view.h"

struct AutocompleteMatch;
class Browser;
class Profile;

namespace views {
class BoxLayoutView;
class ImageView;
class Label;
class Textfield;
}  // namespace views

namespace command_bar {

// A single result row in the command bar.
class CommandBarResultView : public views::View {
  METADATA_HEADER(CommandBarResultView, views::View)
 public:
  CommandBarResultView(const std::u16string& title,
                       const std::u16string& description,
                       bool is_tab_match);
  ~CommandBarResultView() override;

  void SetSelected(bool selected);

 private:
  raw_ptr<views::ImageView> icon_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> description_label_ = nullptr;
  bool selected_ = false;
};

// Arc-like command bar overlay. Shows a centered search/URL input with
// autocomplete suggestions. Triggered by Cmd+T instead of opening a new tab.
class CommandBarView : public views::View,
                       public views::TextfieldController,
                       public AutocompleteController::Observer {
  METADATA_HEADER(CommandBarView, views::View)
 public:
  explicit CommandBarView(Browser* browser);
  ~CommandBarView() override;

  // Shows the command bar overlay, dimming the background.
  void Show();

  // Hides the command bar and cleans up.
  void Hide();

  bool is_visible() const { return GetVisible(); }

  // views::View:
  void Layout(PassKey) override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override;

  // AutocompleteController::Observer:
  void OnResultChanged(AutocompleteController* controller,
                       bool default_match_changed) override;

 private:
  void UpdateResults();
  void CommitSelection();
  void MoveSelection(int delta);

  raw_ptr<Browser> browser_;

  // The dimming scrim behind the command bar.
  raw_ptr<views::View> scrim_ = nullptr;

  // The main command bar container (dark rounded rect).
  raw_ptr<views::BoxLayoutView> bar_container_ = nullptr;

  // The text input field.
  raw_ptr<views::Textfield> textfield_ = nullptr;

  // Container for result rows.
  raw_ptr<views::BoxLayoutView> results_container_ = nullptr;

  // Current autocomplete matches.
  std::vector<AutocompleteMatch> matches_;

  // Currently selected index (-1 = none).
  int selected_index_ = -1;

  // Autocomplete controller for suggestions.
  std::unique_ptr<AutocompleteController> autocomplete_controller_;
};

}  // namespace command_bar

#endif  // CHROME_BROWSER_UI_VIEWS_COMMAND_BAR_COMMAND_BAR_VIEW_H_
