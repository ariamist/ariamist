#include "agent/runtime.h"

#include <algorithm>

#if ARIAMIST_USE_MODULES
import ariamist.storage;
import ariamist.mcp;
import ariamist.config;
import ariamist.workspace;
#else
#include "storage/profile.h"
#include "mcp/catalog.h"
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

kit::AgentResult<kit::ModelRegistration> AgentAppState::Configured(const ModelVersion& model) {
  return BuildProvider(model, [weak = weak_from_this(), key = model.credential_ref, ref = model.ref]() -> kit::Async<std::string> {
    if (auto self = weak.lock()) {
      if (!self->profile_ || std::ranges::none_of(self->profile_->models, [&](const auto& saved) {
            return saved.ref == ref && saved.credential_ref == key;
          })) co_return kit::AgentResult<std::string>::Failure({kit::ErrorCode::NotFound, "Model deleted."});
      if (auto it = self->temporary_keys_.find(key); it != self->temporary_keys_.end())
        co_return kit::AgentResult<std::string>::Success(it->second);
      if (!key.starts_with("memory-") && self->options_.credentials.read && self->options_.available(HostCapability::Credentials)) {
        auto result = co_await self->options_.credentials.read(key);
        if (result.Succeeded() && !result.Value().empty()) {
          if (self->inaccessible_keys_.erase(key)) ++self->settings_revision;
          co_return result;
        }
        if (self->inaccessible_keys_.insert(key).second) ++self->settings_revision;
      }
    }
    co_return kit::AgentResult<std::string>::Failure(
        {kit::ErrorCode::PermissionDenied, "Enter the API key again in Settings."});
  });
}

std::optional<ModelVersion> AgentAppState::MissingKey() const {
  (void)settings_revision.Get();
  const auto& ref = next->model;
  if (!profile_ || !ref || !ref->id.value.starts_with("user-") || Disabled(ref->id)) return {};
  for (const auto& saved : profile_->models) {
    if (saved.ref != *ref || temporary_keys_.contains(saved.credential_ref)) continue;
    if (saved.credential_ref.starts_with("memory-") || inaccessible_keys_.contains(saved.credential_ref) ||
        !options_.credentials.read || !options_.available(HostCapability::Credentials)) return saved;
  }
  return {};
}

std::optional<ModelVersion> AgentAppState::RejectedKey() const {
  auto chat = conversation.Get();
  auto view = chat ? chat->Snapshot() : nullptr;
  if (!profile_ || !view || view->summary.id != active.Get() || view->runs.empty()) return {};
  const auto root = std::ranges::find_if(view->runs.rbegin(), view->runs.rend(), [](const auto& run) { return !run.parent; });
  if (root == view->runs.rend()) return {};
  const auto& last = *root;
  if (last.state != kit::RunState::Failed || !last.failure ||
      last.failure->code != kit::ErrorCode::PermissionDenied ||
      !last.model.id.value.starts_with("user-") || Disabled(last.model.id)) return {};
  // RetryAsync uses the exact revision of the failed run, even after a one-off selection.
  for (const auto& saved : profile_->models) if (saved.ref == last.model) return saved;
  return {};
}

bool AgentAppState::UseTemporaryKey(const kit::ModelProviderRef& ref, std::string key) {
  if (phase.Get() != Phase::Ready || busy || key.empty()) return false;
  auto model = MissingKey();
  if (!model || model->ref != ref) model = RejectedKey();
  if (!model || model->ref != ref) return false;
  temporary_keys_[model->credential_ref] = std::move(key);
  inaccessible_keys_.erase(model->credential_ref);
  ++settings_revision;
  return true;
}

std::vector<ModelVersion> AgentAppState::Models(bool include_disabled) const {
  (void)settings_revision.Get();
  std::vector<ModelVersion> result;
  if (!profile_) return result;
  std::map<kit::ModelId, ModelVersion> latest;
  for (const auto& model : profile_->models) latest[model.ref.id] = model;
  for (const auto& [id, model] : latest) if (include_disabled || !Disabled(id)) result.push_back(model);
  return result;
}

std::string AgentAppState::Describe(const kit::ModelProviderRef& ref) const {
  if (profile_) {
    for (const auto& model : profile_->models) {
      if (model.ref == ref) {
        if (ref.id.value == "ariamist.echo") return model.endpoint.model;
        return model.endpoint.model + " · v" + std::to_string(ref.version);
      }
    }
  }
  return ref.id.value;
}

