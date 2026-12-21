#include "mcp/catalog.h"
#include "mcp/record.h"

#include <algorithm>
#include <utility>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using Done = kit::AgentResult<void>;
using Code = kit::ErrorCode;
using Decision = kit::AccessDecision;
using Json = kit::JsonValue;
using Binding = kit::AgentResult<std::optional<kit::McpToolBinding>>;
const kit::AgentError denied{Code::PermissionDenied, "MCP grant unavailable."};
const kit::AgentError stale{Code::Conflict, "Review the current MCP tool before calling it."};

std::string Source(const McpServer& server) {
  std::string result = server.address;
  for (const auto& arg : server.arguments) result += "\n  " + arg;
  return result;
}

struct Busy {
  bool& flag;
  explicit Busy(bool& state) : flag(state) { flag = true; }
  ~Busy() { flag = false; }
};
} // namespace

struct McpDirectory::Service : std::enable_shared_from_this<Service> {
  std::shared_ptr<McpHost> host;
  std::shared_ptr<kit::McpToolCatalog> catalog;
  std::optional<McpConnection> connection;
  mcp::Record record;
  std::map<std::string, mcp::Version> staged;
  std::string token;
  std::stop_source stop;
  bool refreshing = false;
  bool sending = false;
  bool removed = false;

  bool Assigned() const { return !record.server.scope.session.value.empty() && !removed; }
  bool Enabled() const {
    return Assigned() && record.server.enabled && !stop.stop_requested() &&
           host->capable(record.server.scope.model) && (!record.server.address.starts_with('/') || host->can_spawn());
  }
  bool Current(const kit::ToolRef& ref) const {
    const auto& server = record.server;
    if (!Enabled() || !server.online || !ref.catalog || ref.catalog->value != server.id ||
        !ref.id.value.starts_with(server.id + "/")) return false;
    auto name = ref.id.value.substr(server.id.size() + 1);
    auto it = record.versions.find(name);
    return it != record.versions.end() && server.tools.contains(name) && it->second.number == ref.version;
  }

  Binding Bind(const kit::McpToolDescription& tool) {
    const auto& server = record.server;
    if (!Enabled() || !server.tools.contains(tool.name) || !mcp::Bindable(tool)) return Binding::Success({});
    const auto hash = mcp::Fingerprint(tool);
    auto prior = record.versions.find(tool.name);
    const auto version = prior != record.versions.end() && prior->second.digest == hash
        ? prior->second.number : ++record.serial;
    staged[tool.name] = {hash, version};
    const auto source = Source(server);
    return Binding::Success(kit::McpToolBinding{
        .version = version, .effect = kit::ToolEffect::ExternalSubmit, .concurrency = kit::ToolConcurrency::Serial,
        .prepare = [source, scope = server.scope, name = tool.name, version](kit::ToolPrepareContext context,
            kit::ToolRequest input) -> kit::Async<kit::PreparedChange> {
          using Output = kit::AgentResult<kit::PreparedChange>;
          if (context.actor.session != scope.session) co_return Output::Failure(denied);
          auto summary = source + "\n" + mcp::Preview(input.arguments);
          if (summary.size() > 8192) co_return Output::Failure({Code::BudgetExceeded, "MCP preview too large."});
          co_return Output::Success({.preview = {.title = "MCP · " + name + " · v" + std::to_string(version),
                                                  .summary = std::move(summary)}});
        },
    });
  }

  Decision Check(const kit::PolicyRequest& request) const {
    using enum kit::Capability;
    const auto& actor = request.actor;
    const auto& scope = record.server.scope;
    if (!request.tool || !Current(*request.tool) || actor.session != scope.session || !actor.run ||
        actor.kind != kit::ActionParty::Kind::Agent || actor.principal.value != "local-user" ||
        !request.agent || actor.agent != request.agent || request.agent->version != 1 ||
        request.agent->id.value != (request.workspace ? "ariamist.workspace" : "ariamist.assistant") ||
        !request.run_configuration || request.run_configuration->model != scope.model ||
        (request.recipient_model && request.recipient_model != scope.model.id)) return Decision::Deny;
    if (request.capability == DiscoverTool) return Decision::Allow;
    const auto& call = request.invocation;
    if (!call || call->effect != kit::ToolEffect::ExternalSubmit || call->tool != *request.tool ||
        call->workspace != request.workspace || call->session != actor.session || call->run != actor.run ||
        call->call != actor.call || call->actor.agent != actor.agent || call->actor.kind != actor.kind ||
        call->actor.principal != actor.principal || call->actor.session != actor.session ||
        call->actor.run != actor.run || call->actor.call != actor.call) return Decision::Deny;
    if (request.capability == PrepareTool && call->phase == kit::ToolAccessPhase::Prepare) return Decision::Allow;
    if (request.capability == ExecuteTool && call->phase == kit::ToolAccessPhase::Execute && request.plan)
      return Decision::RequireConfirmation;
    return Decision::Deny;
  }

