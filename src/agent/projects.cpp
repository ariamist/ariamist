#include "agent/runtime.h"
#include <algorithm>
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

kit::Async<void> AgentAppState::StoreProjects(ProjectTree tree, std::map<std::string, std::string> settings) {
  if (!tree.Valid()) co_return Result::Failure(invalid);
  if (profile_) {
    settings[key] = tree.Encode();
    auto result = co_await profile_->set_many(settings);
    if (!result.Succeeded()) co_return result;
    for (auto& [name, value] : settings) profile_->settings[name] = std::move(value);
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

void AgentAppState::CreateProject(std::string parent, std::string name, std::vector<ProjectFolder> folders) {
  if (busy || phase.Get() != Phase::Ready) return;
  auto tree = projects_;
  const auto project = tree.Add(std::move(parent), std::move(name), false);
  if (project.empty()) {
    error = invalid;
    return;
  }
  SaveProjectFolders(std::move(tree), project, std::move(folders), true);
}

std::string AgentAppState::ProjectFolderPath(const ProjectRoot& root) const {
  auto directory = folders_->Lookup({root.folder});
  return directory ? directory->path : root.folder;
}

void AgentAppState::EditProject(std::string project, std::string name, std::vector<ProjectFolder> folders) {
  if (busy || phase.Get() != Phase::Ready) return;
  auto tree = projects_;
  auto node = tree.Find(project);
  if (!node || node->group) return;
  node->name = std::move(name);
  if (!tree.Valid()) {
    error = invalid;
    return;
  }
  SaveProjectFolders(std::move(tree), std::move(project), std::move(folders), false);
}

void AgentAppState::SaveProjectFolders(ProjectTree tree, std::string project, std::vector<ProjectFolder> folders,
                                       bool creating) {
  // Existing links keep their identity and trust even when the volume is offline.
  std::map<std::string, std::string> existing;
  for (const auto& root : tree.Find(project)->roots) existing.emplace(ProjectFolderPath(root), root.folder);
  std::vector<std::string> ordered;
  for (const auto& folder : folders) {
    auto retained = existing.find(folder.path);
    ordered.push_back(retained == existing.end() ? std::string{} : retained->second);
  }
  if (std::ranges::none_of(ordered, &std::string::empty)) {
    if (!tree.SetFolders(project, ordered)) error = invalid;
    else SaveProjects(std::move(tree));
    return;
  }
  if (!CanOpenFolder()) {
    folder_unavailable = true;
    return;
  }
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  tasks_.Launch([self = shared_from_this(), tree = std::move(tree), project, creating,
                 folders = std::move(folders), ordered = std::move(ordered)]() mutable -> huxerui::Task<void> {
    std::vector<Directory> checked;
    std::map<std::string, std::string> settings;
    std::map<std::string, Directory> additions;
    for (std::size_t i = 0; i < folders.size(); ++i) {
      auto& id = ordered[i];
      const auto& folder = folders[i];
      std::optional<Directory> directory;
      if (id.empty()) directory = co_await self->folders_->Inspect(folder.path);
      else {
        directory = self->folders_->Lookup({id});
        if (!directory) continue;
      }
      if (!directory || !self->CanOpenFolder() || std::ranges::any_of(checked, [&](const auto& root) {
            return root.identity == directory->identity || WorkspaceAccess::PathsOverlap(root.path, directory->path);
          })) {
        self->folder_unavailable = true;
        self->FinishOperation();
        co_return;
      }
      if (id.empty()) {
        id = self->folders_->Identify(*directory).value;
        settings["workspace/" + id] = directory->identity + "\n" + directory->path;
        settings["folder_trust/" + id] = folder.trusted ? "trusted" : "untrusted";
        additions.emplace(id, *directory);
      }
      checked.push_back(std::move(*directory));
    }
    if (!tree.SetFolders(project, ordered)) {
      self->error = invalid;
      self->FinishOperation();
      co_return;
    }
    auto stored = co_await self->StoreProjects(std::move(tree), std::move(settings));
    if (!stored.Succeeded()) {
      self->error = stored.Error();
      self->FinishOperation();
      co_return;
    }
    for (auto& [root, directory] : additions) self->folders_->Bind({root}, std::move(directory));
    if (!creating) {
      auto refreshed = co_await self->runtime_->RefreshAccessAsync();
      if (!refreshed.Succeeded()) self->error = refreshed.Error();
      self->FinishOperation();
      co_return;
    }
    const kit::WorkspaceId id{ordered.front()};
    auto chat = co_await self->CreateConversationAsync(id, {}, project);
    if (!chat.Succeeded()) self->error = chat.Error();
    else if (self->phase.Get() == Phase::Ready && !self->pending_open_) {
      self->conversation = chat.Value();
      if (folders.front().trusted && !self->MissingSelection() && !self->MissingKey() &&
          self->next->model && self->folders_->Supports(*self->next->model)) {
        const auto session = self->active.Get();
        self->manually_revoked_.erase({session, id});
        if (co_await self->folders_->Allow(session, id, *self->next->model)) {
          auto refreshed = co_await self->runtime_->RefreshAccessAsync();
          if (!refreshed.Succeeded()) self->error = refreshed.Error();
        }
        ++self->settings_revision;
      }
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
