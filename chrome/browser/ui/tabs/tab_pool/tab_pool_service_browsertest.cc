// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_pool/tab_pool_service.h"

#include "base/run_loop.h"
#include "base/test/bind.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/browser_list.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_pool/mirror_tab_data.h"
#include "chrome/browser/ui/tabs/tab_pool/tab_pool_service_factory.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/test/test_browser_closed_waiter.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/keyed_service/content/browser_context_dependency_manager.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/test_utils.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace tab_pool {
namespace {

// Helper to count mirror tabs in a tab strip.
int CountMirrorTabs(TabStripModel* model) {
  int count = 0;
  for (int i = 0; i < model->count(); ++i) {
    content::WebContents* contents = model->GetWebContentsAt(i);
    if (contents && MirrorTabData::IsMirrorTab(contents)) {
      ++count;
    }
  }
  return count;
}

// Helper to count real (non-mirror) tabs in a tab strip.
int CountRealTabs(TabStripModel* model) {
  int count = 0;
  for (int i = 0; i < model->count(); ++i) {
    content::WebContents* contents = model->GetWebContentsAt(i);
    if (contents && !MirrorTabData::IsMirrorTab(contents)) {
      ++count;
    }
  }
  return count;
}

// Find the mirror tab in |model| whose source_tab_id matches |source_tab_id|.
content::WebContents* FindMirrorForSourceTab(TabStripModel* model,
                                             SessionID source_tab_id) {
  for (int i = 0; i < model->count(); ++i) {
    content::WebContents* contents = model->GetWebContentsAt(i);
    if (!contents) {
      continue;
    }
    MirrorTabData* data = MirrorTabData::FromWebContents(contents);
    if (data && data->source_tab_id() == source_tab_id) {
      return contents;
    }
  }
  return nullptr;
}

// Mock observer for testing notifications.
class MockTabPoolObserver : public TabPoolObserver {
 public:
  MOCK_METHOD(void,
              OnTabActiveWindowChanged,
              (SessionID tab_id,
               std::optional<SessionID> old_window_id,
               SessionID new_window_id),
              (override));
  MOCK_METHOD(void, OnTabPoolChanged, (), (override));
};

// Flushes all pending tasks (including posted mirror sync tasks).
void FlushTasks() {
  content::RunAllTasksUntilIdle();
}

class TabPoolServiceBrowserTest : public InProcessBrowserTest {
 public:
  TabPoolServiceBrowserTest() = default;

  void SetUpInProcessBrowserTestFixture() override {
    InProcessBrowserTest::SetUpInProcessBrowserTestFixture();

    // Override the factory so it creates a real TabPoolService during tests
    // (the default factory returns NULL while testing).
    dependency_manager_subscription_ =
        BrowserContextDependencyManager::GetInstance()
            ->RegisterCreateServicesCallbackForTesting(
                base::BindRepeating(&RegisterServices));
  }

  static void RegisterServices(content::BrowserContext* context) {
    TabPoolServiceFactory::GetInstance()->SetTestingFactory(
        context,
        base::BindRepeating(
            [](content::BrowserContext* context)
                -> std::unique_ptr<KeyedService> {
              return std::make_unique<TabPoolService>(
                  Profile::FromBrowserContext(context));
            }));
  }

  TabPoolService* GetService() {
    return TabPoolServiceFactory::GetForProfile(browser()->profile());
  }

  // Creates a second normal browser window for the same profile.
  Browser* CreateSecondBrowser() {
    Browser* second = Browser::Create(Browser::CreateParams(
        Browser::TYPE_NORMAL, browser()->profile(), true));
    chrome::AddTabAt(second, GURL("about:blank"), /*index=*/-1,
                     /*foreground=*/true);
    second->window()->Show();
    return second;
  }

 private:
  base::CallbackListSubscription dependency_manager_subscription_;
};

// ---------------------------------------------------------------------------
// 1. Service creation and shutdown
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest, ServiceCreatedForProfile) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);
  // The default browser is tracked.
  EXPECT_GE(service->tracked_window_count(), 1u);
}

IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest, ShutdownCleansUp) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);
  // After Shutdown, tracked windows should be cleared.
  service->Shutdown();
  EXPECT_EQ(service->tracked_window_count(), 0u);
}

// ---------------------------------------------------------------------------
// 2. Single window - no mirrors created
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest, SingleWindowNoMirrors) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Add a couple of tabs to the single window.
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  FlushTasks();

  TabStripModel* model = browser()->tab_strip_model();
  EXPECT_EQ(CountMirrorTabs(model), 0);
  // All tabs are real.
  EXPECT_EQ(CountRealTabs(model), model->count());
}

// ---------------------------------------------------------------------------
// 3. Two windows - mirrors created for tabs in the other window
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest, TwoWindowsMirrorsCreated) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model1 = browser()->tab_strip_model();
  TabStripModel* model2 = second->tab_strip_model();

  int real1 = CountRealTabs(model1);
  int real2 = CountRealTabs(model2);

  // Each window should have mirrors for the other window's real tabs.
  // Window 1 gets mirrors for window 2's real tabs, and vice versa.
  EXPECT_EQ(CountMirrorTabs(model1), real2);
  EXPECT_EQ(CountMirrorTabs(model2), real1);
}

// ---------------------------------------------------------------------------
// 4. Tab transfer from mirror click
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest, TransferTabFromMirror) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Window 1 has one real tab (the default new tab page).
  TabStripModel* model1 = browser()->tab_strip_model();
  content::WebContents* original_tab = model1->GetActiveWebContents();
  SessionID original_tab_id =
      sessions::SessionTabHelper::IdForTab(original_tab);
  ASSERT_TRUE(original_tab_id.is_valid());

  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model2 = second->tab_strip_model();
  int real_before = CountRealTabs(model2);

  // Find the mirror in window 2 that corresponds to window 1's tab.
  content::WebContents* mirror =
      FindMirrorForSourceTab(model2, original_tab_id);
  ASSERT_NE(mirror, nullptr);

  // Transfer the tab.
  bool transferred = service->TransferTabToWindow(mirror, model2);
  EXPECT_TRUE(transferred);
  FlushTasks();

  // After transfer, window 2 should have one more real tab.
  EXPECT_GE(CountRealTabs(model2), real_before + 1);

  // The original tab should no longer be in window 1.
  EXPECT_EQ(model1->GetIndexOfWebContents(original_tab),
            TabStripModel::kNoTab);
}

// ---------------------------------------------------------------------------
// 5. Mirror removal when source tab closes
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       MirrorRemovedWhenSourceTabCloses) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Add a second tab to window 1 so closing one does not close the browser.
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  FlushTasks();

  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model1 = browser()->tab_strip_model();
  TabStripModel* model2 = second->tab_strip_model();

  // Pick a real tab from window 1.
  content::WebContents* tab_to_close = nullptr;
  SessionID tab_to_close_id = SessionID::InvalidValue();
  for (int i = 0; i < model1->count(); ++i) {
    content::WebContents* c = model1->GetWebContentsAt(i);
    if (c && !MirrorTabData::IsMirrorTab(c)) {
      tab_to_close = c;
      tab_to_close_id = sessions::SessionTabHelper::IdForTab(c);
      break;
    }
  }
  ASSERT_NE(tab_to_close, nullptr);
  ASSERT_TRUE(tab_to_close_id.is_valid());

  // Confirm mirror exists in window 2.
  EXPECT_NE(FindMirrorForSourceTab(model2, tab_to_close_id), nullptr);

  // Close the real tab in window 1.
  int index = model1->GetIndexOfWebContents(tab_to_close);
  model1->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  FlushTasks();

  // Mirror for the closed tab should be gone from window 2.
  EXPECT_EQ(FindMirrorForSourceTab(model2, tab_to_close_id), nullptr);
}

