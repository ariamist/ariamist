#pragma once

#include <huxerui/agentkit/tool.h>

namespace ariamist::workspace {
using Json = huxerui::agentkit::JsonValue;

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

inline huxerui::agentkit::JsonSchema Fields(std::initializer_list<std::string> keys) {
  Json::Object properties;
  properties.emplace("folder", Json{Json::Object{{"type", Json{std::string("string")}},
      {"description", Json{std::string("Authorized folder alias. Required for multiple roots except search across all.")}}}});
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
