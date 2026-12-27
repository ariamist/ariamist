#include "agent/runtime.h"

#include <algorithm>
#include <set>

#if ARIAMIST_USE_MODULES
import ariamist.storage;
import ariamist.mcp;
#else
#include "storage/profile.h"
#include "mcp/catalog.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

bool AgentAppState::Disabled(const kit::ModelId& id) const {
  return Preference("disabled/" + id.value) == "1";
}

bool AgentAppState::MissingSelection() const {
  const auto& ref = next->model;
  if (!profile_ || !ref) return false;
  return Disabled(ref->id) || std::ranges::none_of(profile_->models, [&](const auto& m) { return m.ref == *ref; });
}

void AgentAppState::SetModelEnabled(kit::ModelId id, bool enabled) {
  if (!profile_ || !id.value.starts_with("user-") || phase.Get() != Phase::Ready || busy) return;
  if (!enabled && Preference("default_model") == id.value) {
    error = kit::AgentError{.code = kit::ErrorCode::Busy, .message = "Change the default model first.",
                            .provider_code = "default_model"};
    return;
  }
  if (std::ranges::none_of(Models(true), [&](const auto& model) { return model.ref.id == id; })) return;
  StoreSetting("disabled/" + id.value, enabled ? "0" : "1", false);
}

void AgentAppState::DeleteModel(kit::ModelId id) {
  if (!profile_ || !id.value.starts_with("user-") || !Disabled(id) || phase.Get() != Phase::Ready || busy) return;
  RemoveModels({id.value});
}

void AgentAppState::DeleteProvider(const std::string& provider_id) {
  if (!profile_ || provider_id.empty() || phase.Get() != Phase::Ready || busy) return;
  for (const auto& provider : Providers()) {
    if (provider.info.id != provider_id) continue;
    std::set<std::string> ids;
    for (const auto& model : provider.models) ids.insert(model.ref.id.value);
    RemoveModels(std::move(ids));
    return;
  }
}

void AgentAppState::RemoveModels(std::set<std::string> ids) {
  busy = true;
  notice = ModelNotice::None;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), ids = std::move(ids)]() -> huxerui::Task<void> {
    auto result = co_await self->CheckRemovalAsync(ids);
    if (result.Succeeded()) result = co_await self->profile_->publish_models({}, {}, ids);
    if (!result.Succeeded()) self->error = result.Error();
    else {
      self->ForgetModels(ids);
      ++self->settings_revision;
      self->RefreshSelection();
    }
    self->FinishOperation();
  });
}

kit::Async<void> AgentAppState::CheckRemovalAsync(const std::set<std::string>& ids, std::string keep) {
  using Result = kit::AgentResult<void>;
  if (ids.contains(Preference("default_model")))
    co_return Result::Failure({.code = kit::ErrorCode::Busy, .message = "Change the default model first.",
                               .provider_code = "default_model"});
  for (const auto& [agent, preset] : presets_)
    if (ids.contains(preset.model.value)) co_return Result::Failure({.code = kit::ErrorCode::Busy,
        .message = "This model is referenced by an agent preset.", .provider_code = "preset_model"});
  // Query the entire authorized directory, including chats outside the loaded sidebar pages.
  kit::SessionFilter filter{.include_archived = true, .include_ephemeral = true};
  std::optional<kit::PageCursor> cursor;
  do {
    auto page = co_await runtime_->Sessions().ListAsync(filter, std::move(cursor));
    if (!page.Succeeded()) co_return Result::Failure(page.Error());
    for (const auto& row : page.Value().sessions) {
      if (row.active_run || row.queued_inputs) {
        auto opened = co_await runtime_->Sessions().OpenAsync(row.id);
        if (!opened.Succeeded()) co_return Result::Failure(opened.Error());
        auto snapshot = opened.Value()->Snapshot();
        if (!snapshot) co_return Result::Failure({kit::ErrorCode::Busy, "Cannot check active model bindings."});
        for (const auto& run : snapshot->runs) {
          using enum kit::RunState;
          if (ids.contains(run.model.id.value) && run.state != Succeeded && run.state != Failed && run.state != Cancelled)
            co_return Result::Failure({kit::ErrorCode::Busy, "Finish or cancel the active run in " + row.title + " first."});
        }
        for (const auto& item : snapshot->queue) {
          if (item.state == kit::QueueItemState::Queued && item.user_start && ids.contains(item.user_start->model.id.value))
            co_return Result::Failure({kit::ErrorCode::Busy, "Resolve the queued input in " + row.title + " first."});
        }
      }
      auto pref = profile_->preferences.find(row.id.value);
      if (pref != profile_->preferences.end() && ids.contains(pref->second))
        co_return Result::Failure({kit::ErrorCode::Busy, "Change the model preference in " + row.title + " first."});
    }
    cursor = std::move(page.Value().next);
  } while (cursor);

  for (const auto& value : ids) {
    kit::ModelId id{value};
    auto revoked = co_await mcp_->Revoke({}, id, true);
    if (!revoked.Succeeded()) co_return revoked;
  }
  std::set<std::string> retained{keep};
  for (const auto& model : profile_->models)
    if (!ids.contains(model.ref.id.value)) retained.insert(model.credential_ref);
  std::set<std::string> credentials;
  for (const auto& model : profile_->models) {
    if (!ids.contains(model.ref.id.value) || retained.contains(model.credential_ref) || model.credential_ref.starts_with("memory-") ||
        !credentials.insert(model.credential_ref).second) continue;
    if (!options_.credentials.erase || !options_.available(HostCapability::Credentials) ||
        !(co_await options_.credentials.erase(model.credential_ref)))
      co_return Result::Failure({.code = kit::ErrorCode::PermissionDenied, .message = "Unlock the system keyring.",
                                 .provider_code = "keyring_locked"});
  }
  co_return Result::Success();
}

void AgentAppState::ForgetModels(const std::set<std::string>& ids, const std::string& keep) {
  std::set<std::string> retained{keep};
  for (const auto& model : profile_->models)
    if (!ids.contains(model.ref.id.value)) retained.insert(model.credential_ref);
  std::erase_if(profile_->models, [&](const auto& model) {
    if (!ids.contains(model.ref.id.value)) return false;
    if (retained.contains(model.credential_ref)) return true;
    profile_->settings.erase("provider/" + model.credential_ref);
    temporary_keys_.erase(model.credential_ref);
    inaccessible_keys_.erase(model.credential_ref);
    return true;
  });
  std::erase_if(profile_->preferences, [&](const auto& item) { return ids.contains(item.second); });
  for (const auto& id : ids) profile_->settings.erase("disabled/" + id);
}

} // namespace ariamist
