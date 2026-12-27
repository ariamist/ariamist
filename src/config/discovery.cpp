#include "config/discovery.h"

#include <huxerui/http.h>
#include <huxerui/data.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <optional>
#include <set>

namespace ariamist {
namespace {
using Json = nlohmann::json;

std::string Origin(const std::string& url) {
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
  double number = 0;
  const auto last = text.data() + text.size();
  const auto result = std::from_chars(text.data(), last, number);
  if (result.ec != std::errc{} || result.ptr != last || !std::isfinite(number)) return {};
  return number;
}

std::string Amount(double value, const Json* currency) {
  auto amount = std::format("{:.12g}", value);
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
      if (auto amount = Number(Field(bucket, "total_balance"))) {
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
                    "data.available_balance", "data.balance", "data.totalBalance", "data.remaining",
                    "data.limit_remaining", "data.credit_balance", "data.quota", "quota"}) {
    if (auto amount = Number(Field(doc, path))) {
      auto* currency = Field(doc, "data.currency");
      return Amount(*amount, currency ? currency : Field(doc, "currency"));
    }
  }
  return {};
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

std::string ProviderInfo::Encode() const {
  return Json{{"name", name}, {"models", models_url}, {"balance", balance_url},
              {"field", balance_field}, {"post", post}, {"id", id}, {"efforts", efforts}}.dump();
}

ProviderInfo ProviderInfo::Decode(const std::string& value) {
  if (value.empty()) return {};
  try {
    auto doc = Json::parse(value);
    return {doc.value("name", ""), doc.value("models", ""), doc.value("balance", ""),
            doc.value("field", ""), doc.value("post", false), doc.value("id", ""), doc.value("efforts", ModelEfforts{})};
  } catch (const Json::exception&) {
    return {};
  }
}

std::string ProviderBase(std::string url) {
  while (url.ends_with('/')) url.pop_back();
  for (std::string_view suffix : {"/chat/completions", "/responses", "/messages", "/interactions", "/models"}) {
    if (url.ends_with(suffix)) {
      url.resize(url.size() - suffix.size());
      break;
    }
  }
  return url;
}

std::vector<std::string> ProviderUrls(const ProviderQuery& query) {
  const auto base = ProviderBase(query.base_url);
  const auto origin = Origin(base);
  if (origin.empty()) return {};
  const auto& custom = query.balance ? query.info.balance_url : query.info.models_url;
  if (!custom.empty()) {
    const auto url = custom.starts_with('/') ? origin + custom : custom;
    if (Origin(url) != origin) return {};
    return {url};
  }
  std::vector<std::string> urls;
  const auto add = [&](std::string url) {
    if (std::ranges::find(urls, url) == urls.end()) urls.push_back(std::move(url));
  };
  if (!query.balance) {
    add(base + "/models");
    if (!base.ends_with("/v1")) add(base + "/v1/models");
    add(origin + "/v1/models");
    add(origin + "/models");
  } else {
    if (origin == "https://openrouter.ai") add(origin + "/api/v1/credits");
    if (origin == "https://api.siliconflow.cn") add(origin + "/v1/user/info");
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
      if (query.protocol == "messages") {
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
      if (result.status != 200) break;
      auto body = co_await response.ReadStringAsync();
      if (!body.Succeeded()) break;
      auto doc = Json::parse(body.Value(), nullptr, false);
      if (doc.is_discarded()) continue;
      if (query.balance) result.balance = Balance(doc, query.info.balance_field);
      else result.models = ModelNames(doc, key, result.efforts);
      if (!result.balance.empty() || !result.models.empty()) break;
    }
  } catch (const std::exception&) {
    // Never expose a provider response, request headers or a transport exception to the UI.
  }
  co_return result;
}

} // namespace ariamist