  kit::Async<void> Save() {
    if (record.server.temporary) co_return Done::Success();
    co_return co_await host->save("mcp/" + record.server.id, record.Serialize(), false);
  }

  huxerui::Task<void> Disconnect() {
    auto prior = std::exchange(connection, {});
    if (prior) co_await prior->close();
  }

  kit::Async<void> Withdraw() {
    record.server.online = false;
    record.server.published.clear();
    record.versions.clear();
    auto result = co_await catalog->WithdrawAsync();
    co_await Disconnect();
    host->changed();
    co_return result;
  }

  kit::Async<Json> Exchange(kit::McpToolRequest request) {
    using Output = kit::AgentResult<Json>;
    if (!Enabled() || !connection) co_return Output::Failure(denied);
    bool call = request.tool.has_value();
    if (!call) co_return co_await connection->exchange(std::move(request));
    if (sending || refreshing || !record.server.online || !record.server.published.contains(request.tool->name))
      co_return Output::Failure(stale);
    Busy active(sending);
    auto result = co_await connection->exchange(std::move(request));
    if (!Enabled() || !connection)
      co_return Output::Failure({Code::ResultUnknown, "MCP disconnected during execution. Verify before retrying."});
    if (!result.Succeeded()) {
      co_await Withdraw();
      co_await Save();
    } else if (connection->take_list_changed()) {
      co_await Refresh(true);
    }
    co_return result;
  }

  kit::Async<void> Connect() {
    if (!Enabled()) co_return Done::Failure(denied);
    const auto& server = record.server;
    if (record.authenticated && token.empty()) {
      if (!host->credentials.read) co_return Done::Failure(denied);
      auto key = co_await host->credentials.read(server.id);
      if (!key.Succeeded() || key.Value().empty() || !Enabled()) co_return Done::Failure(denied);
      token = std::move(key).Value();
    }
    McpEndpoint config{
        .kind = server.address.starts_with('/') ? McpEndpoint::Kind::Stdio : McpEndpoint::Kind::Http,
        .address = server.address, .arguments = server.arguments, .bearer = token};
    auto opened = OpenMcp(std::move(config), host->can_spawn);
    if (!opened.Succeeded()) co_return Done::Failure(opened.Error());
    connection = std::move(opened).Value();
    co_return Done::Success();
  }

  kit::Async<void> Refresh(bool notification = false, std::stop_token deadline = {}) {
    if (refreshing || (sending && !notification)) co_return Done::Failure({Code::Busy, "MCP service busy."});
    if (!Enabled()) co_return Done::Failure(denied);
    Busy active(refreshing);
    std::stop_source request;
    auto cancel = [&] { request.request_stop(); };
    std::stop_callback expired(deadline, cancel);
    std::stop_callback retired(stop.get_token(), cancel);
    if (!connection) {
      auto result = co_await Connect();
      if (!result.Succeeded()) co_return result;
    }
    auto& server = record.server;
    auto status = Done::Success();
    // One follow-up refresh absorbs a change received while fetching a paginated list.
    for (int attempt = 0; attempt < 2; ++attempt) {
      staged.clear();
      if (notification) {
        Json event{Json::Object{{"jsonrpc", Json{std::string("2.0")}},
                                {"method", Json{std::string("notifications/tools/list_changed")}}}};
        auto handled = co_await catalog->HandleNotificationAsync(std::move(event), request.get_token());
        if (!handled.Succeeded()) status = Done::Failure(handled.Error());
      } else status = co_await catalog->RefreshAsync(request.get_token());
      if (!status.Succeeded() || !Enabled() || !connection) break;
      auto changed = record.versions != staged;
      record.versions = staged;
      if (changed) status = co_await Save();
      if (!status.Succeeded() || !Enabled() || !connection) break;
      if (!connection->take_list_changed()) {
        server.published.clear();
        for (const auto& [name, revision] : record.versions) server.published.insert(name);
        const bool notify = changed || !server.online;
        server.online = true;
        if (notify) host->changed();
        co_return Done::Success();
      }
      notification = true;
    }
    co_await Withdraw();
    if (Assigned()) co_await Save();
    co_return status.Succeeded() ? Done::Failure(stale) : std::move(status);
  }

