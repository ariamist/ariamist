#include "storage/diagnostics.h"
#include "agent/runtime.h"
#include "agent/compaction.h"
#include "agent/questions.h"
#include "agent/exchange.h"

#include <algorithm>

#if ARIAMIST_USE_MODULES
import ariamist.storage;
import ariamist.mcp;
import ariamist.workspace;
#else
#include "storage/profile.h"
#include "mcp/catalog.h"
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

namespace {

const kit::PrincipalId kDefaultUser{"local-user"};
const kit::AgentId kDefaultAgent{"ariamist.assistant"};

} // namespace

kit::AgentResult<void> HostOptions::Require(HostCapability capability) const {
  if (available(capability)) return kit::AgentResult<void>::Success();
  return kit::AgentResult<void>::Failure({kit::ErrorCode::Unsupported, "Host capability unavailable."});
}

AgentAppState::AgentAppState(huxerui::TaskScope tasks, HostOptions options)
    : tasks_(std::move(tasks)), options_(std::move(options)) {}

bool AgentAppState::CanUseImages() const {
  if (phase.Get() != Phase::Ready || !images_ || !next->model || MissingSelection() || MissingKey()) return false;
  auto model = SelectedModel();
  return model && model->image_input;
}

bool AgentAppState::CanLaunchMcp() const {
  return phase.Get() == Phase::Ready && options_.available(HostCapability::McpStdio);
}

void AgentAppState::Start() {
  if (phase.Get() != Phase::Idle && phase.Get() != Phase::Failed) return;
  phase = Phase::Starting;
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this()]() -> huxerui::Task<void> {
    auto started = co_await self->StartAsync();
    if (!started.Succeeded()) co_await self->ReleaseAsync();
    if (self->phase.Get() != Phase::Closing) {
      if (started.Succeeded()) {
        self->phase = Phase::Ready;
        self->StartScheduleTimer();
      } else {
#if ARIAMIST_DESKTOP
        diagnostics::Action("startup failed");
#endif
        self->error = started.Error();
        self->phase = Phase::Failed;
      }
    }
    self->FinishOperation();
  });
}

