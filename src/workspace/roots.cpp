#include "workspace/access.h"
#include <algorithm>
#include <cctype>

namespace ariamist {
namespace kit = huxerui::agentkit;

bool WorkspaceAccess::HasGrant(const SessionId& session, const WorkspaceId& id) const {
  auto it = grants_.find(session);
  return it != grants_.end() && std::ranges::any_of(it->second.roots, [&](const auto& root) { return root.second == id; });
}

bool WorkspaceAccess::Anchored(const SessionId& session, std::optional<WorkspaceId> anchor, const Model& model) const {
  auto it = grants_.find(session);
  return it != grants_.end() && it->second.anchor == anchor && Granted(session, it->second.workspace, model);
}

std::optional<WorkspaceAccess::Grant> WorkspaceAccess::Resolve(const SessionId& session, const std::string& alias) const {
  if (!HasGrant(session)) return {};
  auto grant = grants_.at(session);
  if (alias.empty()) {
    if (grant.roots.size() != 1) return {};
    if (projects_.chats.contains(session.value) && projects_.Of(session.value).current.empty()) return {};
  } else {
    auto root = grant.roots.find(alias);
    if (root == grant.roots.end()) return {};
    grant.workspace = root->second;
  }
  if (!Granted(session, grant.workspace, grant.model)) return {};
  return grant;
}

void WorkspaceAccess::Revoke(const SessionId& session, const WorkspaceId& id) {
  if (!HasGrant(session, id)) return;
  previews_.erase(session);
  auto& grant = grants_.at(session);
  std::erase_if(grant.roots, [&](const auto& r) { return r.second == id; });
  if (grant.roots.empty()) return Revoke(session);
  // Invalidate all in-flight plans on a scope change, keeping other roots available to new runs.
  grant.revocation.request_stop();
  grant.revocation = std::stop_source{};
  grant.nonce = kit::NewCommandId().value;
  grant.workspace = grant.roots.begin()->second;
}

void WorkspaceAccess::ModelChanged(const SessionId& session, const Model& model) {
  if (!HasGrant(session)) return;
  auto& grant = grants_.at(session);
  if (grant.model == model) return;
  previews_.erase(session);
  // Keep the old model's access visible for revocation but invalidate all previous plans.
  grant.revocation.request_stop();
  grant.revocation = std::stop_source{};
  grant.nonce = kit::NewCommandId().value;
}

void WorkspaceAccess::Sync(const ProjectTree& projects) {
  std::vector<std::pair<SessionId, WorkspaceId>> expired;
  for (const auto& [session, grant] : grants_) {
    auto member = projects.Of(session.value);
    auto project = projects.Find(member.project);
    for (const auto& [alias, id] : grant.roots) {
      if (!project || projects_.Of(session.value).project != member.project ||
          std::ranges::none_of(project->roots, [&](const auto& root) { return root.folder == id.value && root.alias == alias; }))
        expired.emplace_back(session, id);
    }
  }
  for (const auto& [session, id] : expired) Revoke(session, id);
  previews_.clear();
  projects_ = projects;
}

bool WorkspaceAccess::PathsOverlap(const std::string& first, const std::string& second) {
  auto prefix = [](std::string path) {
    std::ranges::replace(path, '\\', '/');
#if defined(_WIN32) || defined(__APPLE__)
    for (char& c : path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
    if (!path.ends_with('/')) path += '/';
    return path;
  };
  const auto path = prefix(first);
  const auto other = prefix(second);
  return path.starts_with(other) || other.starts_with(path);
}

bool WorkspaceAccess::Compatible(const ProjectNode& project, const Directory& directory) const {
  for (const auto& root : project.roots) {
    auto dir = Lookup({root.folder});
    if (!dir || dir->identity == directory.identity) continue;
    if (PathsOverlap(directory.path, dir->path)) return false;
  }
  return true;
}
} // namespace ariamist
