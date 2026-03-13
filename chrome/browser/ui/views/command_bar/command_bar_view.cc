// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/command_bar/command_bar_view.h"

#include <algorithm>

#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/browser_navigator.h"
#include "chrome/browser/ui/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "content/public/browser/web_contents.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "components/omnibox/browser/autocomplete_classifier.h"
#include "components/omnibox/browser/autocomplete_controller.h"
#include "components/omnibox/browser/autocomplete_enums.h"
#include "components/omnibox/browser/autocomplete_input.h"
#include "components/omnibox/browser/autocomplete_match.h"
#include "third_party/metrics_proto/omnibox_event.pb.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/background.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/painter.h"

namespace command_bar {

namespace {

constexpr int kBarWidth = 600;
constexpr int kBarMaxHeight = 500;
constexpr int kBarCornerRadius = 12;
constexpr int kTextfieldHeight = 48;
constexpr int kResultRowHeight = 40;
constexpr int kMaxResults = 8;
constexpr int kBarPadding = 8;

constexpr SkColor kScrimColor = SkColorSetA(SK_ColorBLACK, 0x80);
constexpr SkColor kBarBackground = SkColorSetRGB(0x2D, 0x2D, 0x2D);
constexpr SkColor kTextfieldBackground = SkColorSetRGB(0x3A, 0x3A, 0x3A);
constexpr SkColor kResultHoverColor = SkColorSetRGB(0x44, 0x44, 0x44);
constexpr SkColor kTextColor = SkColorSetRGB(0xE8, 0xE8, 0xE8);
constexpr SkColor kDescriptionColor = SkColorSetRGB(0x99, 0x99, 0x99);
// A rounded-rect background.
class RoundedBackground : public views::Background {
 public:
  RoundedBackground(SkColor color, int radius)
      : color_(color), radius_(radius) {}

  void Paint(gfx::Canvas* canvas, views::View* view) const override {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(color_);
    canvas->DrawRoundRect(gfx::RectF(view->GetLocalBounds()), radius_, flags);
  }

 private:
  SkColor color_;
  int radius_;
};

}  // namespace

// --- CommandBarResultView ---

CommandBarResultView::CommandBarResultView(const std::u16string& title,
                                           const std::u16string& description,
                                           bool is_tab_match) {
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal,
      gfx::Insets::TLBR(0, 12, 0, 12), 8));
  layout->set_cross_axis_alignment(
      views::BoxLayout::CrossAxisAlignment::kCenter);

  // Icon placeholder (magnifying glass or tab icon).
  icon_ = AddChildView(std::make_unique<views::ImageView>());
  icon_->SetPreferredSize(gfx::Size(16, 16));

  // Title.
  title_label_ = AddChildView(std::make_unique<views::Label>(title));
  title_label_->SetEnabledColor(kTextColor);
  title_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  layout->SetFlexForView(title_label_, 1);

  // Description (e.g., "Switch to Tab").
  if (!description.empty()) {
    description_label_ =
        AddChildView(std::make_unique<views::Label>(description));
    description_label_->SetEnabledColor(kDescriptionColor);
    description_label_->SetHorizontalAlignment(gfx::ALIGN_RIGHT);
  } else if (is_tab_match) {
    description_label_ =
        AddChildView(std::make_unique<views::Label>(u"Switch to Tab"));
    description_label_->SetEnabledColor(kDescriptionColor);
    description_label_->SetHorizontalAlignment(gfx::ALIGN_RIGHT);
  }

  SetPreferredSize(gfx::Size(kBarWidth - 2 * kBarPadding, kResultRowHeight));
}

CommandBarResultView::~CommandBarResultView() = default;

void CommandBarResultView::SetSelected(bool selected) {
  selected_ = selected;
  if (selected) {
    SetBackground(
        std::make_unique<RoundedBackground>(kResultHoverColor, 6));
  } else {
    SetBackground(nullptr);
  }
  SchedulePaint();
}

BEGIN_METADATA(CommandBarResultView)
END_METADATA

// --- CommandBarView ---