kit::Async<void> AgentAppState::StartAsync() {
  auto model = options_.model();
  if (!model.Succeeded()) co_return kit::AgentResult<void>::Failure(model.Error());
  if (options_.database) {
    auto permission = options_.Require(HostCapability::Storage);
    if (!permission.Succeeded()) co_return permission;
    const auto& registration = model.Value();
    ModelVersion current{registration.ref, registration.endpoint,
                         registration.ref.id.value == "ariamist.environment" ? "env:ARIAMIST_API_KEY" : ""};
    auto opened = co_await OpenProfileAsync(*options_.database, std::move(current));
    if (!opened.Succeeded()) co_return kit::AgentResult<void>::Failure(opened.Error());
    profile_ = std::move(opened).Value();
    if (registration.ref.id.value == "ariamist.environment" &&
        std::ranges::none_of(profile_->models, [](const auto& row) { return row.ref.id.value == "ariamist.echo"; })) {
      auto echo = EchoModel();
      ModelVersion local{echo.ref, echo.endpoint, ""};
      auto added = co_await profile_->publish(local);
      if (!added.Succeeded()) co_return added;
      profile_->models.push_back(std::move(local));
    }
    ++settings_revision;
  }
  DirectoryBackend backend;
#if ARIAMIST_DESKTOP
  backend = DesktopDirectories();
#endif
  folders_ = std::make_shared<WorkspaceAccess>(std::move(backend), [available = options_.available] {
    return available(HostCapability::Workspace);
  });
#if ARIAMIST_DESKTOP
  // Keep personal packages outside the directory/grant registry. They confer no file access.
  if (options_.database) {
    if (auto data = options_.database->Parent()) {
      if (auto root = co_await folders_->Inspect(data->Path())) {
        if (co_await data->Child("skills").CreateDirectoriesAsync())
          folders_->SetPersonalSkillRoot(std::move(*root));
      }
    }
  }
  folders_->SetComputerSource([weak = weak_from_this()] {
    if (auto host = weak.lock()) return host->CurrentComputer();
    return std::shared_ptr<ComputerSession>{};
  });
#endif
  if (options_.browser.inspect && options_.browser.perform) {
    folders_->SetBrowser(options_.browser, [weak = weak_from_this()](std::string_view session) {
      auto host = weak.lock();
      return host && host->phase.Get() == Phase::Ready && (session.empty() || host->active->value == session) &&
             host->Preference("browser_control") == "on";
    });
  }
  folders_->SetProcessCapability([available = options_.available] { return available(HostCapability::Process); });
  if (profile_) {
    folders_->SetSkillFilter([weak = weak_from_this()](const auto& id, const auto& name) {
      auto host = weak.lock();
      return host && host->SkillEnabled(id, name);
    });
    folders_->Restore(profile_->settings);
    folders_->SetShell(Preference("default_shell"));
    folders_->SetJournal(profile_->files);
    images_ = std::make_shared<Attachments>(profile_->images);
  }
  if (profile_) {
    auto weak = weak_from_this();
    mcp_ = std::make_shared<McpDirectory>(McpHost{
        .credentials = options_.available(HostCapability::Credentials) ? options_.credentials : Credentials{},
        .can_spawn = [available = options_.available] { return available(HostCapability::McpStdio); },
        .capable = [weak](const kit::ModelProviderRef& ref) {
          auto host = weak.lock();
          return host && host->McpCapable(ref);
        },
        .save = profile_->set,
        .changed = [weak] { if (auto host = weak.lock()) ++host->settings_revision; },
    });
  }
  exchange_ = std::make_shared<Exchange>();
  auto created = kit::AgentRuntime::Create({
      .tasks = tasks_,
      .principal = [] { return kit::AgentResult<kit::PrincipalId>::Success(kDefaultUser); },
      .access = exchange_->Policy(mcp_ ? mcp_->Policy(folders_->Policy()) : folders_->Policy()),
      .receive = exchange_->Receive(),
      .untitled_session_title = "New conversation",
      .tool_resources = mcp_ ? mcp_->Resources(folders_->Resources()) : folders_->Resources(),
      .workspace = folders_->Resolver(),
      .artifact_store = folders_->Artifacts(images_ ? images_->Callbacks() : kit::ArtifactStore{}),
      .changes = folders_->Changes(),
      .store = profile_ ? profile_->store : nullptr,
      .max_delegation_depth = 1,
      .max_parallel_delegates = 2,
      .history_compaction = [weak = weak_from_this()] {
        if (auto host = weak.lock()) return CompactionPolicy(host->Preference("context_compaction"));
        return CompactionPolicy("local");
      },
  });
  if (!created.Succeeded()) co_return kit::AgentResult<void>::Failure(created.Error());
  runtime_ = std::move(created).Value();
  folders_->BindRuntime(runtime_);
  const auto model_id = model.Value().ref.id;
  const bool can_ask = model.Value().provider->Capabilities().tool_calls;
  auto questions = runtime_->RegisterTool(AskUserTool());
  if (!questions.Succeeded()) co_return questions;
  startup_model_ = model_id;
  model_label = model.Value().endpoint.model;
  if (!profile_) next = kit::UserRunOptions{.model = model.Value().ref};
  if (profile_) {
    for (const auto& saved : profile_->models) {
      auto restored = saved.ref.id.value == "ariamist.environment"
                          ? RestoreEnvironmentModel(saved.ref, saved.endpoint)
                          : saved.ref.id.value == "ariamist.echo"
                              ? kit::AgentResult<kit::ModelRegistration>::Success(EchoModel())
                              : saved.ref.id.value.starts_with("user-") ? Configured(saved) : model;
      if (!restored.Succeeded()) co_return kit::AgentResult<void>::Failure(restored.Error());
      if (restored.Value().ref != saved.ref) co_return kit::AgentResult<void>::Failure(
          {kit::ErrorCode::NotFound, "Restore the missing model configuration before continuing."});
      folders_->SetModel(saved.ref, restored.Value().provider->Capabilities().tool_calls);
      auto registered = runtime_->RegisterModel(folders_->WithRules(std::move(restored).Value()));
      if (!registered.Succeeded()) co_return registered;
    }
  } else {
    auto registered = runtime_->RegisterModel(std::move(model).Value());
    if (!registered.Succeeded()) co_return registered;
  }
  std::vector<kit::ToolCatalogId> catalogs;
  if (mcp_) {
    auto registered = mcp_->Register(runtime_, profile_->settings);
    if (!registered.Succeeded()) co_return registered;
    catalogs = mcp_->Ids();
  }
  if (!profile_) {
    auto agent = runtime_->RegisterAgent({
        .definition = {
            .ref = {.id = kDefaultAgent, .version = 1},
            .display_name = "Ariamist Assistant",
            .instructions = "You are Ariamist, a concise cross-platform AI assistant.",
            .model = model_id, .tools = can_ask ? std::vector<kit::ToolId>{{"ask_user"}} : std::vector<kit::ToolId>{},
            .tool_catalogs = catalogs,
            .capabilities = {kit::Capability::ReadGoal},
        },
    });
    if (!agent.Succeeded()) co_return agent;
  }
  if (profile_) {
    auto registered = folders_->Register(*runtime_, model_id, std::move(catalogs));
    if (!registered.Succeeded()) co_return registered;
    auto presets = RegisterPresets();
    if (!presets.Succeeded()) co_return presets;
  }
  // AgentKit requires selection dialogs to be tool-free. Only independent
  // panel sessions can propose a prompt to their owner.
  if (options_.bind_selection) {
    auto prompt = runtime_->RegisterTool(MainPromptTool());
    if (!prompt.Succeeded()) co_return prompt;
    for (const auto& saved : Models(true)) {
      auto side = runtime_->RegisterAgent({.definition = {
          .ref = {{"ariamist.selection." + saved.ref.id.value}, 1},
          .display_name = "Ariamist",
          .instructions = "Answer the user's questions about the selected material.",
          .model = saved.ref.id,
      }});
      if (!side.Succeeded()) co_return side;
      side_chat_models_.insert(saved.ref.id);
      if (!folders_->ToolCapable(saved.ref)) continue;
      auto panel = runtime_->RegisterAgent({.definition = {
          .ref = {{"ariamist.panel." + saved.ref.id.value}, 1},
          .display_name = "Ariamist",
          .instructions = "You are in a private side chat. Only when asked to send a prompt to the main chat, "
                          "use send_to_main. Send only the requested text. Never assume approval or delivery.",
          .model = saved.ref.id, .tools = {{"send_to_main"}},
      }});
      if (!panel.Succeeded()) co_return panel;
      panel_models_.insert(saved.ref.id);
    }
  }
  if (mcp_) co_await mcp_->Restore();
  if (phase.Get() == Phase::Closing) co_return kit::AgentResult<void>::Success();
  auto started = co_await runtime_->StartAsync();
  if (!started.Succeeded() || phase.Get() == Phase::Closing) co_return started;
  auto projects = co_await LoadProjects();
  if (!projects.Succeeded()) co_return projects;
  auto initial = co_await RestoreAsync();
  if (!initial.Succeeded()) co_return kit::AgentResult<void>::Failure(initial.Error());
  if (phase.Get() != Phase::Closing) {
    auto observed = co_await ObserveDirectoryAsync();
    if (!observed.Succeeded()) co_return observed;
    if (phase.Get() != Phase::Closing) conversation = initial.Value();
  }
  co_return kit::AgentResult<void>::Success();
}

