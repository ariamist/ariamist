#include <huxerui/agentkit/mcp.h>
#include <huxerui/task.h>
#include <cstdlib>
#include <iostream>

#if ARIAMIST_USE_MODULES
import ariamist.mcp;
#else
#include "mcp/connection.h"
#endif

namespace test {
namespace {
using namespace std::chrono_literals;
namespace kit = huxerui::agentkit;
using Json = kit::JsonValue;
using Code = kit::ErrorCode;
using ariamist::McpEndpoint;

void Check(bool ok, const char* diagnostic) {
  if (!ok) throw std::runtime_error(diagnostic);
}

kit::McpToolRequest MakeRequest(std::string method, std::string id, std::stop_token stop = {}) {
  Json::Object params{{"_meta", Json{Json::Object{
      {"io.modelcontextprotocol/protocolVersion", Json{std::string(kit::McpToolProtocolVersion)}},
      {"io.modelcontextprotocol/clientInfo", Json{Json::Object{{"name", Json{std::string("Ariamist")}},
                                                               {"version", Json{std::string(ARIAMIST_VERSION)}}}}},
      {"io.modelcontextprotocol/clientCapabilities", Json{Json::Object{}}},
  }}}};
  std::optional<kit::McpToolDescription> tool;
  if (method == "tools/call") {
    params.emplace("name", Json{std::string("sample")});
    params.emplace("arguments", Json{Json::Object{}});
    tool = kit::McpToolDescription{.name = "sample", .input_schema = {Json{Json::Object{}}}};
  }
  return {.message = Json{Json::Object{{"jsonrpc", Json{std::string("2.0")}}, {"id", Json{std::move(id)}},
              {"method", Json{std::move(method)}}, {"params", Json{std::move(params)}}}},
          .tool = std::move(tool), .stop = stop};
}

huxerui::Task<void> Cancel(std::stop_source stop) {
  co_await huxerui::Delay(350ms);
  stop.request_stop();
}

huxerui::Task<void> Scenario(McpEndpoint server, std::string scenario) {
  const bool local = server.kind == McpEndpoint::Kind::Stdio;
  if (local) server.arguments.push_back(scenario);
  else server.address += "/" + scenario;
  if (scenario == "timeout") server.timeout = 600ms;
  auto can_spawn = [] { return true; };
  if (scenario == "probe") {
    auto found = co_await ariamist::ProbeMcpAsync(server, can_spawn, {});
    if (!found.Succeeded()) std::cerr << "probe failed category " << static_cast<int>(found.Error().code) << '\n';
    Check(found.Succeeded() && found.Value().size() == 2, "MCP catalog discovery failed");
    co_return;
  }
  auto opened = ariamist::OpenMcp(server, can_spawn);
  Check(opened.Succeeded(), "MCP endpoint rejected");
  auto connection = std::move(opened).Value();
  auto early = co_await connection.exchange(MakeRequest("tools/call", "early"));
  Check(!early.Succeeded() && early.Error().code == Code::Conflict, "MCP call before discovery");
  std::stop_source stop;
  if (scenario == "cancel") huxerui::UseApplicationTaskScope().Launch(Cancel(stop));
  auto start = std::chrono::steady_clock::now();
  auto result = co_await connection.exchange(MakeRequest("tools/list", "first", stop.get_token()));
  if (scenario == "ok" || scenario == "drop") {
    Check(result.Succeeded(), "MCP tools/list failed");
    auto invoked = co_await connection.exchange(MakeRequest("tools/call", "once"));
    if (scenario == "drop")
      Check(!invoked.Succeeded() && invoked.Error().code == Code::ResultUnknown, "Uncertain MCP call not detected");
    else {
      Check(invoked.Succeeded(), "MCP tools/call failed");
      Check(connection.take_list_changed() && !connection.take_list_changed(), "Missing or repeated MCP notification");
    }
    auto stale = co_await connection.exchange(MakeRequest("tools/call", "stale"));
    Check(!stale.Succeeded() && stale.Error().code == Code::Conflict, "MCP call before refresh");
    auto refreshed = co_await connection.exchange(MakeRequest("tools/list", "again"));
    Check(refreshed.Succeeded(), "MCP reconnect failed");
    auto duplicate = co_await connection.exchange(MakeRequest("tools/call", "once"));
    Check(!duplicate.Succeeded() && duplicate.Error().code == Code::Conflict, "Replayed MCP call");
  } else {
    auto expected = scenario == "auth" ? Code::PermissionDenied : scenario == "timeout" ? Code::DeadlineExceeded :
        scenario == "cancel" ? Code::AlreadyClosed : scenario == "exit" || scenario == "redirect" ?
        Code::ProviderFailure : Code::ProtocolError;
    if (result.Succeeded() || result.Error().code != expected)
      throw std::runtime_error("Unexpected MCP category for " + scenario);
    Check(std::chrono::steady_clock::now() - start < 2s, "MCP cancellation too slow");
  }
  co_await connection.close();
  auto retired = co_await connection.exchange(MakeRequest("tools/list", "retired"));
  Check(!retired.Succeeded() && retired.Error().code == Code::AlreadyClosed, "Retired MCP exchange reused");
}
} // namespace

huxerui::Task<void> TestMcp(std::string base, std::string token) {
  McpEndpoint http{.address = base, .bearer = token};
  McpEndpoint local{.kind = McpEndpoint::Kind::Stdio, .address = std::getenv("ARIAMIST_MCP_PYTHON"),
      .arguments = {std::getenv("ARIAMIST_MCP_FIXTURE"), "stdio", std::getenv("ARIAMIST_MCP_AUDIT")}};
  Check(!ariamist::OpenMcp(local).Succeeded(), "MCP stdio bypassed platform gate");
  Check(!ariamist::OpenMcp({.address = "http://example.invalid/mcp"}).Succeeded(), "Insecure remote URL");
  Check(!ariamist::OpenMcp({.address = base, .bearer = "invalid\nheader"}).Succeeded(), "Invalid header");
  bool enabled = true;
  auto scoped = ariamist::OpenMcp(local, [&enabled] { return enabled; });
  Check(scoped.Succeeded(), "MCP capability not available");
  enabled = false;
  auto blocked = co_await scoped.Value().exchange(MakeRequest("tools/list", "revoked"));
  Check(!blocked.Succeeded() && blocked.Error().code == Code::PermissionDenied, "Revoked MCP capability reused");
  co_await scoped.Value().close();
  for (const auto& server : {http, local}) {
    for (const auto* name : {"probe", "ok", "drop", "timeout", "cancel", "wrong", "bad", "deep", "incomplete"})
      co_await Scenario(server, name);
  }
  co_await Scenario(http, "auth");
  co_await Scenario(http, "redirect");
  co_await Scenario(local, "exit");
}
} // namespace test
