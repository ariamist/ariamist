#include "agent/runtime.h"
#include <algorithm>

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
  if (!folder || !folder->granted || initial->id != folder->id || initial->session != folder->session || initial->model != folder->model)
    co_return Result::Success({});
  co_return result;
}

bool AgentAppState::CanOpenFolder() const {
  return phase.Get() == Phase::Ready && profile_ && folders_ && folders_->Available();
}

std::optional<FolderStatus> AgentAppState::Folder() const {
  (void)settings_revision.Get();
  if (phase.Get() != Phase::Ready || !profile_ || !folders_ || !next->model) return {};
  auto membership = projects_.Of(active->value);
  std::optional<kit::WorkspaceId> id;
  if (!membership.current.empty()) id = kit::WorkspaceId{membership.current};
  if (!id) return {};
  auto dir = folders_->Lookup(*id);
  const auto model = *next->model;
  const bool granted = folders_->Granted(active.Get(), *id, model);
  std::string endpoint;
  for (const auto& saved : profile_->models)
    if (saved.ref == model) endpoint = saved.endpoint.base_url.value_or("");
  return FolderStatus{active.Get(), *id, model, dir ? dir->path : "",
                      dir && !MissingSelection() && !MissingKey() && folders_->Supports(model),
                      granted, !granted && folders_->HasGrant(active.Get(), *id), std::move(endpoint)};
}

void AgentAppState::OpenFolder(std::string path, std::string project, std::string relocate) {
  if (busy || !CanOpenFolder()) return;
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  tasks_.Launch([self = shared_from_this(), path = std::move(path), project, relocate]() -> huxerui::Task<void> {
    auto directory = co_await self->folders_->Inspect(path);
    if (!directory || !self->CanOpenFolder()) {
      self->folder_unavailable = true;
    } else {
      auto id = self->folders_->Identify(*directory);
      auto tree = self->projects_;
      if (!project.empty()) {
        auto p = tree.Find(project);
        std::string alias = "root" + std::to_string(p ? p->roots.size() + 1 : 1);
        if (p) {
          while (std::ranges::any_of(p->roots, [&](const auto& root) { return root.alias == alias; })) alias += "_";
        }
        if (!p || (!relocate.empty() && (id.value != relocate ||
            std::ranges::none_of(p->roots, [&](const auto& root) { return root.folder == relocate; }))) ||
            (relocate.empty() && (!self->folders_->Compatible(*p, *directory) || !tree.Attach(project, id.value, alias)))) {
          self->folder_unavailable = true;
          self->FinishOperation();
          co_return;
        }
      }
      auto key = "workspace/" + id.value;
      auto value = directory->identity + "\n" + directory->path;
      auto saved = co_await self->profile_->set(key, value, false);
      if (!saved.Succeeded()) self->error = saved.Error();
      else if (self->phase.Get() == Phase::Ready) {
        self->profile_->settings[key] = value;
        self->folders_->Bind(id, *directory);
        ++self->settings_revision;
        if (!project.empty()) {
          auto updated = co_await self->StoreProjects(std::move(tree));
          if (!updated.Succeeded()) self->error = updated.Error();
          self->FinishOperation();
          co_return;
        }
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
  folders_->Revoke(current->session, current->id);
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