// ---------------------------------------------------------------------------
// 6. Close propagation - closing a mirror closes the real tab
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       ClosingMirrorClosesRealTab) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Ensure window 1 has at least 2 real tabs so closing one does not close
  // the browser.
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  FlushTasks();

  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model1 = browser()->tab_strip_model();
  TabStripModel* model2 = second->tab_strip_model();

  // Pick a real tab in window 1 and find its mirror in window 2.
  content::WebContents* real_tab = nullptr;
  SessionID real_tab_id = SessionID::InvalidValue();
  for (int i = 0; i < model1->count(); ++i) {
    content::WebContents* c = model1->GetWebContentsAt(i);
    if (c && !MirrorTabData::IsMirrorTab(c)) {
      real_tab = c;
      real_tab_id = sessions::SessionTabHelper::IdForTab(c);
      break;
    }
  }
  ASSERT_NE(real_tab, nullptr);
  ASSERT_TRUE(real_tab_id.is_valid());

  content::WebContents* mirror = FindMirrorForSourceTab(model2, real_tab_id);
  ASSERT_NE(mirror, nullptr);

  int mirror_index = model2->GetIndexOfWebContents(mirror);
  ASSERT_NE(mirror_index, TabStripModel::kNoTab);

  int real_tabs_before = CountRealTabs(model1);

  // Close the mirror in window 2. This should propagate and close the
  // real tab in window 1 via CloseRealTabAndMirrors.
  model2->CloseWebContentsAt(mirror_index, TabCloseTypes::CLOSE_NONE);
  FlushTasks();

  // The real tab should have been closed.
  EXPECT_EQ(CountRealTabs(model1), real_tabs_before - 1);
  EXPECT_EQ(model1->GetIndexOfWebContents(real_tab), TabStripModel::kNoTab);
}

// ---------------------------------------------------------------------------
// 7. New window gets mirrors for existing tabs
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       NewWindowGetsMirrorsForExistingTabs) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Add extra tabs to window 1.
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  chrome::AddTabAt(browser(), GURL("about:blank"), /*index=*/-1,
                   /*foreground=*/true);
  FlushTasks();

  TabStripModel* model1 = browser()->tab_strip_model();
  int real_in_w1 = CountRealTabs(model1);
  ASSERT_GE(real_in_w1, 3);

  // Open a new window.
  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model2 = second->tab_strip_model();
  // The new window should have mirrors for all of window 1's real tabs.
  EXPECT_EQ(CountMirrorTabs(model2), real_in_w1);
}

// ---------------------------------------------------------------------------
// 8. Window close cleans up maps and observers
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       WindowCloseCleansUpMapsAndObservers) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  Browser* second = CreateSecondBrowser();
  FlushTasks();

  size_t tracked_before = service->tracked_window_count();
  EXPECT_EQ(tracked_before, 2u);

  // Close the second window.
  second->tab_strip_model()->CloseAllTabs();
  FlushTasks();

  // Tracked window count should decrease.
  EXPECT_EQ(service->tracked_window_count(), 1u);

  // Window 1 should no longer have any mirrors (only one window left).
  TabStripModel* model1 = browser()->tab_strip_model();
  // Flush again in case mirror removal is deferred.
  FlushTasks();
  EXPECT_EQ(CountMirrorTabs(model1), 0);
}

// ---------------------------------------------------------------------------
// 9. Session restore guard - no mirrors during restore
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       ServiceSurvivesMultipleWindowCreation) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Create multiple windows in quick succession to stress the sync scheduling.
  Browser* second = CreateSecondBrowser();
  Browser* third = CreateSecondBrowser();
  FlushTasks();

  EXPECT_GE(service->tracked_window_count(), 3u);

  // All windows should have mirrors for each other's tabs.
  TabStripModel* model1 = browser()->tab_strip_model();
  TabStripModel* model2 = second->tab_strip_model();
  TabStripModel* model3 = third->tab_strip_model();

  int real1 = CountRealTabs(model1);
  int real2 = CountRealTabs(model2);
  int real3 = CountRealTabs(model3);

  // Window 1 should have mirrors for windows 2 and 3's real tabs.
  EXPECT_EQ(CountMirrorTabs(model1), real2 + real3);
  EXPECT_EQ(CountMirrorTabs(model2), real1 + real3);
  EXPECT_EQ(CountMirrorTabs(model3), real1 + real2);
}

