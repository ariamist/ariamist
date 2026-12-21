#include "mcp/wire.h"
#include "mcp/record.h"

#include <set>
#include <utility>

namespace ariamist {
namespace {
using namespace mcp;
using Response = kit::AgentResult<Json>;

struct Session {
  std::shared_ptr<Channel> channel;
  std::function<bool()> permitted;
  std::set<std::string> calls;
  std::stop_source shutdown;
  bool ready = false;
  bool busy = false;
  bool changed = false;
};

kit::Async<Json> Exchange(std::shared_ptr<Session> session, kit::McpToolRequest input) {
  if (input.stop.stop_requested() || session->shutdown.stop_requested())
    co_return Response::Failure({Code::AlreadyClosed, "MCP exchange cancelled."});
  if (session->permitted && !session->permitted())
    co_return Response::Failure({Code::PermissionDenied, "MCP access revoked."});
  if (session->busy) co_return Response::Failure({Code::Busy, "MCP exchange in progress."});
  auto encoded = Encode(input);
  if (!encoded.Succeeded()) co_return Response::Failure(encoded.Error());
  const bool call = encoded.Value().method == "tools/call";
  if (call && (!session->ready || session->changed || !session->calls.insert(encoded.Value().id).second))
    co_return Response::Failure({Code::Conflict, "MCP discovery required or call already issued."});
  session->busy = true;
  session->ready = false;
  struct Reset {
    Session& state;
    ~Reset() { state.busy = false; }
  } reset{*session};
  std::stop_source stop;
  auto cancel = [&] { stop.request_stop(); };
  std::stop_callback closing(session->shutdown.get_token(), cancel);
  std::stop_callback cancelled(input.stop, cancel);
  auto reply = co_await session->channel->Send(std::move(encoded).Value(), stop.get_token());
  if (!reply.Succeeded() || stop.stop_requested()) {
    if (call) co_return Response::Failure({Code::ResultUnknown, "Verify the MCP call before continuing."});
    if (stop.stop_requested()) co_return Response::Failure({Code::AlreadyClosed, "MCP exchange cancelled."});
    co_return Response::Failure(reply.Error());
  }
  auto& value = reply.Value().message;
  const auto& message = std::get<Json::Object>(value.value);
  session->changed |= reply.Value().changed;
  if (message.contains("result")) {
    auto result = std::get_if<Json::Object>(&message.at("result").value);
    const auto* type = result && result->contains("resultType")
        ? std::get_if<std::string>(&result->at("resultType").value) : nullptr;
    const auto field = call ? "content" : "tools";
    const bool complete = type && *type == "complete" && result->contains(field) &&
                          std::holds_alternative<Json::Array>(result->at(field).value);
    if (!complete && !(type && *type == "input_required" && call))
      co_return Response::Failure({call ? Code::ResultUnknown : Code::ProtocolError, "Invalid MCP result."});
    session->ready = !session->changed && (call || !result->contains("nextCursor"));
  }
  co_return Response::Success(std::move(value));
}

huxerui::Task<void> Close(std::shared_ptr<Session> session) {
  session->shutdown.request_stop();
  co_await session->channel->Close();
}

bool ValidUrl(std::string_view address) {
  if (address.empty() || address.size() > 4096 || address.find_first_of("@?#\\") != std::string_view::npos) return false;
  for (unsigned char c : address) if (c <= 32 || c >= 127) return false;
  const bool secure = address.starts_with("https://");
  if (!secure && !address.starts_with("http://")) return false;
  address.remove_prefix(secure ? 8 : 7);
  const auto authority = address.substr(0, address.find('/'));
  if (authority.empty() || authority.front() == ':') return false;
  if (secure) return true;
  auto port = authority.find(':');
  auto host = authority.substr(0, port);
  if (host != "127.0.0.1" && host != "localhost") return false;
  return port == std::string_view::npos || (port + 1 < authority.size() &&
         authority.find_first_not_of("0123456789", port + 1) == std::string_view::npos);
}
} // namespace

kit::AgentResult<McpConnection> OpenMcp(McpEndpoint endpoint, std::function<bool()> can_spawn) {
  using Output = kit::AgentResult<McpConnection>;
  auto session = std::make_shared<Session>();
  if (endpoint.timeout.count() < 1 || endpoint.timeout > std::chrono::minutes(5))
    return Output::Failure({Code::InvalidArgument, "Invalid MCP timeout."});
  if (endpoint.kind == McpEndpoint::Kind::Stdio) {
#if ARIAMIST_LINUX_WORKSPACE
    if (!can_spawn || !can_spawn()) return Output::Failure({Code::Unsupported, "MCP stdio is disabled."});
    if (!endpoint.bearer.empty() || !endpoint.address.starts_with('/') || endpoint.address.size() > 4096 ||
        endpoint.address.contains('\0') || endpoint.arguments.size() > 64)
      return Output::Failure({Code::InvalidArgument, "Invalid MCP program."});
    for (const auto& arg : endpoint.arguments)
      if (arg.size() > 4096 || arg.contains('\0')) return Output::Failure({Code::InvalidArgument, "Invalid MCP argument."});
    session->permitted = std::move(can_spawn);
    session->channel = Stdio(std::move(endpoint));
#else
    return Output::Failure({Code::Unsupported, "MCP stdio is unavailable."});
#endif
  } else {
    if (!ValidUrl(endpoint.address) || !endpoint.arguments.empty() || endpoint.bearer.size() > 8192 ||
        endpoint.bearer.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~+/=")
            != std::string::npos)
      return Output::Failure({Code::InvalidArgument, "Invalid MCP endpoint or token."});
    session->channel = Http(std::move(endpoint));
  }
  return Output::Success({
      [session](kit::McpToolRequest input) { return Exchange(session, std::move(input)); },
      [session] { return Close(session); },
      [session] { return std::exchange(session->changed, false); },
  });
}

kit::Async<std::vector<std::string>> ProbeMcpAsync(McpEndpoint endpoint, std::function<bool()> can_spawn, std::stop_token stop) {
  using Output = kit::AgentResult<std::vector<std::string>>;
  auto connection = OpenMcp(std::move(endpoint), std::move(can_spawn));
  if (!connection.Succeeded()) co_return Output::Failure(connection.Error());
  auto runtime = kit::AgentRuntime::Create({
      .tasks = huxerui::UseApplicationTaskScope(),
      .principal = [] { return kit::AgentResult<kit::PrincipalId>::Success({"mcp-probe"}); },
      .access = [](kit::PolicyRequest) -> kit::Async<kit::PolicyDecision> {
        co_return kit::AgentResult<kit::PolicyDecision>::Success({kit::AccessDecision::Deny, "Discovery only."});
      },
  });
  if (!runtime.Succeeded()) co_return Output::Failure(runtime.Error());
  auto names = std::make_shared<std::vector<std::string>>();
  auto catalog = kit::McpToolCatalog::Register(runtime.Value(), {
      .catalog = {"mcp-probe"}, .client_name = "Ariamist", .client_version = ARIAMIST_VERSION,
      .exchange = connection.Value().exchange,
      .bind = [names](const kit::McpToolDescription& tool) {
        if (Bindable(tool)) names->push_back(tool.name);
        return kit::AgentResult<std::optional<kit::McpToolBinding>>::Success({});
      },
  });
  if (!catalog.Succeeded()) {
    co_await connection.Value().close();
    co_await runtime.Value()->CloseAsync();
    co_return Output::Failure(catalog.Error());
  }
  auto result = co_await catalog.Value()->RefreshAsync(stop);
  co_await connection.Value().close();
  auto closed = co_await runtime.Value()->CloseAsync();
  if (!result.Succeeded()) co_return Output::Failure(result.Error());
  if (!closed.Succeeded()) co_return Output::Failure(closed.Error());
  co_return Output::Success(std::move(*names));
}
} // namespace ariamist
