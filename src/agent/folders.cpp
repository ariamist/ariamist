#include "agent/runtime.h"

#if ARIAMIST_USE_MODULES
import ariamist.workspace;
import ariamist.storage;
#else
#include "workspace/access.h"
#include "storage/profile.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

kit::Async<std::vector<kit::SkillSummary>> AgentAppState::ListSkills() {
  using Result = kit::AgentResult<std::vector<kit::SkillSummary>>;
  const auto initial = Folder();
  if (UsingPreset() || !initial || !initial->granted || !runtime_) co_return Result::Success({});
  // AgentKit's user catalog query omits actor.session from SkillSourceRequest.
  // Supply the authorized session explicitly so two chats cannot share a folder grant.
  kit::SkillSourceRequest query{
      .actor = {.kind = kit::ActionParty::Kind::User, .principal = {"local-user"}, .session = initial->session},
      .agent = {WorkspaceAccess::Assistant(), 1}, .workspace = initial->id};
  auto result = co_await folders_->ListAsync(std::move(query));
  auto folder = Folder();
  if (!folder || !folder->granted || initial->session != folder->session || initial->model != folder->model)
    co_return Result::Success({});
  co_return result;
}

bool AgentAppState::CanOpenFolder() const {
  return phase.Get() == Phase::Ready && profile_ && folders_ && folders_->Available();
}

std::optional<FolderStatus> AgentAppState::Folder() const {
  (void)settings_revision.Get();
  if (phase.Get() != Phase::Ready || !profile_ || !folders_ || !next->model) return {};
  std::optional<kit::WorkspaceId> id;
  for (const auto& row : sessions.Get()) if (row.id == active.Get()) id = row.workspace;
  if (!id && conversation.Get()) {
    const auto snapshot = conversation.Get()->Snapshot();
    if (snapshot && snapshot->summary.id == active.Get()) id = snapshot->summary.workspace;
  }
  if (!id) return {};
  auto dir = folders_->Lookup(*id);
  const auto model = *next->model;
  const bool granted = folders_->Granted(active.Get(), *id, model);
  std::string endpoint;
  for (const auto& saved : profile_->models)
    if (saved.ref == model) endpoint = saved.endpoint.base_url.value_or("");
  return FolderStatus{active.Get(), *id, model, dir ? dir->path : "",
                      dir && !MissingSelection() && !MissingKey() && folders_->Supports(model),
                      granted, !granted && folders_->HasGrant(active.Get()), std::move(endpoint)};
}

void AgentAppState::OpenFolder(std::string path) {
  if (busy || !CanOpenFolder()) return;
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  tasks_.Launch([self = shared_from_this(), path = std::move(path)]() -> huxerui::Task<void> {
    auto directory = co_await self->folders_->Inspect(path);
    if (!directory || !self->CanOpenFolder()) {
      self->folder_unavailable = true;
    } else {
      auto id = self->folders_->Identify(*directory);
      auto key = "workspace/" + id.value;
      auto value = directory->identity + "\n" + directory->path;
      auto saved = co_await self->profile_->set(key, value, false);
      if (!saved.Succeeded()) self->error = saved.Error();
      else if (self->phase.Get() == Phase::Ready) {
        self->profile_->settings[key] = value;
        self->folders_->Bind(id, *directory);
        ++self->settings_revision;
        auto chat = co_await self->CreateConversationAsync(id);
        if (!chat.Succeeded()) self->error = chat.Error();
        else if (self->phase.Get() == Phase::Ready && !self->pending_open_) self->conversation = chat.Value();
      }
    }
    self->FinishOperation();
  });
}

void AgentAppState::SetFolderRead(FolderStatus expected, bool allow) {
  auto current = Folder();
  if (busy || !current || current->session != expected.session || current->id != expected.id ||
      current->model != expected.model || current->path != expected.path || (allow && !current->supported)) return;
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  folders_->Revoke(current->session);
  ++settings_revision;
  tasks_.Launch([self = shared_from_this(), expected, allow]() -> huxerui::Task<void> {
    if (allow && !(co_await self->folders_->Allow(expected.session, expected.id, expected.model)))
      self->folder_unavailable = true;
    auto result = co_await self->runtime_->RefreshAccessAsync();
    if (!result.Succeeded()) {
      self->folders_->Revoke(expected.session);
      self->error = result.Error();
    }
    ++self->settings_revision;
    self->FinishOperation();
  });
}

void AgentAppState::ForgetFolder(FolderStatus expected) {
  auto current = Folder();
  if (busy || !current || current->session != expected.session || current->id != expected.id ||
      current->path != expected.path) return;
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  folders_->Forget(expected.id);
  ++settings_revision;
  tasks_.Launch([self = shared_from_this(), id = expected.id]() -> huxerui::Task<void> {
    auto key = "workspace/" + id.value;
    auto saved = co_await self->profile_->set(key, "", false);
    if (saved.Succeeded()) self->profile_->settings[key] = "";
    else self->error = saved.Error();
    auto result = co_await self->runtime_->RefreshAccessAsync();
    if (!result.Succeeded()) self->error = result.Error();
    self->FinishOperation();
  });
}

} // namespace ariamist
