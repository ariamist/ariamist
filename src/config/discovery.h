#pragma once

#include <huxerui/task.h>
#include <map>
#include <string>
#include <vector>

namespace ariamist {

using ModelEfforts = std::map<std::string, std::vector<std::string>>;
bool ValidEffort(const std::string& value);

struct ProviderInfo {
  std::string name;
  std::string models_url;
  std::string balance_url;
  std::string balance_field;
  bool post = false;
  std::string id;
  ModelEfforts efforts;
  std::string Encode() const;
  static ProviderInfo Decode(const std::string& value);
};

struct ProviderQuery {
  std::string base_url;
  std::string protocol;
  ProviderInfo info;
  bool balance = false;
};

struct ProviderResponse {
  std::vector<std::string> models;
  std::string balance;
  int status = 0;
  ModelEfforts efforts;
  bool operator==(const ProviderResponse&) const = default;
};

std::string ProviderBase(std::string url);
std::vector<std::string> ProviderUrls(const ProviderQuery& query);
huxerui::Task<ProviderResponse> InspectProvider(ProviderQuery query, std::string key);

} // namespace ariamist
