#include "config/discovery.h"

#include <huxerui/http.h>
#include <huxerui/data.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <optional>
#include <set>
#include <sstream>

namespace ariamist {
std::string CheckedOrigin(const std::string& url) {
  const auto parsed = huxerui::Uri::Parse(url);
  if (!parsed || parsed->Fragment() || parsed->Query() || url.find_first_of("\\ \r\n\t") != std::string::npos) return {};
  auto host = parsed->Authority().value_or("");
  if (host.empty() || host.find_first_of("@%") != host.npos) return {};
  if (parsed->Scheme() != "https") {
    if (parsed->Scheme() != "http") return {};
    if (host == "[::1]" || host.starts_with("[::1]:")) host = host.substr(0, 5);
    else host = host.substr(0, host.find(':'));
    if (host != "localhost" && host != "127.0.0.1" && host != "[::1]") return {};
  }
  return std::string(parsed->Scheme()) + "://" + std::string(*parsed->Authority());
}

namespace {
using Json = nlohmann::json;

const Json* Field(const Json& root, std::string_view path) {
  auto* value = &root;
  while (!path.empty()) {
    const auto end = path.find('.');
    const auto part = path.substr(0, end);
    if (part.empty()) return nullptr;
    if (value->is_array()) {
      std::size_t index = 0;
      const auto last = part.data() + part.size();
      auto result = std::from_chars(part.data(), last, index);
      if (result.ec != std::errc{} || result.ptr != last || index >= value->size()) return nullptr;
      value = &value->at(index);
    } else {
      auto it = value->find(part);
      if (it == value->end()) return nullptr;
      value = &*it;
    }
    if (end == path.npos) break;
    path.remove_prefix(end + 1);
  }
  return value;
}

std::optional<double> Number(const Json* value) {
  if (!value) return {};
  if (value->is_number()) return value->get<double>();
  if (!value->is_string()) return {};
  const auto& text = value->get_ref<const std::string&>();
  if (text.empty() || text.front() == '+') return {};
  // Floating-point charconv is unavailable on older Apple deployment targets.
  std::istringstream input(text);
  input.imbue(std::locale::classic());
  double number = 0;
  if (!(input >> std::noskipws >> number) || !input.eof() || !std::isfinite(number)) return {};
  return number;
}

std::string Amount(double value, const Json* currency) {
  std::ostringstream output;
  output.imbue(std::locale::classic());
  output.precision(12);
  output << value;
  auto amount = std::move(output).str();
  if (currency && currency->is_string()) {
    const auto& unit = currency->get_ref<const std::string&>();
    if (unit.size() == 3 && unit.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == unit.npos)
      amount += " " + unit;
  }
  return amount;
}

std::string Balance(const Json& doc, const std::string& field) {
  if (!field.empty()) {
    if (auto amount = Number(Field(doc, field))) return Amount(*amount, Field(doc, "currency"));
    return {};
  }
  if (auto* buckets = Field(doc, "balance_infos"); buckets && buckets->is_array()) {
    std::string result;
    for (const auto& bucket : *buckets) {
      auto amount = Number(Field(bucket, "total_balance"));
      if (auto available = Number(Field(bucket, "total_available")))
        amount = *available - Number(Field(bucket, "frozen_balance")).value_or(0);
      if (amount) {
        if (!result.empty()) result += " · ";
        result += Amount(*amount, Field(bucket, "currency"));
        if (result.size() > 128) break;
      }
    }
    return result;
  }
  auto credits = Number(Field(doc, "data.total_credits"));
  auto used = Number(Field(doc, "data.total_usage"));
  if (credits && used) return Amount(*credits - *used, Field(doc, "data.currency"));
  for (auto path : {"total_available", "available_balance", "balance", "remaining", "credit_balance",
                    "data.available_balance", "data.availableBalance", "data.balance", "data.totalBalance", "data.remaining",
                    "data.limit_remaining", "data.credit_balance", "data.quota", "quota"}) {
    if (auto amount = Number(Field(doc, path))) {
      auto* currency = Field(doc, "data.currency");
      return Amount(*amount, currency ? currency : Field(doc, "currency"));
    }
  }
  return {};
}

void ReadQuota(const Json& doc, ProviderResponse& result) {
  auto percent_left = [&](const char* path, double scale = 100.0) -> std::optional<double> {
    auto used = Number(Field(doc, path));
    if (!used || *used < 0 || *used > scale) return {};
    return 100.0 * (scale - *used) / scale;
  };
  auto counted = [&](const char* path) -> std::optional<double> {
    const auto* detail = Field(doc, path);
    if (!detail) return {};
    auto limit = Number(Field(*detail, "limit"));
    auto left = Number(Field(*detail, "remaining"));
    if (!limit || *limit <= 0 || !left || *left < 0 || *left > *limit) return {};
    return (*left / *limit) * 100;
  };
  // Kimi Code reports counters on older plans and usage fractions on newer plans.
  result.five_hour_remaining = counted("limits.0.detail");
  result.weekly_remaining = counted("usage");
  if (!result.five_hour_remaining) result.five_hour_remaining = percent_left("usages.limit_5h.used_ratio", 1);
  if (!result.weekly_remaining) result.weekly_remaining = percent_left("usages.limit_7d.used_ratio", 1);
  result.monthly_remaining = percent_left("usages.limit_month_total.used_ratio", 1);
  result.monthly_code_remaining = percent_left("usages.limit_month_code.used_ratio", 1);
  if (result.HasQuota()) return;

  // OpenCode Go reports used percentages.
  result.five_hour_remaining = percent_left("usage.rolling.percent");
  result.weekly_remaining = percent_left("usage.weekly.percent");
  result.monthly_remaining = percent_left("usage.monthly.percent");
  if (result.HasQuota()) return;

  if (auto limits = Field(doc, "data.limits"); limits && limits->is_array()) {
    for (const auto& limit : *limits) {
      auto type = Field(limit, "type");
      auto used = Number(Field(limit, "percentage"));
      if (!type || *type != "TOKENS_LIMIT" || !used || *used < 0 || *used > 100) continue;
      const auto unit = Number(Field(limit, "unit"));
      if (unit == 3) result.five_hour_remaining = 100 - *used;
      if (unit == 6) result.weekly_remaining = 100 - *used;
    }
  }
  if (auto items = Field(doc, "model_remains"); items && items->is_array()) {
    for (const auto& item : *items) {
      auto name = Field(item, "model_name");
      if (!name || *name != "general") continue;
      auto hours = Number(Field(item, "current_interval_remaining_percent"));
      if (hours && *hours >= 0 && *hours <= 100) result.five_hour_remaining = hours;
      auto status = Number(Field(item, "current_weekly_status"));
      auto week = Number(Field(item, "current_weekly_remaining_percent"));
      if ((status == 1 || status == 2) && week && *week >= 0 && *week <= 100) result.weekly_remaining = week;
    }
  }
}

void ReadEfforts(const Json& item, const std::string& id, const std::string& secret, ModelEfforts& efforts) {
  std::vector<std::string> levels;
  const auto add = [&](const std::string& value) {
    if (levels.size() < 32 && ValidEffort(value) && !(secret.size() >= 6 && value.contains(secret)) &&
        std::ranges::find(levels, value) == levels.end()) levels.push_back(value);
  };
  // An endpoint that merely advertises "reasoning" has not specified its valid levels.
  for (const auto path : {"supported_reasoning_efforts", "reasoning_efforts", "reasoning_effort",
                          "reasoning_effort.enum", "reasoning.efforts", "capabilities.reasoning_efforts",
                          "capabilities.reasoning_effort.enum", "thinking_levels", "supported_thinking_levels"}) {
    const auto* list = Field(item, path);
    if (!list || !list->is_array()) continue;
    for (const auto& option : *list) {
      auto* value = option.is_string() ? &option : Field(option, "reasoning_effort");
      if (!value) value = Field(option, "value");
      if (!value) value = Field(option, "effort");
      if (value && value->is_string()) add(value->get_ref<const std::string&>());
    }
    if (!levels.empty()) break;
  }
  if (auto* caps = Field(item, "capabilities.effort"); levels.empty() && caps && caps->is_object()) {
    for (const auto& [level, value] : caps->items()) {
      if (level == "supported") continue;
      auto* supported = value.is_boolean() ? &value : Field(value, "supported");
      if (supported && *supported == true) add(level);
    }
    if (auto* flag = Field(*caps, "supported"); levels.empty() && flag && *flag == false) {
      efforts[id] = {};
      return;
    }
  }
  if (!levels.empty()) efforts[id] = std::move(levels);
}

std::vector<std::string> ModelNames(const Json& doc, const std::string& secret, ModelEfforts& efforts) {
  const Json* items = &doc;
  if (!doc.is_array()) {
    items = Field(doc, "data");
    if (!items || !items->is_array()) items = Field(doc, "models");
  }
  if (!items || !items->is_array()) return {};
  std::set<std::string> output;
  for (const auto& item : *items) {
    auto* value = item.is_string() ? &item : Field(item, "id");
    if (!value) value = Field(item, "name");
    if (!value || !value->is_string()) continue;
    auto id = value->get<std::string>();
    if (id.starts_with("models/")) id.erase(0, 7);
    if (id.empty() || id.size() > 512 || id.find_first_of(",\n\r\t") != id.npos || id.find('\0') != id.npos ||
        (secret.size() >= 6 && id.contains(secret))) continue;
    ReadEfforts(item, id, secret, efforts);
    output.insert(std::move(id));
  }
  return {output.begin(), output.end()};
}
} // namespace

bool ValidEffort(const std::string& value) {
  return !value.empty() && value.size() <= 48 &&
         value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

std::vector<std::string> ProviderInfo::EffortLevels(const std::string& model, const std::string& active) const {
  auto it = efforts.find(model);
  auto levels = it == efforts.end() ? std::vector<std::string>{"none", "low", "medium", "high"} : it->second;
  auto add = [&](const std::string& value) {
    if (ValidEffort(value) && std::ranges::find(levels, value) == levels.end()) levels.push_back(value);
  };
  if (auto custom = custom_efforts.find(model); custom != custom_efforts.end())
    for (const auto& level : custom->second) add(level);
  add(active);
  return levels;
}

bool ProviderInfo::EffortEnabled(const std::string& model, const std::string& level) const {
  auto it = disabled_efforts.find(model);
  return level.empty() || it == disabled_efforts.end() || std::ranges::find(it->second, level) == it->second.end();
}

std::string ProviderInfo::Encode() const {
  return Json{{"name", name}, {"models", models_url}, {"balance", balance_url},
              {"field", balance_field}, {"post", post}, {"id", id}, {"efforts", efforts},
              {"custom_efforts", custom_efforts}, {"disabled_efforts", disabled_efforts}}.dump();
}

ProviderInfo ProviderInfo::Decode(const std::string& value) {
  if (value.empty()) return {};
  try {
    auto doc = Json::parse(value);
    return {doc.value("name", ""), doc.value("models", ""), doc.value("balance", ""),
            doc.value("field", ""), doc.value("post", false), doc.value("id", ""), doc.value("efforts", ModelEfforts{}),
            doc.value("custom_efforts", ModelEfforts{}), doc.value("disabled_efforts", ModelEfforts{})};
  } catch (const Json::exception&) {
    return {};
  }
}

// Only documented paths on the same official host share a credential.
// In particular, separate tenants behind a proxy can have the same origin.
std::string ProviderKeyScope(const std::string& base) {
  if (base == "https://api.deepseek.com/v1" || base == "https://api.deepseek.com/anthropic" ||
      base == "https://api.deepseek.com/anthropic/v1") return "https://api.deepseek.com";
  return base;
}

std::string ProviderBase(std::string url, std::string_view protocol) {
  while (url.ends_with('/')) url.pop_back();
  for (std::string_view suffix : {"/chat/completions", "/responses", "/messages", "/interactions", "/models"}) {
    if (url.ends_with(suffix)) {
      url.resize(url.size() - suffix.size());
      break;
    }
  }
  if (ProviderKeyScope(url) == "https://api.deepseek.com") {
    if (protocol == "messages") return "https://api.deepseek.com/anthropic/v1";
    if (protocol == "chat-completions" || protocol == "responses") return "https://api.deepseek.com";
  }
  return url;
}

std::vector<std::string> ProviderUrls(const ProviderQuery& query) {
  const auto base = ProviderBase(query.base_url, query.protocol);
  const auto origin = CheckedOrigin(base);
  if (origin.empty()) return {};
  const auto& custom = query.balance ? query.info.balance_url : query.info.models_url;
  if (!custom.empty()) {
    const auto url = custom.starts_with('/') ? origin + custom : custom;
    if (CheckedOrigin(url) != origin) return {};
    return {url};
  }
  std::vector<std::string> urls;
  const auto add = [&](std::string url) {
    if (std::ranges::find(urls, url) == urls.end()) urls.push_back(std::move(url));
  };
  if (!query.balance) {
    if (ProviderKeyScope(base) == "https://api.deepseek.com") add(origin + "/models");
    add(base + "/models");
    if (!base.ends_with("/v1")) add(base + "/v1/models");
    add(origin + "/v1/models");
    add(origin + "/models");
  } else {
    if (origin == "https://openrouter.ai") {
      add(origin + "/api/v1/credits");
      add(origin + "/api/v1/key");
    }
    if (base == "https://api.kimi.com/coding/v1" || base == "https://api.kimi.ai/coding/v1")
      add(base + "/usages");
    if (base == "https://opencode.ai/zen/go/v1") add(origin + "/inference/go/v1/usage");
    if (origin == "https://api.siliconflow.cn" || origin == "https://api.siliconflow.com") add(origin + "/v1/user/info");
    if (origin == "https://api.stepfun.com") add(origin + "/v1/accounts");
    if (origin == "https://api.xiaomimimo.com") add(origin + "/v1/platform/balance");
    if (origin == "https://api.moonshot.cn" || origin == "https://api.moonshot.ai") add(origin + "/v1/users/me/balance");
    if (origin == "https://open.bigmodel.cn" || origin == "https://api.z.ai") {
      if (base.contains("/coding/") || base.contains("/anthropic")) add(origin + "/api/monitor/usage/quota/limit");
      add(origin + "/api/biz/account/query-customer-account-report");
    }
    if (origin == "https://api.minimax.cn" || origin == "https://api.minimaxi.com" || origin == "https://api.minimax.io")
      add(origin + "/v1/api/openplatform/coding_plan/remains");
    if (origin == "https://api.deepseek.com") add(origin + "/user/balance");
    add(base + "/users/me/balance");
    add(base + "/user/balance");
    add(origin + "/user/balance");
    add(base + "/balance");
    add(base + "/credits");
    add(origin + "/dashboard/billing/credit_grants");
  }
  return urls;
}

huxerui::Task<ProviderResponse> InspectProvider(ProviderQuery query, std::string key) {
  using namespace huxerui;
  ProviderResponse result;
  if (key.empty() || key.find_first_of("\r\n") != key.npos) co_return result;
  const auto urls = ProviderUrls(query);
  if (urls.empty()) co_return result;
  try {
    HttpClient client;
    for (const auto& url : urls) {
      HttpRequest request{.url = url, .timeout = std::chrono::seconds(8), .max_response_bytes = 4 * 1024 * 1024,
                          .redirect_policy = HttpRedirectPolicy::Manual};
      request.headers.push_back({"Accept", "application/json"});
      const auto origin = CheckedOrigin(url);
      if (query.balance && (origin == "https://open.bigmodel.cn" || origin == "https://api.z.ai") &&
          (url == origin + "/api/monitor/usage/quota/limit" || url == origin + "/api/biz/account/query-customer-account-report")) {
        request.headers.push_back({"Authorization", key});
      } else if (query.balance && query.info.balance_url.empty() && query.protocol == "messages" &&
                 (origin == "https://api.minimax.cn" || origin == "https://api.minimaxi.com" ||
                  origin == "https://api.minimax.io" || origin == "https://api.stepfun.com" ||
                  origin == "https://api.xiaomimimo.com" || origin == "https://api.deepseek.com" ||
                  origin == "https://api.moonshot.cn")) {
        request.headers.push_back({"Authorization", "Bearer " + key});
      } else if (!query.balance && query.info.models_url.empty() && origin == "https://api.deepseek.com" &&
                 (url == origin + "/models" || url == origin + "/v1/models")) {
        request.headers.push_back({"Authorization", "Bearer " + key});
      } else if (query.protocol == "messages") {
        request.headers.push_back({"x-api-key", key});
        request.headers.push_back({"anthropic-version", "2023-06-01"});
      } else if (query.protocol == "interactions" || query.protocol == "generate-content") {
        request.headers.push_back({"x-goog-api-key", key});
      } else request.headers.push_back({"Authorization", "Bearer " + key});
      if (query.balance && query.info.post && !query.info.balance_url.empty()) {
        request.method = HttpMethod::Post;
        request.headers.push_back({"Content-Type", "application/json"});
        request.body = HttpBody(std::string("{}"));
      }
      auto sent = co_await client.SendAsync(std::move(request));
      if (!sent.Succeeded()) break;
      auto response = std::move(sent).Value();
      result.status = response.StatusCode();
      if (result.status == 404 || result.status == 405) continue;
      // Credits may require admin access. A regular key can still expose its own limit.
      if (result.status == 403 && query.balance && query.info.balance_url.empty() &&
          url == "https://openrouter.ai/api/v1/credits") continue;
      if (result.status != 200) break;
      auto body = co_await response.ReadStringAsync();
      if (!body.Succeeded()) break;
      auto doc = Json::parse(body.Value(), nullptr, false);
      if (doc.is_discarded()) continue;
      if (query.balance) {
        result.balance = Balance(doc, query.info.balance_field);
        if (query.info.balance_field.empty()) ReadQuota(doc, result);
        if (result.HasQuota()) break;
      } else result.models = ModelNames(doc, key, result.efforts);
      if (!result.balance.empty() || !result.models.empty()) break;
    }
  } catch (const std::exception&) {
    // Never expose a provider response, request headers or a transport exception to the UI.
  }
  co_return result;
}

} // namespace ariamist