std::string AgentAppState::Preference(const std::string& key) const {
  (void)settings_revision.Get();
  const auto& settings = profile_ ? profile_->settings : transient_preferences_;
  auto it = settings.find(key);
  return it != settings.end() ? it->second : "";
}

huxerui::Task<std::vector<ShellOption>> AgentAppState::AvailableShells() const {
  if (!folders_) co_return std::vector<ShellOption>{};
  co_return co_await folders_->AvailableShells();
}

void AgentAppState::BindSideChat(const kit::ModelId& model) {
  if (!options_.bind_selection) return;
  side_chat_needs_restart = !side_chat_models_.contains(model) &&
      std::ranges::any_of(profile_->models, [&](const auto& row) { return row.ref.id == model; });
  if (Disabled(model) || !side_chat_models_.contains(model)) {
    options_.bind_selection({}, {});
    return;
  }
  const kit::AgentId assistant{"ariamist.selection." + model.value};
  options_.bind_selection(runtime_, assistant);
}

void AgentAppState::RefreshSelection() {
  if (!profile_) return;
  auto id = current_preset_ ? presets_.at(*current_preset_).model.value : Preference("default_model");
  if (auto it = profile_->preferences.find(active->value); it != profile_->preferences.end() && !it->second.empty())
    id = it->second;
  kit::ModelProviderRef ref{{id}, 1};
  for (const auto& model : profile_->models) if (model.ref.id.value == id) ref = model.ref;
  BindSideChat(ref.id);
  if (folders_) folders_->ModelChanged(active.Get(), ref);
  next = kit::UserRunOptions{.model = ref};
  model_label = MissingSelection() ? std::string{} : Describe(ref);
}

void AgentAppState::SelectModel(kit::ModelId id, bool for_session) {
  if (!profile_ || (id.value.empty() && !for_session)) return;
  if (!id.value.empty() && std::ranges::none_of(Models(), [&](const auto& m) { return m.ref.id == id; })) return;
  StoreSetting(for_session ? active->value : "default_model", id.value, for_session);
}

void AgentAppState::SetPreference(std::string key, std::string value) {
  if (key != "theme" && key != "appearance" && key != "language" && key != "sidebar" &&
      key != "right_sidebar" && key != "tray_enabled" && key != "send_mode" &&
      key != "default_shell" &&
      key != "minimize_to_tray" && key != "close_action" && key != "connections") return;
  if (key == "default_shell" && folders_) folders_->SetShell(value);
  StoreSetting(std::move(key), std::move(value), false);
}

void AgentAppState::StoreSetting(std::string key, std::string value, bool session) {
  if (phase.Get() != Phase::Ready || busy) return;
  if (!profile_) {
    transient_preferences_[key] = value;
    ++settings_revision;
    return;
  }
  error = std::nullopt;
  busy = true;
  tasks_.Launch([self = shared_from_this(), key, value, session]() -> huxerui::Task<void> {
    auto saved = co_await self->profile_->set(key, value, session);
    if (saved.Succeeded()) {
      (session ? self->profile_->preferences : self->profile_->settings)[key] = value;
      ++self->settings_revision;
      if (key.starts_with("disabled/") && value == "1") {
        const kit::ModelId disabled{key.substr(9)};
        self->folders_->RevokeModel(disabled);
        auto revoked = co_await self->mcp_->Revoke({}, disabled, false);
        if (!revoked.Succeeded()) self->error = revoked.Error();
      }
      if (session || key == "default_model" || key.starts_with("disabled/")) self->RefreshSelection();
    } else self->error = saved.Error();
    self->FinishOperation();
  });
}

void AgentAppState::TestConnection(ModelVersion model, std::string key) {
  if (phase.Get() != Phase::Ready || busy) return;
  error = std::nullopt;
  notice = ModelNotice::Testing;
  busy = true;
  testing = true;
  probe_ = std::stop_source{};
  tasks_.Launch([self = shared_from_this(), model = std::move(model), key = std::move(key)]() mutable -> huxerui::Task<void> {
    auto report = co_await ProbeAsync(std::move(model), std::move(key), self->probe_.get_token());
    if (self->probe_.stop_requested()) self->notice = ModelNotice::Cancelled;
    else if (!report.Succeeded()) {
      self->test_error = report.Error().code;
      self->notice = ModelNotice::Failed;
    } else {
      self->tested_capabilities = report.Value().capabilities;
      self->notice = ModelNotice::Connected;
    }
    self->testing = false;
    self->FinishOperation();
  });
}

