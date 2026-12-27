#include "agent/runtime.h"
#include "mcp/catalog.h"
#include <huxerui/app.h>

#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;
void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);
namespace {

ariamist::McpServer Server(Host host, const std::string& suffix) {
  for (const auto& item : host->McpServers()) if (item.address.ends_with(suffix)) return item;
  throw std::runtime_error("Missing MCP server " + suffix);
}

Task<kit::InteractionSnapshot> Pending(Host host, std::string prompt, std::string server) {
  auto chat = host->conversation.Get();
  if (!prompt.empty()) co_await Send(host, prompt, false);
  std::optional<kit::InteractionSnapshot> approval;
  co_await Until([chat, &approval] {
    auto snapshot = chat->Snapshot();
    if (!snapshot) return false;
    for (const auto& interaction : snapshot->interactions)
      if (interaction.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(interaction.body))
        approval = interaction;
    if (!approval && !snapshot->summary.active_run && !snapshot->runs.empty())
      throw std::runtime_error("No approval for MCP action");
    return approval.has_value();
  });
  auto& preview = std::get<kit::ToolApproval>(approval->body).preview;
  Require(preview.title.contains("sample") && preview.summary.contains("/" + server) &&
          preview.summary.contains("reviewed"), "Wrong MCP source or preview");
  co_return *approval;
}

Task<void> Reply(Host host, kit::InteractionSnapshot approval, bool allow, bool stale = false) {
  auto chat = host->conversation.Get();
  kit::InteractionReply reply{approval.id, approval.version,
      allow ? kit::ApprovalDecision::Approve : kit::ApprovalDecision::Deny};
  auto result = co_await chat->SubmitAsync(kit::NewCommandId(), reply);
  Require(result.Succeeded() != stale, "Unexpected MCP decision status");
  co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
}

Task<void> Change(Host host, std::string suffix, ariamist::McpAction action) {
  host->UpdateMcp(Server(host, suffix).id, action);
  co_await Ready(host);
  Require(!host->mcp_error.Get(), "MCP update failed");
}

Task<void> Flag(std::string state) {
  co_await RunWorker([](std::string value) { std::ofstream(std::getenv("ARIAMIST_CATALOG_FLAG")) << value; },
                     std::move(state));
}

std::string Identity(const kit::InteractionSnapshot& pending) {
  const auto& approval = std::get<kit::ToolApproval>(pending.body);
  return pending.session.value + "/" + pending.run->value + "/" + pending.id.value + "/" + approval.call.value;
}
} // namespace

Task<void> DenyExternalAction(Host host, std::string base) {
  host->AddMcp({{host->active.Get(), *host->next->model}, {.address = base + "/external"}, {"sample"}});
  co_await Ready(host);
  Require(Server(host, "external").online, "No external catalog in the authorized workspace");
  auto prompt = co_await Pending(host, "external", "external");
  co_await Reply(host, prompt, false);
  Require(host->conversation.Get()->Snapshot()->tools.back().state == kit::ToolCallState::Denied,
          "Denied external action was not recorded");
  co_await Change(host, "external", ariamist::McpAction::Forget);
}

