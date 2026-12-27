#pragma once

#include "config/discovery.h"
#include <huxerui/huxerui.h>

namespace ariamist {

struct ProviderClient {
  decltype(&InspectProvider) inspect = InspectProvider;
};

struct EffortCatalog {
  std::string base;
  ModelEfforts models;
  bool operator==(const EffortCatalog&) const = default;
};

using ProviderModels = huxerui::State<std::vector<std::string>>;
using ProviderText = huxerui::State<huxerui::TextEditingValue>;
std::vector<std::string> SplitModels(std::string_view value);
huxerui::View ProviderSecret(ProviderText token, std::string credential, std::string base,
                             std::string key, std::function<void()> submit = {});
huxerui::View ProviderLookup(ProviderQuery query, std::string credential, ProviderText token,
                             ProviderModels names, huxerui::State<EffortCatalog> catalog);
huxerui::View BalanceButton(ProviderQuery query, std::string credential);

} // namespace ariamist
