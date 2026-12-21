#pragma once

#include "mcp/connection.h"

namespace ariamist::mcp {
namespace kit = huxerui::agentkit;
using Json = kit::JsonValue;
using Code = kit::ErrorCode;

constexpr std::size_t max_bytes = 1024 * 1024;
struct Request {
  std::string id;
  std::string method;
  std::string name;
  std::string body;
  std::string cancellation;
};
struct Reply {
  Json message;
  bool changed = false;
};
using Result = kit::AgentResult<Reply>;
kit::AgentResult<Request> Encode(const kit::McpToolRequest& input);

/// Consume one JSON-RPC frame at a time. Empty means a notification was consumed.
struct Decoder {
  std::string id;
  bool changed = false;
  unsigned notifications = 0;
  std::optional<Result> Frame(std::string_view text);
};

class Channel {
public:
  virtual ~Channel() = default;
  virtual kit::Async<Reply> Send(Request request, std::stop_token stop) = 0;
  virtual huxerui::Task<void> Close() = 0;
};

std::shared_ptr<Channel> Http(McpEndpoint endpoint);
#if ARIAMIST_LINUX_WORKSPACE
std::shared_ptr<Channel> Stdio(McpEndpoint endpoint);
#endif
} // namespace ariamist::mcp