CommandBarView::CommandBarView(Browser* browser) : browser_(browser) {
  // No layout manager — we position children manually in Layout().
  SetVisible(false);

  // Paint to a compositor layer so the command bar overlays all other views
  // without being constrained by BrowserView's layout manager.
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);

  // Scrim (semi-transparent background).
  scrim_ = AddChildView(std::make_unique<views::View>());
  scrim_->SetBackground(views::CreateSolidBackground(kScrimColor));

  // Bar container — centered in Layout().
  bar_container_ =
      AddChildView(std::make_unique<views::BoxLayoutView>());
  bar_container_->SetOrientation(views::BoxLayout::Orientation::kVertical);
  bar_container_->SetInsideBorderInsets(gfx::Insets(kBarPadding));
  bar_container_->SetBetweenChildSpacing(4);
  bar_container_->SetBackground(
      std::make_unique<RoundedBackground>(kBarBackground, kBarCornerRadius));

  // Text field.
  textfield_ =
      bar_container_->AddChildView(std::make_unique<views::Textfield>());
  textfield_->SetPlaceholderText(u"Search or Enter URL...");
  textfield_->SetTextColor(kTextColor);
  textfield_->SetBackgroundColor(kTextfieldBackground);
  textfield_->SetPreferredSize(
      gfx::Size(kBarWidth - 2 * kBarPadding, kTextfieldHeight));
  textfield_->set_controller(this);

  // Results container.
  results_container_ =
      bar_container_->AddChildView(std::make_unique<views::BoxLayoutView>());
  results_container_->SetOrientation(
      views::BoxLayout::Orientation::kVertical);

  // Create autocomplete controller.
  Profile* profile = browser_->profile();
  AutocompleteControllerConfig config{
      .provider_types = AutocompleteClassifier::DefaultOmniboxProviders()};
  autocomplete_controller_ = std::make_unique<AutocompleteController>(
      std::make_unique<ChromeAutocompleteProviderClient>(profile), config);
  autocomplete_controller_->AddObserver(this);
}

CommandBarView::~CommandBarView() {
  if (autocomplete_controller_) {
    autocomplete_controller_->RemoveObserver(this);
  }
}

void CommandBarView::Show() {
  // Size to fill the entire parent (BrowserView).
  if (parent()) {
    SetBoundsRect(parent()->GetLocalBounds());
  }
  SetVisible(true);
  textfield_->SetText(u"");
  textfield_->RequestFocus();
  selected_index_ = -1;
  results_container_->RemoveAllChildViews();
  matches_.clear();
  InvalidateLayout();
}

void CommandBarView::Hide() {
  SetVisible(false);
  if (autocomplete_controller_) {
    autocomplete_controller_->Stop(AutocompleteStopReason::kClobbered);
  }
}

void CommandBarView::Layout(PassKey) {
  // Scrim fills the entire view.
  scrim_->SetBoundsRect(GetLocalBounds());

  // Calculate bar height based on content.
  int result_count = static_cast<int>(results_container_->children().size());
  int results_height =
      result_count * kResultRowHeight + (result_count > 0 ? 4 : 0);
  int bar_height = std::min(
      kTextfieldHeight + 2 * kBarPadding + results_height, kBarMaxHeight);

  // Center the bar horizontally and place it ~25% from the top.
  int x = (width() - kBarWidth) / 2;
  int y = height() / 4;
  bar_container_->SetBounds(x, y, kBarWidth, bar_height);

  // Let the bar container lay out its children.
  bar_container_->DeprecatedLayoutImmediately();
}

bool CommandBarView::OnKeyPressed(const ui::KeyEvent& event) {
  if (event.key_code() == ui::VKEY_ESCAPE) {
    Hide();
    return true;
  }
  return false;
}

void CommandBarView::ContentsChanged(views::Textfield* sender,
                                     const std::u16string& new_contents) {
  if (new_contents.empty()) {
    matches_.clear();
    results_container_->RemoveAllChildViews();
    selected_index_ = -1;
    InvalidateLayout();
    return;
  }

  ChromeAutocompleteSchemeClassifier classifier(browser_->profile());
  AutocompleteInput input(
      new_contents,
      metrics::OmniboxEventProto::BLANK,
      classifier);
  autocomplete_controller_->Start(input);
}