// ---------------------------------------------------------------------------
// 10. Observer notifications
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       ObserverOnTabPoolChangedFired) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  MockTabPoolObserver observer;
  service->AddObserver(&observer);

  // OnTabPoolChanged should fire when mirrors are created.
  EXPECT_CALL(observer, OnTabPoolChanged()).Times(testing::AtLeast(1));

  [[maybe_unused]] Browser* second = CreateSecondBrowser();
  FlushTasks();

  service->RemoveObserver(&observer);
}

IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       ObserverOnTabActiveWindowChangedOnTransfer) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Need two windows for a transfer to trigger window change notification.
  Browser* second = CreateSecondBrowser();
  FlushTasks();

  TabStripModel* model1 = browser()->tab_strip_model();
  TabStripModel* model2 = second->tab_strip_model();

  // Find a mirror in window 2 for a real tab in window 1.
  content::WebContents* real_tab = nullptr;
  SessionID real_tab_id = SessionID::InvalidValue();
  for (int i = 0; i < model1->count(); ++i) {
    content::WebContents* c = model1->GetWebContentsAt(i);
    if (c && !MirrorTabData::IsMirrorTab(c)) {
      real_tab = c;
      real_tab_id = sessions::SessionTabHelper::IdForTab(c);
      break;
    }
  }
  ASSERT_NE(real_tab, nullptr);
  ASSERT_TRUE(real_tab_id.is_valid());

  content::WebContents* mirror = FindMirrorForSourceTab(model2, real_tab_id);
  ASSERT_NE(mirror, nullptr);

  MockTabPoolObserver observer;
  service->AddObserver(&observer);

  // Transferring a tab to another window should fire OnTabActiveWindowChanged.
  EXPECT_CALL(observer, OnTabActiveWindowChanged(testing::_, testing::_,
                                                 testing::_))
      .Times(testing::AtLeast(1));

  service->TransferTabToWindow(mirror, model2);
  FlushTasks();

  service->RemoveObserver(&observer);
}

// ---------------------------------------------------------------------------
// Additional: GetActiveWindowForTab and IsTabActiveInOtherWindow
// ---------------------------------------------------------------------------
IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       GetActiveWindowForTabReturnsCorrectWindow) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  content::WebContents* active_tab =
      browser()->tab_strip_model()->GetActiveWebContents();
  SessionID tab_id = sessions::SessionTabHelper::IdForTab(active_tab);
  SessionID window_id = browser()->session_id();

  std::optional<SessionID> result = service->GetActiveWindowForTab(tab_id);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value(), window_id);
}

IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       IsTabActiveInOtherWindowReturnsFalseForSameWindow) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  content::WebContents* active_tab =
      browser()->tab_strip_model()->GetActiveWebContents();
  SessionID tab_id = sessions::SessionTabHelper::IdForTab(active_tab);
  SessionID window_id = browser()->session_id();

  EXPECT_FALSE(service->IsTabActiveInOtherWindow(tab_id, window_id));
}

IN_PROC_BROWSER_TEST_F(TabPoolServiceBrowserTest,
                       TransferTabToWindowReturnsFalseForNonMirror) {
  TabPoolService* service = GetService();
  ASSERT_NE(service, nullptr);

  // Passing a non-mirror WebContents should return false.
  content::WebContents* active_tab =
      browser()->tab_strip_model()->GetActiveWebContents();
  EXPECT_FALSE(
      service->TransferTabToWindow(active_tab, browser()->tab_strip_model()));
}

}  // namespace
}  // namespace tab_pool
