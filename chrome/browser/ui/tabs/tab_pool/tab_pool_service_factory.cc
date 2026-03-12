// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_pool/tab_pool_service_factory.h"

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/tabs/tab_pool/tab_pool_service.h"

namespace tab_pool {

// static
TabPoolService* TabPoolServiceFactory::GetForProfile(Profile* profile) {
  return static_cast<TabPoolService*>(
      GetInstance()->GetServiceForBrowserContext(profile, true));
}

// static
TabPoolServiceFactory* TabPoolServiceFactory::GetInstance() {
  static base::NoDestructor<TabPoolServiceFactory> instance;
  return instance.get();
}

TabPoolServiceFactory::TabPoolServiceFactory()
    : ProfileKeyedServiceFactory(
          "TabPoolService",
          ProfileSelections::Builder()
              .WithRegular(ProfileSelection::kOriginalOnly)
              .WithGuest(ProfileSelection::kOriginalOnly)
              .WithAshInternals(ProfileSelection::kNone)
              .Build()) {}

TabPoolServiceFactory::~TabPoolServiceFactory() = default;

std::unique_ptr<KeyedService>
TabPoolServiceFactory::BuildServiceInstanceForBrowserContext(
    content::BrowserContext* profile) const {
  return std::make_unique<TabPoolService>(static_cast<Profile*>(profile));
}

bool TabPoolServiceFactory::ServiceIsCreatedWithBrowserContext() const {
  return true;
}

bool TabPoolServiceFactory::ServiceIsNULLWhileTesting() const {
  return true;
}

}  // namespace tab_pool
