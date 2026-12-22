#include "agent/runtime.h"
#include <limits>

#if ARIAMIST_USE_MODULES
import ariamist.storage;
import ariamist.workspace;
#else
#include "storage/profile.h"
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
constexpr auto key = "project_tree/v1";
using Result = kit::AgentResult<void>;
const kit::AgentError invalid{.code = kit::ErrorCode::InvalidArgument, .message = "Invalid project, folder alias or hierarchy.",
                              .provider_code = "project_invalid"};
}

kit::Async<void> AgentAppState::LoadProjects() {
  projects_ = {};
  if (!profile_) co_return Result::Success();
  if (auto it = profile_->settings.find(key); it != profile_->settings.end()) {
    auto tree = ProjectTree::Decode(it->second);
    if (!tree) co_return Result::Failure(invalid);
    projects_ = std::move(*tree);
    folders_->Sync(projects_);
    co_return Result::Success();
  }
  ProjectTree tree;
  std::optional<kit::PageCursor> cursor;
  do {
    auto page = co_await runtime_->Sessions().ListAsync({.include_archived = true}, std::move(cursor));
    if (!page.Succeeded()) co_return Result::Failure(page.Error());
    for (const auto& row : page.Value().sessions) {
      if (!row.workspace) continue;
      auto dir = folders_->Lookup(*row.workspace);
      auto name = dir ? dir->path.substr(dir->path.find_last_of("/\\") + 1) : row.workspace->value;
      auto project = tree.ForFolder(row.workspace->value, name);
      tree.Assign(row.id.value, project, row.workspace->value);
    }
    cursor = std::move(page.Value().next);
  } while (cursor);
  // One SQLite upsert / IndexedDB transaction publishes the entire migration.
  co_return co_await StoreProjects(std::move(tree));
}

kit::Async<void> AgentAppState::StoreProjects(ProjectTree tree) {
  if (!tree.Valid()) co_return Result::Failure(invalid);
  if (profile_) {
    auto data = tree.Encode();
    auto result = co_await profile_->set(key, data, false);
    if (!result.Succeeded()) co_return result;
    profile_->settings[key] = std::move(data);
  }
  projects_ = std::move(tree);
  folders_->Sync(projects_);
  ++settings_revision;
  co_return Result::Success();
}

void AgentAppState::SaveProjects(ProjectTree tree) {
  if (busy || phase.Get() != Phase::Ready || projects_ == tree) return;
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), tree = std::move(tree)]() mutable -> huxerui::Task<void> {
    std::set<std::string> changed;
    for (auto source : {&self->projects_, &tree})
      for (const auto& [session, entry] : source->chats)
        if (self->projects_.Of(session).project != tree.Of(session).project) changed.insert(session);
    for (const auto& id : changed) {
      auto opened = co_await self->runtime_->Sessions().OpenAsync({id});
      auto snapshot = opened.Succeeded() ? opened.Value()->Snapshot() : nullptr;
      if (!snapshot || snapshot->summary.active_run || snapshot->summary.pending_interactions ||
          snapshot->summary.queued_inputs) {
        self->error = kit::AgentError{.code = kit::ErrorCode::InvalidState, .message = "Finish pending work before moving this chat.",
                                      .provider_code = "project_busy"};
        self->FinishOperation();
        co_return;
      }
      if (auto it = tree.chats.find(id); it != tree.chats.end())
        it->second.anchor = snapshot->summary.workspace.value_or(kit::WorkspaceId{}).value;
    }
    auto saved = co_await self->StoreProjects(std::move(tree));
    if (!saved.Succeeded()) self->error = saved.Error();
    else {
      auto result = co_await self->runtime_->RefreshAccessAsync();
      if (!result.Succeeded()) self->error = result.Error();
    }
    self->FinishOperation();
  });
}

void AgentAppState::NewProjectChat(std::string project) {
  auto p = projects_.Find(project);
  if (busy || phase.Get() != Phase::Ready || !p || p->group) return;
  busy = true;
  error = std::nullopt;
  std::optional<kit::WorkspaceId> root;
  if (CanOpenFolder() && !p->roots.empty() && folders_->Lookup({p->roots.front().folder}))
    root = kit::WorkspaceId{p->roots.front().folder};
  tasks_.Launch([self = shared_from_this(), project, root]() -> huxerui::Task<void> {
    auto chat = co_await self->CreateConversationAsync(root, {}, project);
    if (!chat.Succeeded()) self->error = chat.Error();
    else if (self->phase.Get() == Phase::Ready && !self->pending_open_) self->conversation = chat.Value();
    self->FinishOperation();
  });
}

std::string AgentAppState::RulePreview() const {
  (void)settings_revision.Get();
  return folders_ && next->model ? folders_->PreviewText(active.Get(), *next->model) : "";
}

void AgentAppState::PreviewRules(std::string targets) {
  if (busy || phase.Get() != Phase::Ready || !next->model) return;
  busy = true;
  tasks_.Launch([self = shared_from_this(), targets]() -> huxerui::Task<void> {
    co_await self->folders_->Preview(self->active.Get(), *self->next->model, targets);
    ++self->settings_revision;
    self->FinishOperation();
  });
}

void AgentAppState::LoadDirectory() {
  if (directory_limit_ == std::numeric_limits<std::size_t>::max() || phase.Get() != Phase::Ready) return;
  directory_limit_ = std::numeric_limits<std::size_t>::max();
  RefreshDirectory();
}
} // namespace ariamist
