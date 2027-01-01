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

namespace {
std::string SkillKey(const kit::WorkspaceId& folder, const std::string& name) {
  if (folder.value.empty()) return "disabled_personal_skill/" + name;
  return "disabled_skill/" + folder.value + "/" + name;
}

bool SameGrant(const FolderStatus& expected, const std::optional<FolderStatus>& current) {
  return current && expected.granted && current->granted && expected.id == current->id &&
         expected.session == current->session && expected.model == current->model;
}

kit::SkillSourceRequest SkillQuery(kit::SessionId session, const std::optional<FolderStatus>& folder) {
  // AgentKit's user catalog query omits actor.session. Never share grants across chats.
  return {.actor = {.kind = kit::ActionParty::Kind::User, .principal = {"local-user"}, .session = std::move(session)},
          .agent = {WorkspaceAccess::Assistant(), 1}, .workspace = folder ? std::optional{folder->id} : std::nullopt};
}
} // namespace

bool AgentAppState::SkillEnabled(const kit::WorkspaceId& folder, const std::string& name) const {
  return Preference(SkillKey(folder, name)) != "1";
}

std::optional<huxerui::File> AgentAppState::PersonalSkillDirectory() const {
  if (!CanOpenFolder() || !folders_->PersonalSkillRoot()) return {};
  return huxerui::File(folders_->PersonalSkillRoot()->path).Child("skills");
}

bool AgentAppState::CanUsePersonalSkills() const {
  return !UsingPreset() && PersonalSkillDirectory() && next->model && folders_->Supports(*next->model) &&
         !MissingSelection() && !MissingKey();
}

void AgentAppState::SetSkillEnabled(const std::optional<FolderStatus>& expected, const std::string& name, bool enabled) {
  if (UsingPreset() || (expected ? !SameGrant(*expected, Folder()) : !PersonalSkillDirectory()) ||
      name.contains('/') || !WorkspaceAccess::ValidPath(name)) return;
  const auto scope = expected ? expected->id : kit::WorkspaceId{};
  if (SkillEnabled(scope, name) != enabled) StoreSetting(SkillKey(scope, name), enabled ? "0" : "1");
}

huxerui::Task<std::vector<SkillFiles>> AgentAppState::InspectSkills(bool personal) {
  const auto initial = personal ? std::nullopt : Folder();
  auto folders = folders_;
  const auto session = active.Get();
  if (UsingPreset() || !runtime_ || (personal ? !PersonalSkillDirectory() : !initial || !initial->granted))
    co_return std::vector<SkillFiles>{};
  auto entries = co_await folders->InspectSkills(SkillQuery(session, initial));
  if (folders != folders_ || UsingPreset() || session != active.Get() || (initial && !SameGrant(*initial, Folder())))
    co_return std::vector<SkillFiles>{};
  co_return entries;
}

kit::Async<std::vector<kit::SkillSummary>> AgentAppState::ListSkills() {
  using Result = kit::AgentResult<std::vector<kit::SkillSummary>>;
  if (UsingPreset() || !runtime_) co_return Result::Success({});
  const auto session = active.Get();
  const auto model = next->model;
  const auto initial = Folder();
  auto folders = folders_;
  auto result = Result::Success({});
  if (CanUsePersonalSkills()) result = co_await folders->ListAsync(SkillQuery(session, {}));
  if (initial && initial->granted) {
    auto local = co_await folders->ListAsync(SkillQuery(session, initial));
    if (!local.Succeeded()) co_return local;
    if (!SameGrant(*initial, Folder())) co_return Result::Success({});
    if (result.Succeeded()) result.Value().insert(result.Value().end(), local.Value().begin(), local.Value().end());
  }
  if (folders != folders_ || UsingPreset() || session != active.Get() || model != next->model)
    co_return Result::Success({});
  co_return result;
}

huxerui::Task<std::optional<ShellLog>> AgentAppState::CommandLog(kit::SessionId session, std::string call) const {
  auto folders = folders_;
  if (!folders || session != active.Get()) co_return std::nullopt;
  auto result = co_await folders->CommandLog(session, std::move(call));
  if (session != active.Get() || folders != folders_) co_return std::nullopt;
  co_return result;
}