void AgentAppState::CancelTest() {
  if (testing) probe_.request_stop();
}

void AgentAppState::SaveModel(ModelVersion model, std::string key) {
  if (phase.Get() != Phase::Ready || busy || !profile_) return;
  error = std::nullopt;
  notice = ModelNotice::None;
  busy = true;
  tasks_.Launch([self = shared_from_this(), model = std::move(model), key = std::move(key)]() mutable -> huxerui::Task<void> {
    auto result = co_await self->PublishAsync(std::move(model), std::move(key));
    if (!result.Succeeded()) self->error = result.Error();
    self->FinishOperation();
  });
}

void AgentAppState::SetReasoningEffort(ModelVersion model, std::string effort) {
  if (phase.Get() != Phase::Ready || busy || !profile_ || model.reasoning_effort == effort) return;
  error = std::nullopt;
  notice = ModelNotice::None;
  busy = true;
  model.reasoning_effort = std::move(effort);
  tasks_.Launch([self = shared_from_this(), model = std::move(model)]() mutable -> huxerui::Task<void> {
    auto result = co_await self->PublishAsync(std::move(model), {}, true);
    if (!result.Succeeded()) self->error = result.Error();
    self->FinishOperation();
  });
}

kit::Async<void> AgentAppState::PublishAsync(ModelVersion model, std::string key, bool preserve_credentials) {
  using Result = kit::AgentResult<void>;
  if (!preserve_credentials && key.empty())
    co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Enter an API key."});
  if (preserve_credentials && model.ref.id.value.empty())
    co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Select a saved model before changing reasoning effort."});
  if (model.ref.id.value.empty()) model.ref = {{"user-" + kit::NewCommandId().value}, 1};
  else {
    std::optional<ModelVersion> previous;
    for (const auto& saved : Models()) {
      if (saved.ref == model.ref && saved.ref.id.value.starts_with("user-")) previous = saved;
    }
    if (!previous) co_return Result::Failure({kit::ErrorCode::Conflict, "Reload this model before editing."});
    if (preserve_credentials &&
        (previous->endpoint.provider != model.endpoint.provider ||
         previous->endpoint.protocol != model.endpoint.protocol || previous->endpoint.model != model.endpoint.model ||
         previous->endpoint.base_url != model.endpoint.base_url || previous->image_input != model.image_input ||
         previous->credential_ref != model.credential_ref))
      co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Only reasoning effort can change without the API key."});
    ++model.ref.version;
  }
  if (!preserve_credentials) model.credential_ref = "key-" + kit::NewCommandId().value;
  auto provider = Configured(model);
  if (!provider.Succeeded()) co_return Result::Failure(provider.Error());
  if (!provider.Value().provider->Capabilities().tool_calls) {
    for (const auto& [agent, preset] : presets_)
      if (preset.model == model.ref.id && (!preset.delegates.empty() || preset.tools != PresetTools::None))
        co_return Result::Failure({.code = kit::ErrorCode::InvalidArgument,
            .message = "Agent needs a model with tool support.", .provider_code = "invalid_preset"});
  }
  bool secure = false;
  if (!preserve_credentials) {
    if (options_.credentials.save && options_.available(HostCapability::Credentials))
      secure = co_await options_.credentials.save(model.credential_ref, key);
    if (!secure) {
      model.credential_ref = "memory-" + kit::NewCommandId().value;
      provider = Configured(model);
      if (!provider.Succeeded()) co_return Result::Failure(provider.Error());
    }
  }
  auto stored = co_await profile_->publish(model);
  if (!stored.Succeeded()) {
    if (secure && options_.credentials.erase) co_await options_.credentials.erase(model.credential_ref);
    co_return stored;
  }
  if (!preserve_credentials && !secure) temporary_keys_[model.credential_ref] = std::move(key);
  const auto tools = provider.Value().provider->Capabilities().tool_calls;
  auto registered = runtime_->RegisterModel(folders_->WithRules(std::move(provider).Value()));
  if (!registered.Succeeded()) co_return registered;
  folders_->RevokeModel(model.ref.id);
  auto revoked = co_await mcp_->Revoke({}, model.ref.id, false);
  if (!revoked.Succeeded()) error = revoked.Error();
  folders_->SetModel(model.ref, tools);
  profile_->models.push_back(std::move(model));
  ++settings_revision;
  RefreshSelection();
  if (!preserve_credentials) notice = secure ? ModelNotice::Saved : ModelNotice::MemoryOnly;
  co_return Result::Success();
}

} // namespace ariamist