bool CommandBarView::HandleKeyEvent(views::Textfield* sender,
                                    const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed) {
    return false;
  }

  if (key_event.key_code() == ui::VKEY_RETURN) {
    CommitSelection();
    return true;
  }
  if (key_event.key_code() == ui::VKEY_ESCAPE) {
    Hide();
    return true;
  }
  if (key_event.key_code() == ui::VKEY_DOWN) {
    MoveSelection(1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_UP) {
    MoveSelection(-1);
    return true;
  }
  return false;
}

void CommandBarView::OnResultChanged(AutocompleteController* controller,
                                     bool default_match_changed) {
  UpdateResults();
}

void CommandBarView::UpdateResults() {
  results_container_->RemoveAllChildViews();
  matches_.clear();
  selected_index_ = -1;

  const AutocompleteResult& result = autocomplete_controller_->result();
  int count = std::min(static_cast<int>(result.size()), kMaxResults);

  for (int i = 0; i < count; ++i) {
    const AutocompleteMatch& match = result.match_at(i);
    matches_.push_back(match);

    std::u16string title = match.contents;
    if (title.empty()) {
      title = match.description;
    }

    std::u16string description;
    if (!match.description.empty() && match.description != match.contents) {
      description = match.description;
    }

    bool is_tab_match = match.has_tab_match.value_or(false);
    auto* row = results_container_->AddChildView(
        std::make_unique<CommandBarResultView>(title, description,
                                               is_tab_match));
    if (i == 0) {
      selected_index_ = 0;
      row->SetSelected(true);
    }
  }

  InvalidateLayout();
}

void CommandBarView::CommitSelection() {
  Hide();

  std::u16string text(textfield_->GetText());
  if (text.empty()) {
    return;
  }

  GURL url;
  if (selected_index_ >= 0 &&
      selected_index_ < static_cast<int>(matches_.size())) {
    url = matches_[selected_index_].destination_url;
  }

  if (!url.is_valid()) {
    // Try to parse as URL or fall back to Google search.
    ChromeAutocompleteSchemeClassifier classifier(browser_->profile());
    AutocompleteInput input(
        text,
        metrics::OmniboxEventProto::BLANK,
        classifier);
    if (input.canonicalized_url().is_valid()) {
      url = input.canonicalized_url();
    } else {
      // Simple fallback: use Google search with the raw text.
      std::string utf8_text = base::UTF16ToUTF8(text);
      url = GURL("https://www.google.com/search?q=" + utf8_text);
    }
  }

  // If the active tab is an NTP (empty), navigate it instead of creating
  // a new tab. This matches Arc's behavior where new windows don't
  // accumulate NTP tabs.
  content::WebContents* active_contents =
      browser_->tab_strip_model()->GetActiveWebContents();
  bool active_is_ntp =
      active_contents &&
      (active_contents->GetLastCommittedURL().is_empty() ||
       active_contents->GetLastCommittedURL() == GURL("chrome://newtab/") ||
       active_contents->GetLastCommittedURL() == GURL("chrome://new-tab-page/"));

  NavigateParams params(browser_, url, ui::PAGE_TRANSITION_TYPED);
  params.disposition = active_is_ntp
                           ? WindowOpenDisposition::CURRENT_TAB
                           : WindowOpenDisposition::NEW_FOREGROUND_TAB;
  Navigate(&params);
}

void CommandBarView::MoveSelection(int delta) {
  if (matches_.empty()) {
    return;
  }

  // Deselect current.
  if (selected_index_ >= 0 &&
      selected_index_ < static_cast<int>(results_container_->children().size())) {
    static_cast<CommandBarResultView*>(
        results_container_->children()[selected_index_])
        ->SetSelected(false);
  }

  // Move.
  int count = static_cast<int>(matches_.size());
  selected_index_ += delta;
  if (selected_index_ < 0) {
    selected_index_ = count - 1;
  } else if (selected_index_ >= count) {
    selected_index_ = 0;
  }

  // Select new.
  static_cast<CommandBarResultView*>(
      results_container_->children()[selected_index_])
      ->SetSelected(true);
}

BEGIN_METADATA(CommandBarView)
END_METADATA

}  // namespace command_bar
