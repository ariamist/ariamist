#pragma once

#include "mcp/connection.h"
#include "config/providers.h"
#include <set>

namespace ariamist {

struct McpScope {
  huxerui::agentkit::SessionId session;
  huxerui::agentkit::ModelProviderRef model;
  bool operator==(const McpScope&) const = default;
};

struct McpGrant {
  McpScope scope;
  McpEndpoint endpoint;
  std::set<std::string> tools;
};

struct McpServer {
  std::string id;
  McpScope scope;
  std::string address;
  std::vector<std::string> arguments;
  std::set<std::string> tools;
  std::set<std::string> published;
  bool enabled = true;
  bool temporary = false;
  bool online = false;
};

enum class McpAction { Refresh, Disable, Enable, Forget };

struct McpHost {
  Credentials credentials;
  std::function<bool()> can_spawn;
  std::function<bool(const huxerui::agentkit::ModelProviderRef&)> capable;
  std::function<huxerui::agentkit::Async<void>(std::string, std::string, bool)> save;
  std::function<void()> changed;
};

class McpDirectory : public std::enable_shared_from_this<McpDirectory> {
  struct Service;
  using Catalog = huxerui::agentkit::ToolCatalogId;
  using Model = huxerui::agentkit::ModelProviderRef;
  std::map<Catalog, std::shared_ptr<Service>> services_;
  std::shared_ptr<McpHost> host_;
public:
  explicit McpDirectory(McpHost host);
  huxerui::agentkit::AgentResult<void> Register(
      std::shared_ptr<huxerui::agentkit::AgentRuntime> runtime,
      const std::map<std::string, std::string>& settings);
  std::vector<Catalog> Ids() const;
  std::vector<McpServer> Servers(const huxerui::agentkit::SessionId& session) const;
  huxerui::agentkit::AccessPolicy Policy(huxerui::agentkit::AccessPolicy fallback);
  huxerui::agentkit::ToolResourceResolver Resources(huxerui::agentkit::ToolResourceResolver fallback);
  huxerui::Task<void> Restore();
  huxerui::agentkit::Async<void> Add(McpGrant grant);
  huxerui::agentkit::Async<void> Update(std::string id, McpAction action);
  huxerui::agentkit::Async<void> Revoke(std::optional<huxerui::agentkit::SessionId> session,
      std::optional<huxerui::agentkit::ModelId> model, bool forget);
  void Stop();
  huxerui::Task<void> Close();
};

} // namespace ariamist