std::vector<std::string> AgentAppState::BackgroundCommands() const {
  return folders_ ? folders_->BackgroundCommands(active.Get()) : std::vector<std::string>{};
}

void AgentAppState::StopCommand(const kit::SessionId& session, const std::string& call) {
  if (folders_ && session == active.Get()) folders_->StopCommand(session, call);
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

std::vector<FolderAccess> AgentAppState::Folders() const {
  (void)settings_revision.Get();
  std::vector<FolderAccess> result;
  if (phase.Get() != Phase::Ready || !folders_ || !next->model) return result;
  const auto session = active.Get();
  const auto member = projects_.Of(active->value);
  if (auto project = projects_.Find(member.project)) {
    for (const auto& root : project->roots) {
      auto directory = folders_->Lookup({root.folder});
      result.push_back({root.folder, directory ? directory->path : root.folder,
                        folders_->Granted(session, {root.folder}, *next->model)});
    }
  }
  if (result.empty()) {
    if (auto folder = Folder(); folder && !folder->path.empty())
      result.push_back({folder->id.value, folder->path, folder->granted});
  }
  return result;
}

kit::Async<std::vector<FileEntry>> AgentAppState::ListFilesAsync(std::string path) {
  using Result = kit::AgentResult<std::vector<FileEntry>>;
  const auto folder = Folder();
  if (!folder || !folder->granted || !folders_ || (!path.empty() && !WorkspaceAccess::ValidPath(path)))
    co_return Result::Failure({kit::ErrorCode::PermissionDenied, "Folder access is required to browse files."});
  auto entries = co_await folders_->List(folder->session, folder->id, folder->model, std::move(path));
  if (!entries) co_return Result::Failure({kit::ErrorCode::NotFound, "Cannot read this directory."});
  std::vector<FileEntry> result;
  result.reserve(entries->size());
  for (auto& entry : *entries) result.push_back({std::move(entry.name), entry.directory});
  co_return Result::Success(std::move(result));
}

#if ARIAMIST_DESKTOP
huxerui::Task<std::optional<FileSnapshot>> AgentAppState::OpenOfficeAsync(FolderStatus folder, std::string path) {
  if (!folders_ || !SameGrant(folder, Folder())) co_return std::nullopt;
  auto file = co_await folders_->OpenOffice(folder.session, folder.id, folder.model, std::move(path));
  if (!SameGrant(folder, Folder())) co_return std::nullopt;
  co_return file;
}

kit::Async<std::string> AgentAppState::SaveOfficeAsync(FolderStatus folder, Replacement patch) {
  if (!folders_ || !SameGrant(folder, Folder()))
    co_return kit::AgentResult<std::string>::Failure({kit::ErrorCode::PermissionDenied, "Folder access expired."});
  co_return co_await folders_->SaveOffice(folder.session, folder.id, folder.model, std::move(patch));
}
#endif

kit::Async<std::string> AgentAppState::ReadFileAsync(std::string path) {
  using Result = kit::AgentResult<std::string>;
  const auto folder = Folder();
  if (!folder || !folder->granted || !folders_ || path.empty() || !WorkspaceAccess::ValidPath(path))
    co_return Result::Failure({kit::ErrorCode::PermissionDenied, "Folder access is required to preview files."});
  auto text = co_await folders_->ReadPreview(folder->session, folder->id, folder->model, std::move(path));
  if (!text) co_return Result::Failure({kit::ErrorCode::Unsupported, "Cannot preview this file."});
  co_return Result::Success(std::move(*text));
}

void AgentAppState::OpenFolder(std::string path, std::string project, std::string relocate,
                               std::optional<bool> trust, std::optional<kit::SessionId> attach_to) {
  if (busy || !CanOpenFolder()) return;
  if (attach_to && (*attach_to != active.Get() || projects_.Of(attach_to->value).project != project ||
                    !trust.has_value() || !relocate.empty())) return;
  busy = true;
  error = std::nullopt;
  folder_unavailable = false;
  tasks_.Launch([self = shared_from_this(), path = std::move(path), project, relocate, trust, attach_to]() mutable -> huxerui::Task<void> {
    auto directory = co_await self->folders_->Inspect(path);
    if (!directory || !self->CanOpenFolder()) {
      self->folder_unavailable = true;
    } else {
      auto id = self->folders_->Identify(*directory);
      auto tree = self->projects_;
      if (attach_to && project.empty()) {
        // An ordinary chat keeps its original AgentKit workspace identity. Only its
        // project membership changes, just as when moving a chat into a project.
        auto chat = self->conversation.Get();
        auto snapshot = chat ? chat->Snapshot() : nullptr;
        if (!snapshot || snapshot->summary.id != *attach_to || snapshot->summary.active_run ||
            snapshot->summary.pending_interactions || snapshot->summary.queued_inputs) {
          self->error = kit::AgentError{.code = kit::ErrorCode::InvalidState,
              .message = "Finish pending work before attaching a folder.", .provider_code = "project_busy"};
          self->FinishOperation();
          co_return;
        }
        auto name = path.substr(path.find_last_of("/\\") + 1);
        project = tree.Add({}, name, false);
        if (project.empty()) project = tree.Add({}, id.value, false);
        if (project.empty()) {
          self->folder_unavailable = true;
          self->FinishOperation();
          co_return;
        }
        tree.Assign(attach_to->value, project, snapshot->summary.workspace.value_or(kit::WorkspaceId{}).value);
      }
      if (!project.empty()) {
        auto p = tree.Find(project);
        std::string alias = p && p->roots.empty() ? "main" : "root" + std::to_string(p ? p->roots.size() + 1 : 1);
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
      if (saved.Succeeded() && trust.has_value()) {
        const auto trust_key = "folder_trust/" + id.value;
        const std::string trust_value = *trust ? "trusted" : "untrusted";
        auto trust_saved = co_await self->profile_->set(trust_key, trust_value, false);
        if (trust_saved.Succeeded()) self->profile_->settings[trust_key] = trust_value;
        else saved = std::move(trust_saved);
      }
      if (!saved.Succeeded()) self->error = saved.Error();
      else if (self->phase.Get() == Phase::Ready) {
        self->profile_->settings[key] = value;
        self->folders_->Bind(id, *directory);
        ++self->settings_revision;
        if (!project.empty()) {
          auto updated = co_await self->StoreProjects(std::move(tree));
          if (!updated.Succeeded()) self->error = updated.Error();
          else if (trust.value_or(false) && !self->MissingSelection() && !self->MissingKey() &&
                   self->next->model && self->folders_->Supports(*self->next->model) &&
                   self->projects_.Of(self->active->value).current == id.value) {
            self->manually_revoked_.erase({self->active.Get(), id});
            if (co_await self->folders_->Allow(self->active.Get(), id, *self->next->model)) {
              auto refreshed = co_await self->runtime_->RefreshAccessAsync();
              if (!refreshed.Succeeded()) self->error = refreshed.Error();
            }
            ++self->settings_revision;
          }
          self->FinishOperation();
          co_return;
        }
        auto chat = co_await self->CreateConversationAsync(id);
        if (!chat.Succeeded()) self->error = chat.Error();
        else if (self->phase.Get() == Phase::Ready && !self->pending_open_) {
          self->conversation = chat.Value();
          if (trust.value_or(false) && !self->MissingSelection() && !self->MissingKey() &&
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
  if (allow) manually_revoked_.erase({expected.session, expected.id});
  else manually_revoked_.insert({expected.session, expected.id});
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

bool AgentAppState::FolderTrusted(const kit::WorkspaceId& id) const {
  if (!profile_) return false;
  const auto it = profile_->settings.find("folder_trust/" + id.value);
  return it == profile_->settings.end() || it->second != "untrusted";
}

void AgentAppState::AutoGrantFolder() {
  if (busy || phase.Get() != Phase::Ready || !profile_ || !folders_) return;
  auto folder = Folder();
  if (!folder || folder->path.empty() || !folder->supported || folder->granted || folder->other_grant) return;
  if (!FolderTrusted(folder->id) || manually_revoked_.contains({folder->session, folder->id})) return;
  SetFolderRead(*folder, true);
}

SessionApproval AgentAppState::ApprovalMode() const {
  (void)settings_revision.Get();
  return folders_ ? folders_->Approval(active.Get()) : SessionApproval::Ask;
}

void AgentAppState::SetApprovalMode(SessionApproval mode) {
  if (!folders_ || phase.Get() != Phase::Ready) return;
  folders_->SetApproval(active.Get(), mode);
  ++settings_revision;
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
