#pragma once

#include <huxerui/task.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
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
  ModelEfforts custom_efforts;
  ModelEfforts disabled_efforts;
  std::vector<std::string> EffortLevels(const std::string& model, const std::string& active) const;
  bool EffortEnabled(const std::string& model, const std::string& level) const;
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
  std::optional<double> five_hour_remaining;
  std::optional<double> weekly_remaining;
  std::optional<double> monthly_remaining;
  std::optional<double> monthly_code_remaining;
  bool HasQuota() const {
    return five_hour_remaining || weekly_remaining || monthly_remaining || monthly_code_remaining;
  }
  bool operator==(const ProviderResponse&) const = default;
};

std::string CheckedOrigin(const std::string& url);
std::string ProviderBase(std::string url, std::string_view protocol = {});
std::string ProviderKeyScope(const std::string& base);
std::vector<std::string> ProviderUrls(const ProviderQuery& query);
huxerui::Task<ProviderResponse> InspectProvider(ProviderQuery query, std::string key);

} // namespace ariamist
