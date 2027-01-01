#include "workspace/access.h"
#include <huxerui/resource.h>

namespace ariamist {
namespace kit = huxerui::agentkit;

namespace {
const kit::AgentError stale{.code = kit::ErrorCode::Conflict, .message = "The selected skill changed. Select it again.",
                            .provider_code = "skill_changed"};
const kit::AgentError denied{kit::ErrorCode::PermissionDenied, "Skill access has expired."};
}

kit::SkillSourceId WorkspaceAccess::SkillSourceId() { return {"workspace.skills"}; }

huxerui::Task<std::vector<SkillFiles>> WorkspaceAccess::ReadSkills(kit::SkillSourceRequest request,
                                                                   std::string id) {
  using List = std::vector<SkillFiles>;
  const auto& actor = request.actor;
  if (!Available() || !backend_.skills || !actor.session || actor.principal.value != "local-user" ||
      request.agent.version != 1) co_return List{};
  // The picker uses an unbound query for personal packages. Runs may have a workspace
  // binding even when the user selected a personal package.
  if (id.starts_with(PersonalPrefix) || (id.empty() && !actor.run && !request.workspace)) {
    if (!personal_root_ || (request.agent.id != Assistant() && request.agent.id.value != "ariamist.assistant"))
      co_return List{};
    if (!id.empty()) {
      id.erase(0, PersonalPrefix.size());
      if (id.empty() || id.contains('/') || !ValidPath(id)) co_return List{};
    }
    auto entries = co_await huxerui::RunWorker(backend_.skills, *personal_root_, std::move(id),
                                               request.stop, std::stop_token{});
    if (request.stop.stop_requested() || !Available()) co_return List{};
    if (actor.run && skill_enabled_)
      std::erase_if(entries, [&](const auto& entry) { return !skill_enabled_({}, entry.name); });
    co_return entries;
  }
  if (!request.workspace || request.agent.id != Assistant() || !grants_.contains(*actor.session))
    co_return List{};
  const auto grant = grants_.at(*actor.session);
  auto folder = Lookup(*request.workspace);
  if (!folder || !Granted(*actor.session, *request.workspace, grant.model)) co_return List{};
  auto entries = co_await huxerui::RunWorker(backend_.skills, *folder, std::move(id),
                                             request.stop, grant.revocation.get_token());
  if (request.stop.stop_requested() || grant.revocation.stop_requested() ||
      !Granted(*actor.session, *request.workspace, grant.model)) co_return List{};
  // Recheck after I/O so a disabled package cannot be activated or read by an old run.
  if (actor.run && skill_enabled_)
    std::erase_if(entries, [&](const auto& entry) { return !skill_enabled_(*request.workspace, entry.name); });
  co_return entries;
}

huxerui::Task<std::vector<SkillFiles>> WorkspaceAccess::InspectSkills(kit::SkillSourceRequest request) {
  if (request.actor.run || request.actor.kind != kit::ActionParty::Kind::User)
    co_return std::vector<SkillFiles>{};
  co_return co_await ReadSkills(std::move(request), {});
}

kit::Async<std::vector<kit::SkillSummary>> WorkspaceAccess::ListAsync(kit::SkillSourceRequest request) {
  // Discovery is for the user's picker. Only the explicitly selected package goes to the model.
  std::vector<kit::SkillSummary> catalog;
  auto entries = co_await InspectSkills(request);
  for (const auto& entry : entries) {
    if (skill_enabled_ && !skill_enabled_(request.workspace.value_or(WorkspaceId{}), entry.name)) continue;
    auto id = request.workspace ? entry.name : std::string(PersonalPrefix) + entry.name;
    catalog.push_back({{SkillSourceId(), {id}, entry.version}, entry.name,
                       "skills/" + entry.name + "/SKILL.md"});
  }
  co_return kit::AgentResult<std::vector<kit::SkillSummary>>::Success(std::move(catalog));
}

kit::Async<kit::SkillPackage> WorkspaceAccess::LoadAsync(kit::SkillSourceRequest request, kit::SkillRef ref) {
  using Result = kit::AgentResult<kit::SkillPackage>;
  if (ref.source != SkillSourceId() || !request.actor.run || ref.id.value.empty()) co_return Result::Failure(denied);
  auto entries = co_await ReadSkills(std::move(request), ref.id.value);
  if (entries.size() != 1 || entries.front().version != ref.version) co_return Result::Failure(stale);
  auto& files = entries.front();
  kit::SkillPackage package{ref, std::move(files.instructions), {}};
  for (const auto& [name, contents] : files.resources)
    package.resources.push_back({name, name.ends_with(".md") ? "text/markdown" : "text/plain", contents.size()});
  co_return Result::Success(std::move(package));
}

kit::Async<huxerui::AsyncInputStream> WorkspaceAccess::OpenResourceAsync(
    kit::SkillSourceRequest request, kit::SkillRef ref, std::string path) {
  using Result = kit::AgentResult<huxerui::AsyncInputStream>;
  if (ref.source != SkillSourceId() || !request.actor.run || ref.id.value.empty() || !ValidPath(path))
    co_return Result::Failure(denied);
  auto entries = co_await ReadSkills(std::move(request), ref.id.value);
  if (entries.size() != 1 || entries.front().version != ref.version) co_return Result::Failure(stale);
  const auto& resources = entries.front().resources;
  auto file = resources.find(path);
  if (file == resources.end()) co_return Result::Failure(denied);
  auto asset = huxerui::RawAsset::CopyBytes(std::as_bytes(std::span(file->second)), "text/plain");
  co_return Result::Success(co_await asset.OpenReadAsync());
}
} // namespace ariamist