Task<void> TestCatalog(std::string base, std::string token) {
  using enum ariamist::McpAction;
  auto mode = std::string(std::getenv("ARIAMIST_CATALOG_MODE"));
  ariamist::HostOptions options;
  options.database = File(std::getenv("ARIAMIST_TEST_PROFILE"));
  options.available = [](ariamist::HostCapability c) {
    using enum ariamist::HostCapability;
    return c == Storage || c == Credentials || c == Workspace;
  };
  options.credentials.save = [token](std::string id, std::string key) -> Task<bool> {
    co_return key == (id.starts_with("mcp-") ? token + "service" : token);
  };
  options.credentials.read = [token](std::string id) -> kit::Async<std::string> {
    co_return kit::AgentResult<std::string>::Success(id.starts_with("mcp-") ? token + "service" : token);
  };
  options.credentials.erase = [](std::string) -> Task<bool> { co_return true; };
  auto host = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options));
  auto start = std::chrono::steady_clock::now();
  host->Start();
  co_await Ready(host);
  if (mode == "offline")
    Require(std::chrono::steady_clock::now() - start < std::chrono::seconds(5), "Offline server blocked startup");
  auto chat = host->conversation.Get();
  auto observation = co_await chat->ObserveAsync([](auto) {});
  Require(observation.Succeeded(), "Cannot observe test conversation");
  if (mode == "folder") {
    observation.Value().Reset();
    host->OpenFolder(std::getenv("XDG_DATA_HOME"));
    co_await Ready(host);
    chat = host->conversation.Get();
    observation = co_await chat->ObserveAsync([](auto) {});
    host->SelectModel(host->Models().back().ref.id, false);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, true);
    co_await Ready(host);
    Require(host->Folder() && !host->Folder()->granted && host->CanGrantMcp(), "No independent folder MCP grant");
    host->AddMcp({{host->active.Get(), *host->next->model}, {.address = base + "/alpha",
                  .bearer = token + "service"}, {"sample"}});
    co_await Ready(host);
    auto pending = co_await Pending(host, "folder", "alpha");
    co_await Flag(Identity(pending));
    co_await Delay(std::chrono::milliseconds(150));
    std::_Exit(42);
  } else if (mode == "create") {
    Require(!host->CanGrantMcp(), "Echo model received MCP capability");
    host->SaveModel({{}, {"openai", "catalog", "chat-completions", base + "/v1"}, ""}, token);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, false);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, true);
    co_await Ready(host);
    Require(host->CanGrantMcp(), "No MCP grant for tool-capable model");
    for (const auto* name : {"alpha", "beta"}) {
      host->AddMcp({{host->active.Get(), *host->next->model},
          {.address = base + "/" + name, .bearer = token + "service"}, {"sample", "future", "malformed"}});
      co_await Ready(host);
      const auto item = Server(host, name);
      Require(!host->mcp_error.Get() && item.online && item.published == std::set<std::string>{"sample"},
              "MCP binding was not filtered");
    }
    auto first = host->active.Get();
    host->NewChat();
    co_await Ready(host);
    Require(host->McpServers().empty(), "MCP permissions leaked to another chat");
    auto other = co_await host->conversation.Get()->ObserveAsync([](auto) {});
    co_await Send(host, "unbound", true);
    other.Value().Reset();
    host->Open(first);
    co_await Ready(host);
    chat = host->conversation.Get();
    observation.Value().Reset();
    observation = co_await chat->ObserveAsync([](auto) {});
    auto allow = co_await Pending(host, "route", "beta");
    co_await Reply(host, allow, true);
    Require(chat->Snapshot()->tools.back().state == kit::ToolCallState::Succeeded, "MCP tool did not succeed");
    Require(Server(host, "beta").published.contains("future"), "MCP notification did not refresh the catalog");
    auto deny = co_await Pending(host, "deny", "alpha");
    co_await Reply(host, deny, false);
    auto revised = co_await Pending(host, "revise", "alpha");
    co_await Flag("revised");
    co_await Reply(host, revised, true);
    Require(chat->Snapshot()->tools.back().state == kit::ToolCallState::Conflict, "Old MCP revision executed");
    auto missing = co_await Pending(host, "remove", "alpha");
    co_await Flag("removed");
    co_await Change(host, "alpha", Refresh);
    Require(Server(host, "alpha").published.empty(), "Removed tool remained available");
    co_await Reply(host, missing, true, true);
    co_await Flag("normal");
    co_await Change(host, "alpha", Refresh);
    auto disabled = co_await Pending(host, "disable", "alpha");
    co_await Change(host, "alpha", Disable);
    co_await Reply(host, disabled, true, true);
    co_await Send(host, "disabled", true);
    co_await Change(host, "alpha", Enable);
    auto pending = co_await Pending(host, "restore", "alpha");
    co_await Flag(Identity(pending));
    co_await Delay(std::chrono::milliseconds(150));
    std::_Exit(42);
  } else if (mode == "restore" || mode == "folder-restore") {
    auto approval = co_await Pending(host, "", "alpha");
    auto prior = co_await RunWorker([] {
      std::ifstream file(std::getenv("ARIAMIST_CATALOG_FLAG"));
      std::string value;
      file >> value;
      return value;
    });
    Require(Identity(approval) == prior, "MCP approval lost its original identities");
    co_await Reply(host, approval, false);
    co_await Send(host, "ordinary", true);
    if (mode == "folder-restore") {
      Require(host->Folder() && !host->Folder()->granted, "MCP access implied file access");
      co_await Change(host, "alpha", Forget);
    }
  } else {
    Require(!Server(host, "alpha").online && Server(host, "beta").online, "Offline server affected another catalog");
    co_await Send(host, "offline", true);
    auto available = co_await Pending(host, "working", "beta");
    co_await Reply(host, available, true);
    co_await Flag("normal");
    co_await Change(host, "alpha", Refresh);
    Require(Server(host, "alpha").online, "Offline service could not reconnect");
    host->SaveModel(host->Models().back(), token);
    co_await Ready(host);
    for (const auto& item : host->McpServers()) Require(!item.enabled, "New revision inherited MCP tools");
    co_await Send(host, "newversion", true);
    co_await Change(host, "alpha", Forget);
    co_await Change(host, "beta", Forget);
    Require(host->McpServers().empty(), "Forgotten services retained access");
  }
  observation.Value().Reset();
  bool closed = false;
  host->RequestClose([&closed] { closed = true; });
  co_await Until([&closed] { return closed; });
}
} // namespace test
