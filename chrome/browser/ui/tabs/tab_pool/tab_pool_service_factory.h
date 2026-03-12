// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_FACTORY_H_
#define CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_FACTORY_H_

#include "base/no_destructor.h"
#include "chrome/browser/profiles/profile_keyed_service_factory.h"

class Profile;

namespace tab_pool {

class TabPoolService;

// Singleton that owns all TabPoolServices and associates them with Profiles.
class TabPoolServiceFactory : public ProfileKeyedServiceFactory {
 public:
  static TabPoolService* GetForProfile(Profile* profile);
  static TabPoolServiceFactory* GetInstance();

 private:
  friend base::NoDestructor<TabPoolServiceFactory>;

  TabPoolServiceFactory();
  ~TabPoolServiceFactory() override;

  // BrowserContextKeyedServiceFactory:
  std::unique_ptr<KeyedService> BuildServiceInstanceForBrowserContext(
      content::BrowserContext* profile) const override;
  bool ServiceIsCreatedWithBrowserContext() const override;
  bool ServiceIsNULLWhileTesting() const override;
};

}  // namespace tab_pool

#endif  // CHROME_BROWSER_UI_TABS_TAB_POOL_TAB_POOL_SERVICE_FACTORY_H_