  kit::AgentResult<void> Register(std::shared_ptr<kit::AgentRuntime> runtime) {
    auto weak = weak_from_this();
    auto registered = kit::McpToolCatalog::Register(std::move(runtime), {
        .catalog = {record.server.id}, .client_name = "Ariamist", .client_version = ARIAMIST_VERSION,
        .exchange = [weak](kit::McpToolRequest request) -> kit::Async<Json> {
          auto service = weak.lock();
          if (!service) co_return kit::AgentResult<Json>::Failure(denied);
          co_return co_await service->Exchange(std::move(request));
        },
        .bind = [weak](const kit::McpToolDescription& tool) {
          auto service = weak.lock();
          return service ? service->Bind(tool) : Binding::Failure(denied);
        },
    });
    if (!registered.Succeeded()) return Done::Failure(registered.Error());
    catalog = std::move(registered).Value();
    return Done::Success();
  }
};

McpDirectory::McpDirectory(McpHost host) : host_(std::make_shared<McpHost>(std::move(host))) {}

kit::AgentResult<void> McpDirectory::Register(std::shared_ptr<kit::AgentRuntime> runtime,
                                             const std::map<std::string, std::string>& settings) {
  auto insert = [&](mcp::Record record) {
    auto service = std::make_shared<Service>();
    service->host = host_;
    service->record = std::move(record);
    auto result = service->Register(runtime);
    if (result.Succeeded()) services_.emplace(Catalog{service->record.server.id}, service);
    return result;
  };
  for (const auto& [name, value] : settings) {
    if (!name.starts_with("mcp/")) continue;
    auto record = mcp::Record::Parse(name.substr(4), value);
    if (!record) continue;
#if !ARIAMIST_DESKTOP
    record->versions.clear();
#endif
    auto status = insert(std::move(*record));
    if (!status.Succeeded()) return status;
  }
  // AgentKit closes registration at startup. Additions use a fresh, never-reassigned scope.
  for (int i = 0; i < 8; ++i) {
    mcp::Record record;
    record.server.id = "mcp-" + kit::NewCommandId().value;
    auto status = insert(std::move(record));
    if (!status.Succeeded()) return status;
  }
  return Done::Success();
}

std::vector<kit::ToolCatalogId> McpDirectory::Ids() const {
  std::vector<Catalog> ids;
  for (const auto& [id, service] : services_) ids.push_back(id);
  return ids;
}

std::vector<McpServer> McpDirectory::Servers(const kit::SessionId& session) const {
  std::vector<McpServer> servers;
  for (const auto& [id, s] : services_)
    if (s->Assigned() && s->record.server.scope.session == session) servers.push_back(s->record.server);
  return servers;
}

kit::AccessPolicy McpDirectory::Policy(kit::AccessPolicy fallback) {
  return [weak = weak_from_this(), fallback](kit::PolicyRequest request) -> kit::Async<kit::PolicyDecision> {
    using enum kit::Capability;
    if (!request.tool || !request.tool->catalog ||
        (request.capability != DiscoverTool && request.capability != PrepareTool && request.capability != ExecuteTool))
      co_return co_await fallback(std::move(request));
    auto directory = weak.lock();
    auto decision = Decision::Deny;
    if (directory && directory->services_.contains(*request.tool->catalog))
      decision = directory->services_.at(*request.tool->catalog)->Check(request);
    co_return kit::AgentResult<kit::PolicyDecision>::Success({decision, decision == Decision::Deny ? "MCP denied." : ""});
  };
}

kit::ToolResourceResolver McpDirectory::Resources(kit::ToolResourceResolver fallback) {
  return [weak = weak_from_this(), fallback](kit::ToolInvocation call) -> kit::Async<std::vector<kit::ResourceAccess>> {
    using Output = kit::AgentResult<std::vector<kit::ResourceAccess>>;
    if (!call.tool.catalog) co_return co_await fallback(std::move(call));
    auto directory = weak.lock();
    if (!directory || !directory->services_.contains(*call.tool.catalog)) co_return Output::Failure(denied);
    auto service = directory->services_.at(*call.tool.catalog);
    if (!service->Current(call.tool) || service->record.server.scope.session != call.session)
      co_return Output::Failure(denied);
    // Verify the reviewed definition again after the user accepts, before issuing tools/call.
    if (call.phase == kit::ToolAccessPhase::Execute) {
      auto verified = co_await service->Refresh();
      if (!verified.Succeeded() || !service->Current(call.tool)) co_return Output::Failure(stale);
    }
    co_return Output::Success({});
  };
}

