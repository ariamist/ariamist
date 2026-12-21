#include "mcp/wire.h"
#include "mcp/record.h"
#if ARIAMIST_DESKTOP
#include <huxerui/desktopupdater.h>
#endif

#include <nlohmann/json.hpp>
#include <limits>
#include <set>

namespace ariamist::mcp {
namespace {
using Value = nlohmann::json;

Value ToWire(const Json& json, unsigned depth = 0) {
  if (depth > 64) throw std::invalid_argument("depth");
  return std::visit([depth](const auto& v) -> Value {
    using T = std::decay_t<decltype(v)>;
    if constexpr (std::is_same_v<T, Json::Object>) {
      Value output = Value::object();
      for (const auto& [k, x] : v) output[k] = ToWire(x, depth + 1);
      return output;
    } else if constexpr (std::is_same_v<T, Json::Array>) {
      Value output = Value::array();
      for (const auto& x : v) output.push_back(ToWire(x, depth + 1));
      return output;
    } else return v;
  }, json.value);
}

Json FromWire(const Value& json) {
  if (json.is_object()) {
    Json::Object output;
    for (const auto& [k, v] : json.items()) output.emplace(k, FromWire(v));
    return Json{std::move(output)};
  }
  if (json.is_array()) {
    Json::Array output;
    for (const auto& item : json) output.push_back(FromWire(item));
    return Json{std::move(output)};
  }
  if (json.is_string()) return Json{json.get<std::string>()};
  if (json.is_boolean()) return Json{json.get<bool>()};
  if (json.is_number_unsigned() && json.get<std::uint64_t>() > std::numeric_limits<std::int64_t>::max())
    throw std::invalid_argument("integer");
  if (json.is_number_integer()) return Json{json.get<std::int64_t>()};
  if (json.is_number_float()) return Json{json.get<double>()};
  return Json{};
}

bool SafeName(std::string_view name) {
  return !name.empty() && name.size() <= 128 && name.find_first_not_of(
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string_view::npos;
}
} // namespace

kit::AgentResult<Request> Encode(const kit::McpToolRequest& input) {
  using Output = kit::AgentResult<Request>;
  try {
    auto value = ToWire(input.message);
    Request request{.id = value.at("id").get<std::string>(), .method = value.at("method").get<std::string>()};
    const auto& params = value.at("params");
    const auto& meta = params.at("_meta");
    const auto& protocol = meta.at("io.modelcontextprotocol/protocolVersion").get_ref<const std::string&>();
    if (value.at("jsonrpc") != "2.0" || request.id.empty() || request.id.size() > 256 ||
        protocol != kit::McpToolProtocolVersion ||
        !meta.at("io.modelcontextprotocol/clientInfo").is_object() ||
        !meta.at("io.modelcontextprotocol/clientCapabilities").is_object())
      throw std::invalid_argument("metadata");
    if (request.method == "tools/call") {
      request.name = params.at("name").get<std::string>();
      if (!input.tool || input.tool->name != request.name || !SafeName(request.name) || !params.at("arguments").is_object())
        throw std::invalid_argument("tool");
      // Never mirror server-selected argument values into HTTP headers without an explicit host binding.
      const auto schema = ToWire(input.tool->input_schema.document);
      if (schema.contains("properties"))
        for (const auto& field : schema.at("properties"))
          if (field.contains("x-mcp-header"))
            return Output::Failure({Code::Unsupported, "MCP parameter headers are disabled."});
    } else if (request.method != "tools/list" || input.tool) throw std::invalid_argument("method");
    request.body = value.dump();
    request.cancellation = Value{{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"},
        {"params", {{"requestId", request.id}, {"_meta", meta}}}}.dump() + "\n";
    if (request.body.size() > max_bytes)
      return Output::Failure({Code::BudgetExceeded, "MCP request is too large."});
    return Output::Success(std::move(request));
  } catch (const std::exception&) {
    return Output::Failure({Code::InvalidArgument, "Invalid MCP request."});
  }
}

std::optional<Result> Decoder::Frame(std::string_view text) {
  try {
    std::vector<std::set<std::string>> keys;
    auto value = Value::parse(text, [&](int depth, Value::parse_event_t event, Value& item) {
      using enum Value::parse_event_t;
      if (depth > 64) throw std::invalid_argument("depth");
      if (event == object_start) keys.emplace_back();
      if (event == object_end) keys.pop_back();
      if (event == key && !keys.back().insert(item.get<std::string>()).second) throw std::invalid_argument("key");
      return true;
    });
    if (value.at("jsonrpc") != "2.0") throw std::invalid_argument("version");
    if (!value.contains("id")) {
      const auto method = value.at("method").get<std::string>();
      if (!method.starts_with("notifications/") || value.contains("result") || value.contains("error") ||
          ++notifications > 256) throw std::invalid_argument("notification");
      changed |= method == "notifications/tools/list_changed";
      return {};
    }
    if (value.at("id").get_ref<const std::string&>() != id || value.contains("method") ||
        value.contains("result") == value.contains("error"))
      throw std::invalid_argument("response");
    return Result::Success({FromWire(value), changed});
  } catch (const std::exception&) {
    return Result::Failure({Code::ProtocolError, "Invalid MCP response."});
  }
}
} // namespace ariamist::mcp

namespace ariamist::mcp {
namespace {
// Match the JSON Schema vocabulary supported by the AgentKit tool validator.
// Reject unsupported constraints before exposing a descriptor to the model.
bool Schema(const Value& node, unsigned depth = 0) {
  if (depth > 16) return false;
  if (node.is_boolean()) return depth != 0;
  if (!node.is_object() || (!depth && node.value("type", "") != "object")) return false;
  static const std::set<std::string> types{"object","array","string","boolean","integer","number","null"};
  for (const auto& [key, item] : node.items()) {
    if (key == "type") {
      if (!item.is_string() || !types.contains(item.get<std::string>())) return false;
    } else if (key == "properties") {
      if (!item.is_object()) return false;
      for (const auto& prop : item) if (!Schema(prop, depth + 1)) return false;
    } else if (key == "items" || key == "additionalProperties") {
      if (!Schema(item, depth + 1)) return false;
    } else if (key == "required") {
      if (!item.is_array()) return false;
      for (const auto& name : item) if (!name.is_string()) return false;
    } else if (key == "minimum" || key == "maximum") {
      if (!item.is_number()) return false;
    } else if (key == "minItems" || key == "maxItems" || key == "minLength" || key == "maxLength") {
      if (!item.is_number_integer() || item < 0) return false;
    } else if (key == "enum") {
      if (!item.is_array() || item.empty()) return false;
    } else if (key != "const" && key != "title" && key != "default" && key != "description" && key != "$schema") {
      return false;
    }
  }
  return true;
}
} // namespace

bool Bindable(const kit::McpToolDescription& tool) {
  try {
    return SafeName(tool.name) && tool.description.size() <= 4096 && Schema(ToWire(tool.input_schema.document)) &&
           (!tool.output_schema || Schema(ToWire(tool.output_schema->document)));
  } catch (const std::exception&) { return false; }
}

std::string Fingerprint(const kit::McpToolDescription& tool) {
#if ARIAMIST_DESKTOP
  const auto json = ToWire(tool.metadata).dump();
  return huxerui::desktopupdater::ComputeSha256Hex(std::as_bytes(std::span(json)));
#else
  // Compare the descriptor in memory. No server metadata is persisted on these targets.
  return ToWire(tool.metadata).dump();
#endif
}

std::string Preview(const Json& arguments) {
  return ToWire(arguments).dump(-1, ' ', true);
}

std::string Record::Serialize() const {
  Value known = Value::object();
#if ARIAMIST_DESKTOP
  for (const auto& [name, version] : versions)
    known[name] = {{"digest", version.digest}, {"revision", version.number}};
#endif
  return Value{{"session", server.scope.session.value}, {"model", server.scope.model.id.value},
      {"revision", server.scope.model.version}, {"address", server.address}, {"arguments", server.arguments},
      {"tools", server.tools}, {"enabled", server.enabled}, {"authenticated", authenticated},
      {"serial", serial}, {"known", std::move(known)}}.dump();
}

std::optional<Record> Record::Parse(std::string id, std::string_view text) {
  try {
    if (!id.starts_with("mcp-") || !SafeName(id) || text.empty() || text.size() > max_bytes) return {};
    auto value = Value::parse(text, [](int depth, Value::parse_event_t, Value&) {
      if (depth > 8) throw std::invalid_argument("depth");
      return true;
    });
    Record entry;
    auto& s = entry.server;
    s.id = std::move(id);
    value.at("session").get_to(s.scope.session.value);
    value.at("model").get_to(s.scope.model.id.value);
    value.at("revision").get_to(s.scope.model.version);
    value.at("address").get_to(s.address);
    value.at("arguments").get_to(s.arguments);
    value.at("tools").get_to(s.tools);
    value.at("enabled").get_to(s.enabled);
    value.at("authenticated").get_to(entry.authenticated);
    value.at("serial").get_to(entry.serial);
    if (s.scope.session.value.empty() || !s.scope.model.id.value.starts_with("user-") || !s.scope.model.version ||
        s.tools.empty() || s.tools.size() > 4096 || entry.serial > (1ULL << 60)) return {};
    for (const auto& name : s.tools) if (!SafeName(name)) return {};
    for (const auto& [name, version] : value.at("known").items()) {
      auto digest = version.at("digest").get<std::string>();
      auto revision = version.at("revision").get<kit::Revision>();
      if (!s.tools.contains(name) || !revision || revision > entry.serial || digest.size() > 64) return {};
      entry.versions.emplace(name, Version{std::move(digest), revision});
    }
    return entry;
  } catch (const std::exception&) { return {}; }
}
} // namespace ariamist::mcp
