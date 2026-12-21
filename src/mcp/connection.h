#pragma once

#include <huxerui/agentkit/mcp.h>
#include <chrono>

namespace ariamist {

struct McpEndpoint {
  enum class Kind { Http, Stdio } kind = Kind::Http;
  std::string address;
  std::vector<std::string> arguments;
  std::string bearer;
  std::chrono::milliseconds timeout{10000};
};

/// An exchange requires fresh discovery after a disconnect or list change.
/// Create a separate instance per trusted server and authorization scope.
/// Use on the application thread. Closing retires all outstanding exchange handles.
struct McpConnection {
  huxerui::agentkit::McpToolExchange exchange;
  std::function<huxerui::Task<void>()> close;
  std::function<bool()> take_list_changed;
};

huxerui::agentkit::AgentResult<McpConnection> OpenMcp(
    McpEndpoint endpoint, std::function<bool()> can_spawn = {});

/// Isolated tool discovery with no executable bindings, conversation or persistent store.
huxerui::agentkit::Async<std::vector<std::string>> ProbeMcpAsync(
    McpEndpoint endpoint, std::function<bool()> can_spawn, std::stop_token stop);

} // namespace ariamist