huxerui::Task<void> McpDirectory::Restore() {
  std::vector<std::shared_ptr<Service>> enabled;
  for (const auto& [id, service] : services_)
    if (service->Enabled()) enabled.push_back(service);
  if (enabled.empty()) co_return;
  // Discover independently so that an offline host cannot delay the next host's connection.
  auto start = [enabled = std::move(enabled)](huxerui::CallbackCompletion<void> done) {
    auto tasks = huxerui::UseApplicationTaskScope();
    // Bound the entire startup discovery, including paginated responses.
    // Expiration cancels only this attempt. Manual reconnect uses the normal deadline.
    std::stop_source deadline;
    auto timer = tasks.Launch([deadline]() mutable -> huxerui::Task<void> {
      co_await huxerui::Delay(std::chrono::milliseconds(1500));
      deadline.request_stop();
    });
    auto left = std::make_shared<std::size_t>(enabled.size());
    for (const auto& service : enabled) {
      tasks.Launch([service, done, left, timer, deadline]() -> huxerui::Task<void> {
        co_await service->Refresh(false, deadline.get_token());
        if (--*left == 0) {
          timer.Cancel();
          done.Complete();
        }
      });
    }
    return [enabled] { for (auto& service : enabled) service->stop.request_stop(); };
  };
  co_await huxerui::AwaitCallback<void>(std::move(start));
}

kit::Async<void> McpDirectory::Add(McpGrant grant) {
  if (!host_->capable(grant.scope.model) || grant.scope.session.value.empty() || grant.tools.empty() ||
      grant.tools.size() > 4096) co_return Done::Failure(denied);
  auto validated = OpenMcp(grant.endpoint, host_->can_spawn);
  if (!validated.Succeeded()) co_return Done::Failure(validated.Error());
  auto item = std::ranges::find_if(services_, [](const auto& pair) {
    return !pair.second->Assigned() && !pair.second->removed;
  });
  if (item == services_.end()) co_return Done::Failure({Code::BudgetExceeded, "Restart to register more MCP services."});
  auto service = item->second;
  auto& record = service->record;
  auto& server = record.server;
  server.scope = std::move(grant.scope);
  server.address = std::move(grant.endpoint.address);
  server.arguments = std::move(grant.endpoint.arguments);
  server.tools = std::move(grant.tools);
  service->token = std::move(grant.endpoint.bearer);
  record.authenticated = !service->token.empty();
  if (record.authenticated) {
    const auto& vault = host_->credentials;
    server.temporary = !vault.save || !vault.read || !vault.erase || !(co_await vault.save(server.id, service->token));
  }
  auto saved = co_await service->Save();
  if (!saved.Succeeded()) {
    service->removed = true;
    if (record.authenticated && !server.temporary) co_await host_->credentials.erase(server.id);
    service->token.clear();
    co_return saved;
  }
  host_->changed();
  co_return co_await service->Refresh();
}

kit::Async<void> McpDirectory::Update(std::string id, McpAction action) {
  auto it = services_.find(Catalog{id});
  if (it == services_.end() || !it->second->Assigned()) co_return Done::Failure(denied);
  auto service = it->second;
  auto& record = service->record;
  auto& server = record.server;
  if (action == McpAction::Refresh) co_return co_await service->Refresh();
  if (action == McpAction::Enable) {
    if (server.enabled || !host_->capable(server.scope.model) || service->sending || service->refreshing)
      co_return Done::Failure(denied);
    service->stop = std::stop_source{};
    server.enabled = true;
    auto saved = co_await service->Save();
    if (!saved.Succeeded()) {
      server.enabled = false;
      co_return saved;
    }
    co_return co_await service->Refresh();
  }
  server.enabled = false;
  service->stop.request_stop();
  auto withdrawn = co_await service->Withdraw();
  auto saved = co_await service->Save();
  if (!saved.Succeeded()) co_return saved;
  if (!withdrawn.Succeeded()) co_return withdrawn;
  if (action == McpAction::Forget) {
    if (!server.temporary) {
      if (record.authenticated && (!host_->credentials.erase || !(co_await host_->credentials.erase(id))))
        co_return Done::Failure(denied);
      auto cleared = co_await host_->save("mcp/" + id, "", false);
      if (!cleared.Succeeded()) co_return cleared;
    }
    service->removed = true;
    service->token.clear();
    host_->changed();
  }
  co_return Done::Success();
}

kit::Async<void> McpDirectory::Revoke(std::optional<kit::SessionId> session,
                                      std::optional<kit::ModelId> model, bool forget) {
  auto result = Done::Success();
  for (const auto& [id, service] : services_) {
    const auto& scope = service->record.server.scope;
    if (!service->Assigned() || (session && scope.session != session) || (model && scope.model.id != model)) continue;
    auto revoked = co_await Update(id.value, forget ? McpAction::Forget : McpAction::Disable);
    if (!revoked.Succeeded()) result = Done::Failure(revoked.Error());
  }
  co_return result;
}

void McpDirectory::Stop() {
  for (auto& [id, service] : services_) service->stop.request_stop();
}

huxerui::Task<void> McpDirectory::Close() {
  Stop();
  for (auto& [id, service] : services_) {
    co_await service->Disconnect();
    service->token.clear();
  }
  services_.clear();
}

} // namespace ariamist