kit::Async<AgentAppState::Chat> AgentAppState::RestoreAsync() {
  std::optional<kit::SessionId> skipped;
#if ARIAMIST_DESKTOP
  if (diagnostics::Enabled() && profile_ && profile_->last &&
      co_await huxerui::RunWorker(diagnostics::ShouldSkip, profile_->last->value)) {
    skipped = profile_->last;
    diagnostics::Action("skip", skipped->value);
  }
#endif
  kit::SessionFilter filter{.include_ephemeral = !profile_};
  std::optional<kit::SessionId> recent;
  std::optional<kit::PageCursor> cursor;
  do {
    auto page = co_await runtime_->Sessions().ListAsync(filter, std::move(cursor));
    if (!page.Succeeded()) co_return kit::AgentResult<Chat>::Failure(page.Error());
    for (const auto& row : page.Value().sessions) {
      if (row.id == skipped) continue;
      if (!recent) recent = row.id;
      if (skipped) co_return co_await OpenAsync(row.id);
      if (profile_ && profile_->last == row.id) co_return co_await OpenAsync(row.id);
    }
    cursor = std::move(page.Value().next);
  } while (cursor && profile_ && profile_->last);
  if (recent) co_return co_await OpenAsync(*recent);
  co_return co_await CreateConversationAsync();
}

