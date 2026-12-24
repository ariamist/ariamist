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
  busy = true;
  notice = ModelNotice::None;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), id]() -> huxerui::Task<void> {
    auto removed = co_await self->DeleteModelAsync(id);
    if (!removed.Succeeded()) self->error = removed.Error();
    self->FinishOperation();
  });
}

kit::Async<void> AgentAppState::DeleteModelAsync(kit::ModelId id) {
  using Result = kit::AgentResult<void>;
  for (const auto& [agent, preset] : presets_)
    if (preset.model == id) co_return Result::Failure({.code = kit::ErrorCode::Busy,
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
          if (run.model.id == id && run.state != Succeeded && run.state != Failed && run.state != Cancelled)
            co_return Result::Failure({kit::ErrorCode::Busy, "Finish or cancel the active run in " + row.title + " first."});
        }
        for (const auto& item : snapshot->queue) {
          if (item.state == kit::QueueItemState::Queued && item.user_start && item.user_start->model.id == id)
            co_return Result::Failure({kit::ErrorCode::Busy, "Resolve the queued input in " + row.title + " first."});
        }
      }
      auto pref = profile_->preferences.find(row.id.value);
      if (pref != profile_->preferences.end() && pref->second == id.value)
        co_return Result::Failure({kit::ErrorCode::Busy, "Change the model preference in " + row.title + " first."});
    }
    cursor = std::move(page.Value().next);
  } while (cursor);

  auto revoked = co_await mcp_->Revoke({}, id, true);
  if (!revoked.Succeeded()) co_return revoked;
  std::set<std::string> credentials;
  for (const auto& model : profile_->models) {
    if (model.ref.id != id || model.credential_ref.starts_with("memory-") ||
        !credentials.insert(model.credential_ref).second) continue;
    if (!options_.credentials.erase || !options_.available(HostCapability::Credentials) ||
        !(co_await options_.credentials.erase(model.credential_ref)))
      co_return Result::Failure({.code = kit::ErrorCode::PermissionDenied, .message = "Unlock the system keyring.",
                                 .provider_code = "keyring_locked"});
  }
  auto removed = co_await profile_->remove_model(id.value);
  if (!removed.Succeeded()) co_return removed;
  std::erase_if(profile_->models, [&](const auto& model) {
    if (model.ref.id != id) return false;
    temporary_keys_.erase(model.credential_ref);
    inaccessible_keys_.erase(model.credential_ref);
    return true;
  });
  std::erase_if(profile_->preferences, [&](const auto& item) { return item.second == id.value; });
  profile_->settings.erase("disabled/" + id.value);
  ++settings_revision;
  RefreshSelection();
  co_return Result::Success();
}

} // namespace ariamist
