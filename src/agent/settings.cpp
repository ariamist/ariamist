#include "agent/runtime.h"

#include <algorithm>
#include <ranges>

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

std::string AgentAppState::Describe(const kit::ModelProviderRef& ref, bool show_revision) const {
  if (profile_) {
    for (const auto& model : profile_->models) {
      if (model.ref == ref) {
        if (ref.id.value == "ariamist.echo") return model.endpoint.model;
        const auto info = ProviderInfo::Decode(Preference("provider/" + model.credential_ref));
        auto label = model.endpoint.model;
        if (show_revision) label += " · v" + std::to_string(ref.version);
        if (!info.name.empty()) return info.name + " / " + label;
        return label;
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

void AgentAppState::BindSideChat(const kit::ModelProviderRef& ref) {
  const auto& model = ref.id;
  if (!options_.bind_selection) return;
  side_chat_needs_restart = !side_chat_models_.contains(model) &&
      std::ranges::any_of(profile_->models, [&](const auto& row) { return row.ref.id == model; });
  if (!CurrentBinding(ref) || !side_chat_models_.contains(model)) {
    options_.bind_selection({}, {}, {});
    return;
  }
  const kit::AgentId assistant{"ariamist.selection." + model.value};
  options_.bind_selection(runtime_, assistant, kit::UserRunOptions{.model = ref});
}

namespace {
std::string ProjectChoice(const std::string& project) { return "model/project/" + project; }
std::string SessionChoice(const std::string& session) { return "model/session/" + session; }
std::string EffortKey(const std::string& scope, const std::string& binding) {
  return scope + "/effort/" + binding;
}

// A legacy single-model provider can rename its wire model without changing the internal ID.
std::string EffortBinding(const Profile& profile, const std::string& id) {
  auto model = std::ranges::find_if(profile.models.rbegin(), profile.models.rend(),
      [&](const auto& item) { return item.ref.id.value == id; });
  return model == profile.models.rend() ? id : id + "/" + model->endpoint.model;
}
constexpr auto kLastChoice = "model/last";

std::string VariantKey(const kit::ModelProviderRef& ref) {
  return "model/variant/" + ref.id.value + "/" + std::to_string(ref.version);
}

// Effort is part of an immutable AgentKit registration. Search back only as far
// as the latest provider edit, even when an older key had the requested effort.
const ModelVersion* ResolveBinding(const Profile& profile, const std::string& id,
                                   const std::optional<std::string>& effort) {
  for (auto it = profile.models.rbegin(); it != profile.models.rend(); ++it) {
    if (it->ref.id.value != id) continue;
    if ((effort && it->reasoning_effort == *effort) || !profile.settings.contains(VariantKey(it->ref))) return &*it;
  }
  return nullptr;
}
} // namespace

bool AgentAppState::CurrentBinding(const kit::ModelProviderRef& ref) const {
  if (!profile_ || Disabled(ref.id)) return false;
  for (auto it = profile_->models.rbegin(); it != profile_->models.rend(); ++it) {
    if (it->ref.id != ref.id) continue;
    if (it->ref == ref) return true;
    if (!profile_->settings.contains(VariantKey(it->ref))) return false;
  }
  return false;
}

std::optional<ModelVersion> AgentAppState::SelectedModel() const {
  (void)settings_revision.Get();
  if (!profile_ || !next->model) return {};
  for (const auto& model : profile_->models) if (model.ref == *next->model) return model;
  return {};
}

std::optional<kit::ModelProviderRef> AgentAppState::SessionModel(const std::string& session) const {
  if (!profile_) return {};
  const auto saved = profile_->preferences.find(session);
  if (saved == profile_->preferences.end()) return {};
  const auto& id = saved->second;
  const auto effort = Preference(EffortKey(SessionChoice(session), EffortBinding(*profile_, id)));
  if (const auto* model = ResolveBinding(*profile_, id, effort)) return model->ref;
  return {};
}

void AgentAppState::RefreshSelection() {
  if (!profile_) return;
  const auto saved = profile_->preferences.find(active->value);
  if (saved == profile_->preferences.end()) return;
  const auto& id = saved->second;
  const auto ref = SessionModel(active->value).value_or(kit::ModelProviderRef{{id}, 1});
#if ARIAMIST_DESKTOP
  if (auto grant = computer.Get(); grant && grant->model != ref) StopComputer();
#endif
  BindSideChat(ref);
  if (folders_) folders_->ModelChanged(active.Get(), ref);
  next = kit::UserRunOptions{.model = ref};
  model_label = MissingSelection() ? std::string{} : Describe(ref, false);
}

kit::Async<void> AgentAppState::RememberModel(std::string session, std::string id, bool manual,
                                              std::optional<std::string> effort, std::string source) {
  using Result = kit::AgentResult<void>;
  const auto project = projects_.Of(session).project;
  const auto local = SessionChoice(session);
  const auto group = ProjectChoice(project);
  const auto models = Models();
  auto available = [&](const std::string& key) {
    return std::ranges::any_of(models, [&](const auto& m) { return m.ref.id.value == key; });
  };
  // A saved conversation (including a fork) must never silently change provider.
  if (!manual) {
    if (auto it = profile_->preferences.find(session); it != profile_->preferences.end()) id = it->second;
    else if (auto parent = profile_->preferences.find(source); parent != profile_->preferences.end()) {
      id = parent->second;
      effort = Preference(EffortKey(SessionChoice(source), EffortBinding(*profile_, id)));
    }
  }
  if (id.empty()) {
    if (!project.empty()) id = Preference(group);
    if (!available(id)) id = Preference(kLastChoice);
    if (!available(id)) {
      auto first = std::ranges::find_if(models, [&](const auto& m) {
        if (!m.ref.id.value.starts_with("user-")) return m.ref.id == startup_model_ && m.ref.id.value != "ariamist.echo";
        return temporary_keys_.contains(m.credential_ref) || (!m.credential_ref.starts_with("memory-") &&
            !inaccessible_keys_.contains(m.credential_ref) && options_.credentials.read && options_.available(HostCapability::Credentials));
      });
      id = first != models.end() ? first->ref.id.value : startup_model_.value;
    }
  }
  if (manual && !available(id)) co_return Result::Failure({kit::ErrorCode::NotFound, "Choose an available model."});

  const auto binding = EffortBinding(*profile_, id);
  // An empty level is a real choice (use the provider's own reasoning policy).
  auto inherit = [&](const std::string& scope) {
    auto it = profile_->settings.find(EffortKey(scope, binding));
    if (!effort && it != profile_->settings.end()) effort = it->second;
  };
  inherit(local);
  if (manual || !profile_->preferences.contains(session)) {
    if (!project.empty()) inherit(group);
    inherit(kLastChoice);
  }
  std::vector<ModelVersion> variants;
  Profile::Choice choice{session, id, {}};
  std::optional<kit::ModelRegistration> registration;
  if (id.starts_with("user-") && available(id)) {
    const auto model = std::ranges::find_if(models, [&](const auto& row) { return row.ref.id.value == id; });
    const auto info = ProviderInfo::Decode(Preference("provider/" + model->credential_ref));
    if (effort && !info.EffortEnabled(model->endpoint.model, *effort)) effort = std::string{};
    const auto* match = ResolveBinding(*profile_, id, effort);
    if (!effort) effort = match ? match->reasoning_effort : model->reasoning_effort;
    if (!match || match->reasoning_effort != *effort) {
      auto& variant = variants.emplace_back(*model);
      ++variant.ref.version;
      variant.reasoning_effort = *effort;
      auto valid = Configured(variant);
      if (!valid.Succeeded()) co_return Result::Failure(valid.Error());
      registration = std::move(valid).Value();
      choice.settings[VariantKey(variant.ref)] = "1";
    }
  }
  const auto key = EffortKey(local, binding);
  if (!manual && variants.empty() && profile_->preferences.contains(session) && profile_->preferences.at(session) == id &&
      profile_->settings.contains(key) && Preference(key) == effort.value_or("")) co_return Result::Success();
  choice.settings[key] = effort.value_or("");
  if (manual) {
    auto remember = [&](const std::string& scope) {
      choice.settings[scope] = id;
      choice.settings[EffortKey(scope, binding)] = choice.settings.at(key);
    };
    remember(kLastChoice);
    if (!project.empty()) remember(group);
  }
  auto saved = co_await profile_->commit_models(variants, {}, {}, choice);
  if (!saved.Succeeded()) co_return saved;
  if (registration) {
    const bool tools = registration->provider->Capabilities().tool_calls;
    auto registered = runtime_->RegisterModel(folders_->WithRules(std::move(*registration)));
    if (!registered.Succeeded()) co_return registered;
    folders_->SetModel(variants.front().ref, tools);
    profile_->models.push_back(std::move(variants.front()));
  }
  profile_->preferences[session] = id;
  for (const auto& [name, value] : choice.settings) profile_->settings[name] = value;
  ++settings_revision;
  co_return Result::Success();
}

void AgentAppState::SelectModel(kit::ModelId id, std::optional<std::string> effort) {
  if (!profile_ || phase.Get() != Phase::Ready || busy || active->value.empty() || id.value.empty() ||
      std::ranges::none_of(Models(), [&](const auto& m) { return m.ref.id == id; })) return;
  error = std::nullopt;
  if (effort && next->model && next->model->id == id) pending_effort = effort;
  busy = true;
  tasks_.Launch([self = shared_from_this(), id, effort]() -> huxerui::Task<void> {
    auto saved = co_await self->RememberModel(self->active->value, id.value, true, effort);
    if (saved.Succeeded()) self->RefreshSelection();
    else self->error = saved.Error();
    self->pending_effort = std::nullopt;
    self->FinishOperation();
  });
}

// Apply visual preferences synchronously for scene transitions. Coalesce drag events and
// drain pending writes before closing the profile.
void AgentAppState::SaveLayout(std::string key, std::string value) {
  if (phase.Get() != Phase::Ready || (key != "appearance" && key != "sidebar" && key != "sidebar_width" &&
      !key.starts_with("right_sidebar/"))) return;
  auto& settings = profile_ ? profile_->settings : transient_preferences_;
  if (auto it = settings.find(key); it != settings.end() && it->second == value) return;
  settings[key] = value;
  if (key == "sidebar" || key == "appearance") ++settings_revision;
  if (!profile_) return;
  pending_layout_[key] = std::move(value);
  if (writing_layout_) return;
  writing_layout_ = true;
  tasks_.Launch([self = shared_from_this()]() -> huxerui::Task<void> {
    while (!self->pending_layout_.empty()) {
      if (self->phase.Get() == Phase::Ready) co_await huxerui::Delay(std::chrono::milliseconds(200));
      auto batch = std::exchange(self->pending_layout_, {});
      for (const auto& [key, value] : batch) {
        auto saved = co_await self->profile_->set(key, value, false);
        if (!saved.Succeeded()) self->error = saved.Error();
      }
    }
    self->writing_layout_ = false;
    if (self->phase.Get() == Phase::Closing && !self->busy) self->FinishOperation();
  });
}

void AgentAppState::SetPreference(std::string key, std::string value) {
  if (key == "sidebar" || key == "appearance") return SaveLayout(std::move(key), std::move(value));
  if (key != "shortcuts" && key != "language" &&
      key != "tray_enabled" && key != "send_mode" && key != "draft_prediction" && key != "context_compaction" &&
      key != "show_context_usage" && key != "browser_control" &&
      key != "default_shell" && key != "model_layout" && key != "task_notifications" &&
      key != "close_action" && key != "connections" && key != "cloud_agents") return;
  if (key == "default_shell" && folders_) folders_->SetShell(value);
  StoreSetting(std::move(key), std::move(value));
}

void AgentAppState::StoreSetting(std::string key, std::string value) {
  if (phase.Get() != Phase::Ready || busy) return;
  if (!profile_) {
    transient_preferences_[key] = value;
    ++settings_revision;
    return;
  }
  error = std::nullopt;
  busy = true;
  tasks_.Launch([self = shared_from_this(), key, value]() -> huxerui::Task<void> {
    auto saved = co_await self->profile_->set(key, value, false);
    if (saved.Succeeded()) {
      self->profile_->settings[key] = value;
      ++self->settings_revision;
      if (key.starts_with("disabled/") && value == "1") {
        const kit::ModelId disabled{key.substr(9)};
        self->folders_->RevokeModel(disabled);
        auto revoked = co_await self->mcp_->Revoke({}, disabled, false);
        if (!revoked.Succeeded()) self->error = revoked.Error();
      }
      if (key.starts_with("disabled/")) self->RefreshSelection();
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
    if (key.empty() && model.endpoint.base_url) {
      auto saved = co_await self->ProviderKeyAsync(model.credential_ref, *model.endpoint.base_url);
      if (saved.Succeeded()) key = std::move(saved).Value();
    }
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

kit::Async<std::string> AgentAppState::ProviderKeyAsync(std::string credential, std::string base_url) {
  using Result = kit::AgentResult<std::string>;
  for (const auto& saved : Models(true)) {
    if (!saved.ref.id.value.starts_with("user-") || saved.credential_ref != credential ||
        !saved.endpoint.base_url || ProviderKeyScope(*saved.endpoint.base_url) != ProviderKeyScope(base_url)) continue;
    if (auto it = temporary_keys_.find(credential); it != temporary_keys_.end()) co_return Result::Success(it->second);
    if (!credential.starts_with("memory-") && options_.credentials.read && options_.available(HostCapability::Credentials))
      co_return co_await options_.credentials.read(credential);
  }
  co_return Result::Failure({kit::ErrorCode::PermissionDenied, "Re-enter the provider API key."});
}

void AgentAppState::SaveModel(ModelVersion model, std::string key) {
  std::vector<ModelVersion> models;
  models.push_back(std::move(model));
  SaveBindings(std::move(models), std::move(key), {}, {});
}

std::vector<ProviderAccount> AgentAppState::Providers() const {
  std::vector<ProviderAccount> result;
  std::map<std::string, std::size_t> by_key;
  for (const auto& model : Models(true)) {
    if (!model.ref.id.value.starts_with("user-") || model.credential_ref.empty()) continue;
    auto [it, added] = by_key.try_emplace(model.credential_ref, result.size());
    if (added) {
      auto info = ProviderInfo::Decode(Preference("provider/" + model.credential_ref));
      if (info.id.empty()) info.id = model.credential_ref;
      result.push_back({std::move(info), {}});
    }
    result[it->second].models.push_back(model);
  }
  return result;
}

void AgentAppState::SaveProvider(ProviderAccount account, std::string key, std::set<std::string> initially_disabled) {
  SaveBindings(std::move(account.models), std::move(key), account.info.Encode(), std::move(initially_disabled));
}

void AgentAppState::SaveBindings(std::vector<ModelVersion> models, std::string key, std::string options,
                                 std::set<std::string> initially_disabled) {
  if (phase.Get() != Phase::Ready || busy || !profile_) return;
  error = std::nullopt;
  notice = ModelNotice::None;
  busy = true;
  tasks_.Launch([self = shared_from_this(), models = std::move(models), key = std::move(key),
                 options = std::move(options),
                 initially_disabled = std::move(initially_disabled)]() mutable -> huxerui::Task<void> {
    auto result = co_await self->PublishAsync(std::move(models), std::move(key), std::move(options),
                                              std::move(initially_disabled));
    if (!result.Succeeded()) self->error = result.Error();
    else self->notice = self->profile_->models.back().credential_ref.starts_with("memory-")
        ? ModelNotice::MemoryOnly : ModelNotice::Saved;
    self->FinishOperation();
  });
}

void AgentAppState::SetReasoningEffort(ModelVersion model, std::string effort) {
  if (next->model == model.ref) SelectModel(model.ref.id, std::move(effort));
}

kit::Async<void> AgentAppState::PublishAsync(std::vector<ModelVersion> models, std::string key,
                                             std::string options, std::set<std::string> initially_disabled) {
  using Result = kit::AgentResult<void>;
  if (models.empty()) co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Choose a model."});
  // Settings submits the complete list. Individual model edits patch one binding.
  const bool replace = !options.empty();
  std::set<std::string> removed;
  const auto source = models.front().credential_ref;
  const auto endpoint = models.front().endpoint;
  const auto current = Models(true);
  const auto same = [&](const auto& other) {
    return other.provider == endpoint.provider && other.protocol == endpoint.protocol && other.base_url == endpoint.base_url;
  };
  if (source.empty() && key.empty())
    co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Enter an API key."});
  if (!source.empty()) {
    auto found = std::ranges::find_if(current, [&](const auto& m) {
      return m.ref.id.value.starts_with("user-") && m.credential_ref == source;
    });
    if (found == current.end()) co_return Result::Failure({kit::ErrorCode::Conflict, "Reload this provider."});
    if (key.empty() && (!endpoint.base_url || !found->endpoint.base_url ||
                        ProviderKeyScope(*endpoint.base_url) != ProviderKeyScope(*found->endpoint.base_url)))
      co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Re-enter the key to change the provider connection."});
    if (options.empty() && !key.empty()) options = Preference("provider/" + source);
  }

  if (replace) {
    auto info = ProviderInfo::Decode(options);
    // Keep the account identity independent of key rotation, including upgraded single-model profiles.
    info.id = source.empty() ? "provider-" + kit::NewCommandId().value :
        ProviderInfo::Decode(Preference("provider/" + source)).id;
    if (info.id.empty()) info.id = source;
    options = info.Encode();

    // Renaming an account must not republish its models or revoke workspace grants.
    if (!source.empty() && key.empty() && initially_disabled.empty()) {
      const auto setting = "provider/" + source;
      auto renamed = ProviderInfo::Decode(Preference(setting));
      renamed.id = info.id;
      renamed.name = info.name;
      auto previous = current | std::views::filter([&](const auto& row) { return row.credential_ref == source; });
      const auto unchanged = [&](const ModelVersion& old, const ModelVersion& model) {
        return old.ref == model.ref && model.credential_ref == source && same(old.endpoint) && same(model.endpoint) &&
               old.endpoint.model == model.endpoint.model && old.image_input == model.image_input &&
               old.reasoning_effort == model.reasoning_effort && old.context_window == model.context_window &&
               old.max_output_tokens == model.max_output_tokens;
      };
      if (renamed.Encode() == options && std::ranges::equal(previous, models, unchanged)) {
        auto stored = co_await profile_->set(setting, options, false);
        if (!stored.Succeeded()) co_return stored;
        profile_->settings[setting] = options;
        ++settings_revision;
        if (next->model && !MissingSelection()) model_label = Describe(*next->model, false);
        co_return Result::Success();
      }
    }
  }

  // A replacement credential creates new revisions for the entire account. Existing runs keep their bindings.
  std::set<std::string> names;
  for (const auto& saved : current) {
    if (source.empty() || saved.credential_ref != source) continue;
    if (std::ranges::any_of(models, [&](const auto& m) { return m.ref == saved.ref; })) continue;
    if (replace) removed.insert(saved.ref.id.value);
    else if (key.empty()) names.insert(saved.endpoint.model);
    else {
      auto peer = saved;
      peer.endpoint = endpoint;
      peer.endpoint.model = saved.endpoint.model;
      models.push_back(std::move(peer));
    }
  }
  std::set<std::string> ids;
  Profile::Choice flags;
  std::string credential = key.empty() ? source : "key-" + kit::NewCommandId().value;
  for (auto& model : models) {
    if (!same(model.endpoint) || model.credential_ref != source || !names.insert(model.endpoint.model).second)
      co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Duplicate model or inconsistent provider."});
    if (model.ref.id.value.empty()) {
      model.ref = {{"user-" + kit::NewCommandId().value}, 1};
      if (initially_disabled.contains(model.endpoint.model)) flags.settings["disabled/" + model.ref.id.value] = "1";
    } else {
      if (!model.ref.id.value.starts_with("user-") || !ids.insert(model.ref.id.value).second ||
          std::ranges::none_of(current, [&](const auto& m) { return m.ref == model.ref && m.credential_ref == source; }))
        co_return Result::Failure({kit::ErrorCode::Conflict, "Reload this model before editing."});
      ++model.ref.version;
    }
    model.credential_ref = credential;
    auto provider = Configured(model);
    if (!provider.Succeeded()) co_return Result::Failure(provider.Error());
    if (!provider.Value().provider->Capabilities().tool_calls) {
      for (const auto& [agent, preset] : presets_)
        if (preset.model == model.ref.id && (!preset.delegates.empty() || preset.tools != PresetTools::None))
          co_return Result::Failure({.code = kit::ErrorCode::InvalidArgument,
              .message = "Agent needs a model with tool support.", .provider_code = "invalid_preset"});
    }
  }
  bool secure = false;
  if (!key.empty()) {
    if (options_.credentials.save && options_.available(HostCapability::Credentials))
      secure = co_await options_.credentials.save(credential, key);
    if (!secure) {
      credential = "memory-" + kit::NewCommandId().value;
      for (auto& model : models) model.credential_ref = credential;
    }
  }
  if (!removed.empty()) {
    auto check = co_await CheckRemovalAsync(removed, credential);
    if (!check.Succeeded()) {
      if (secure && options_.credentials.erase) co_await options_.credentials.erase(credential);
      co_return check;
    }
  }
  auto stored = co_await profile_->commit_models(models, options, removed, flags);
  if (!stored.Succeeded()) {
    if (secure && options_.credentials.erase) co_await options_.credentials.erase(credential);
    co_return stored;
  }
  profile_->settings.insert(flags.settings.begin(), flags.settings.end());
  if (!removed.empty()) ForgetModels(removed, credential);
  if (!key.empty() && !secure) temporary_keys_[credential] = std::move(key);
  if (!options.empty()) profile_->settings["provider/" + credential] = std::move(options);
  for (auto& model : models) {
    auto provider = Configured(model);
    if (!provider.Succeeded()) co_return Result::Failure(provider.Error());
    const auto tools = provider.Value().provider->Capabilities().tool_calls;
    auto registered = runtime_->RegisterModel(folders_->WithRules(std::move(provider).Value()));
    if (!registered.Succeeded()) co_return registered;
    folders_->RevokeModel(model.ref.id);
    folders_->SetModel(model.ref, tools);
    profile_->models.push_back(model);
  }
  ++settings_revision;
  if (next->model && std::ranges::any_of(models, [&](const auto& saved) { return saved.ref.id == next->model->id; })) {
    auto remembered = co_await RememberModel(active->value, {}, false);
    if (!remembered.Succeeded()) error = remembered.Error();
  }
  RefreshSelection();
  for (const auto& model : models) {
    auto revoked = co_await mcp_->Revoke({}, model.ref.id, false);
    if (!revoked.Succeeded()) error = revoked.Error();
  }
  co_return Result::Success();
}

} // namespace ariamist
