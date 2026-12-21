#include "agent/runtime.h"
#include <algorithm>

#if ARIAMIST_USE_MODULES
import ariamist.mcp;
import ariamist.workspace;
#else
#include "mcp/catalog.h"
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

bool AgentAppState::McpCapable(const kit::ModelProviderRef& model) const {
  return (phase.Get() == Phase::Ready || phase.Get() == Phase::Starting) && model.id.value.starts_with("user-") &&
         folders_ && folders_->ToolCapable(model) &&
         std::ranges::any_of(Models(), [&](const auto& current) { return current.ref == model; });
}

bool AgentAppState::CanGrantMcp() const {
  return phase.Get() == Phase::Ready && !UsingPreset() && mcp_ && next->model && !active->value.empty() &&
         !MissingSelection() && !MissingKey() && McpCapable(*next->model);
}

std::vector<McpServer> AgentAppState::McpServers() const {
  (void)settings_revision.Get();
  return mcp_ ? mcp_->Servers(active.Get()) : std::vector<McpServer>{};
}

void AgentAppState::ChangeMcp(kit::Async<void> operation) {
  busy = true;
  mcp_error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), change = std::move(operation)]() mutable -> huxerui::Task<void> {
    auto status = co_await std::move(change);
    if (self->phase.Get() == Phase::Ready) {
      if (!status.Succeeded()) self->mcp_error = status.Error().code;
      ++self->settings_revision;
    }
    self->FinishOperation();
  });
}

void AgentAppState::AddMcp(McpGrant grant) {
  if (busy || !CanGrantMcp() || grant.scope.session != active.Get() || grant.scope.model != next->model) return;
  ChangeMcp(mcp_->Add(std::move(grant)));
}

void AgentAppState::UpdateMcp(std::string id, McpAction action) {
  if (phase.Get() != Phase::Ready || busy || !mcp_) return;
  auto services = McpServers();
  auto server = std::ranges::find(services, id, &McpServer::id);
  if (server == services.end()) return;
  if ((action == McpAction::Refresh || action == McpAction::Enable) &&
      (!CanGrantMcp() || next->model != server->scope.model)) return;
  ChangeMcp(mcp_->Update(std::move(id), action));
}

} // namespace ariamist