kit::Async<AgentAppState::Chat> AgentAppState::CreateConversationAsync(
    std::optional<kit::WorkspaceId> folder, std::optional<kit::AgentId> agent, std::string project, std::string source) {
#if ARIAMIST_DESKTOP
  diagnostics::Action("create");
#endif
  kit::CreateSessionRequest request{
      .options = {.agent = agent.value_or(folder ? WorkspaceAccess::Assistant() : kDefaultAgent),
                  .workspace = folder,
                  .retention = profile_ ? kit::SessionRetention::Stored : kit::SessionRetention::Ephemeral},
  };
  auto command = kit::NewCommandId();
  if (folder) {
    // AgentKit calls the host resolver itself for copies. Resolve an existing
    // selection here, before committing this chat's permanent folder binding.
    kit::WorkspaceRequest lookup{.actor = {.kind = kit::ActionParty::Kind::User, .principal = kDefaultUser},
        .command = command, .choice = kit::WorkspaceChoice{kit::WorkspaceChoice::Kind::Existing, *folder}};
    auto resolver = folders_->Resolver();
    auto resolved = co_await resolver(std::move(lookup));
    if (!resolved.Succeeded()) co_return kit::AgentResult<Chat>::Failure(resolved.Error());
    request.options.workspace = resolved.Value();
  }
  auto created = co_await runtime_->Sessions().CreateAsync(std::move(command), std::move(request));
  if (!created.Succeeded()) co_return kit::AgentResult<Chat>::Failure(created.Error());
  const auto* session = std::get_if<kit::SessionCreated>(&created.Value().outcome);
  if (!session) {
    co_return kit::AgentResult<Chat>::Failure(
        {.code = kit::ErrorCode::InvalidState, .message = "Session creation is awaiting approval.",
         .provider_code = "awaiting_approval"});
  }
  if (folder || !project.empty()) {
    auto tree = projects_;
    if (project.empty()) {
      auto directory = folders_->Lookup(*folder);
      auto path = directory ? directory->path : folder->value;
      project = tree.ForFolder(folder->value, path.substr(path.find_last_of("/\\") + 1));
    }
    tree.Assign(session->session.value, project, folder ? folder->value : "");
    if (auto node = tree.Find(project)) node->collapsed = false;
    auto saved = co_await StoreProjects(std::move(tree));
    if (!saved.Succeeded()) co_return kit::AgentResult<Chat>::Failure(saved.Error());
  }
  co_return co_await OpenAsync(session->session, std::move(source));
}

kit::Async<AgentAppState::Chat> AgentAppState::OpenAsync(kit::SessionId session, std::string source) {
#if ARIAMIST_DESKTOP
  diagnostics::Action("opening", session.value);
#endif
  auto opened = co_await runtime_->Sessions().OpenAsync(session);
  if (!opened.Succeeded()) co_return opened;
  if (profile_ && profile_->last != session) {
    auto saved = co_await profile_->remember(session);
    if (!saved.Succeeded()) co_return kit::AgentResult<Chat>::Failure(saved.Error());
    profile_->last = session;
  }
#if ARIAMIST_DESKTOP
  diagnostics::Action("open", session.value);
#endif
  if (phase.Get() != Phase::Closing && !pending_open_) {
    folder_unavailable = false;
    auto snapshot = opened.Value()->Snapshot();
    const bool preset = snapshot && registered_presets_.contains(snapshot->summary.agent.id);
    if (profile_) {
      if (source.empty() && snapshot && snapshot->origin && snapshot->origin->source_session)
        source = snapshot->origin->source_session->value;
      auto saved = co_await RememberModel(session.value, preset ? presets_.at(snapshot->summary.agent.id).model.value : "",
                                          false, {}, std::move(source));
      if (!saved.Succeeded()) co_return kit::AgentResult<Chat>::Failure(saved.Error());
      if (phase.Get() == Phase::Closing || pending_open_) co_return opened;
    }
    current_preset_.reset();
    if (preset) current_preset_ = snapshot->summary.agent.id;
#if ARIAMIST_DESKTOP
    if (active.Get() != session) StopComputer();
#endif
    active = session;
    RefreshSelection();
  }
  co_return opened;
}

void AgentAppState::NewChat() {
  Switch(std::nullopt);
}

