#pragma once

#include "mcp/catalog.h"

namespace ariamist::mcp {
struct Version {
  std::string digest;
  huxerui::agentkit::Revision number = 0;
  bool operator==(const Version&) const = default;
};
struct Record {
  McpServer server;
  bool authenticated = false;
  huxerui::agentkit::Revision serial = 0;
  std::map<std::string, Version> versions;
  std::string Serialize() const;
  static std::optional<Record> Parse(std::string id, std::string_view text);
};
bool Bindable(const huxerui::agentkit::McpToolDescription& tool);
std::string Fingerprint(const huxerui::agentkit::McpToolDescription& tool);
std::string Preview(const huxerui::agentkit::JsonValue& arguments);
} // namespace ariamist::mcp
