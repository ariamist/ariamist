#pragma once

#include <huxerui/agentkit/tool.h>

#if ARIAMIST_LINUX_WORKSPACE
#include "../../platform/linux/elevation.h"
#endif

namespace ariamist::workspace {
using Json = huxerui::agentkit::JsonValue;
inline constexpr std::size_t kTextLimit = 64 * 1024;

inline bool RequestsElevation(std::string_view command) {
#if ARIAMIST_LINUX_WORKSPACE
  return linux_host::ElevationFor(command) != linux_host::Elevation::None;
#else
  return false;
#endif
}

inline bool IncludeHidden(const Json& arguments) {
  auto fields = std::get_if<Json::Object>(&arguments.value);
  if (!fields) return false;
  const auto item = fields->find("include_hidden");
  if (item == fields->end()) return false;
  const auto flag = std::get_if<bool>(&item->second.value);
  return flag && *flag;
}

inline void AddHiddenOption(Json::Object& properties) {
  properties.emplace("include_hidden", Json{Json::Object{
      {"type", Json{std::string("boolean")}},
      {"description", Json{std::string("Set true for project dotfiles such as .gitignore, .env.example and .github/. "
                                       "Defaults to false. Private files such as .env and .git/ remain excluded.")}}}});
}

// Paths and approval previews must not contain invisible direction overrides or line separators.
bool Previewable(std::string_view text, bool multiline = false);
#if ARIAMIST_DESKTOP
bool ValidText(std::string_view text);
#ifdef _WIN32
bool WindowsName(std::string_view name);
#endif
#endif

inline std::string Field(const Json& json, std::string_view name) {
  const auto* object = std::get_if<Json::Object>(&json.value);
  if (!object) return {};
  auto item = object->find(name);
  if (item == object->end()) return {};
  const auto* value = std::get_if<std::string>(&item->second.value);
  return value ? *value : std::string{};
}

inline huxerui::agentkit::JsonSchema Fields(std::initializer_list<std::string> keys, bool hidden_option = false) {
  Json::Object properties;
  properties.emplace("folder", Json{Json::Object{{"type", Json{std::string("string")}},
      {"description", Json{std::string("Authorized folder alias. Required for multiple roots except search across all.")}}}});
  if (hidden_option) AddHiddenOption(properties);
  Json::Array required;
  for (const auto& key : keys) {
    properties.emplace(key, Json{Json::Object{{"type", Json{std::string("string")}}}});
    required.push_back(Json{key});
  }
  return {Json{Json::Object{
      {"type", Json{std::string("object")}},
      {"properties", Json{std::move(properties)}},
      {"required", Json{std::move(required)}},
      {"additionalProperties", Json{false}},
  }}};
}
} // namespace ariamist::workspace