kit::Async<std::shared_ptr<kit::Conversation>> AgentAppState::CreateSideChatAsync(std::string approval_title) {
  using Result = kit::AgentResult<std::shared_ptr<kit::Conversation>>;
  if (phase.Get() != Phase::Ready || !runtime_ || MissingSelection() || !next->model || !side_chat_models_.contains(next->model->id)) {
    co_return Result::Failure({kit::ErrorCode::Unsupported, "Side chat is unavailable for this model."});
  }
  const auto parent = active.Get();
  const auto model = *next->model;
  const bool panel = panel_models_.contains(model.id) && folders_->ToolCapable(model);
  kit::CreateSessionRequest request{
      .options = {.agent = {(panel ? "ariamist.panel." : "ariamist.selection.") + model.id.value},
                  .retention = kit::SessionRetention::Ephemeral},
  };
  auto created = co_await runtime_->Sessions().CreateAsync(kit::NewCommandId(), std::move(request));
  if (!created.Succeeded()) co_return Result::Failure(created.Error());
  const auto* session = std::get_if<kit::SessionCreated>(&created.Value().outcome);
  if (!session) co_return Result::Failure({kit::ErrorCode::InvalidState, "Side chat creation failed."});
  auto opened = co_await runtime_->Sessions().OpenAsync(session->session);
  if (panel && opened.Succeeded()) {
    std::erase_if(side_targets_, [](const auto& entry) { return entry.second.side.expired(); });
    side_targets_[session->session] = {parent, model, opened.Value(), std::move(approval_title)};
  }
  co_return opened;
}

void AgentAppState::Open(kit::SessionId session) {
  if (phase.Get() == Phase::Ready && busy) {
    pending_open_ = std::move(session);
    return;
  }
  Switch(std::move(session));
}

void AgentAppState::Switch(std::optional<kit::SessionId> session) {
  if (phase.Get() != Phase::Ready || busy) return;
#if ARIAMIST_DESKTOP
  if (session != active.Get()) StopComputer();
#endif
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), session = std::move(session)]() -> huxerui::Task<void> {
    auto task = session ? self->OpenAsync(*session) : self->CreateConversationAsync();
    auto opened = co_await std::move(task);
    if (self->phase.Get() == Phase::Ready && !self->pending_open_) {
      if (opened.Succeeded()) self->conversation = opened.Value();
      else self->error = opened.Error();
    }
    self->FinishOperation();
  });
}

bool AgentAppState::RequestClose(std::function<void()> finish) {
  if (phase.Get() == Phase::Closed) return false;
  if (phase.Get() == Phase::Closing) return true;
#if ARIAMIST_DESKTOP
  StopComputer();
#endif
  phase = Phase::Closing;
  schedule_timer_.Cancel();
  if (mcp_) mcp_->Stop();
  CancelTest();
  finish_close_ = std::move(finish);
  directory_.reset();
  pending_open_.reset();
  conversation = nullptr;
  if (!busy) FinishOperation();
  return true;
}

void AgentAppState::FinishOperation() {
  busy = false;
  if (phase.Get() == Phase::Ready && pending_open_) {
    Switch(std::exchange(pending_open_, std::nullopt));
  } else if (phase.Get() == Phase::Closing && !refreshing_ && !writing_layout_) {
    tasks_.Launch([self = shared_from_this()] { return self->CloseAsync(); });
  }
}

huxerui::Task<void> AgentAppState::ReleaseAsync() {
  directory_.reset();
  if (options_.bind_selection) options_.bind_selection({}, {}, {});
  side_chat_models_.clear();
  panel_models_.clear();
  side_targets_.clear();
  current_preset_.reset();
  presets_.clear();
  registered_presets_.clear();
  temporary_keys_.clear();
  inaccessible_keys_.clear();
  if (runtime_) {
    auto closed = co_await runtime_->CloseAsync();
    if (!closed.Succeeded()) error = closed.Error();
    runtime_.reset();
  }
  if (folders_) co_await folders_->ShutdownCommands();
  if (mcp_) co_await mcp_->Close();
  exchange_.reset();
  mcp_.reset();
  images_.reset();
  folders_.reset();
  if (profile_) {
    profile_->store.reset();
    auto closed = co_await profile_->close();
    if (!closed.Succeeded()) error = closed.Error();
    profile_.reset();
  }
}

huxerui::Task<void> AgentAppState::CloseAsync() {
  co_await ReleaseAsync();
  phase = Phase::Closed;
  if (auto finish = std::move(finish_close_)) finish();
}

} // namespace ariamist
