#include "agent/runtime.h"
#include "agent/exchange.h"

#include <algorithm>
#include <nlohmann/json.hpp>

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
constexpr std::string_view prefix = "preset/";
using Result = kit::AgentResult<void>;
using Json = nlohmann::json;
using Registry = std::map<kit::AgentId, Preset>;

std::string Encode(const Preset& p) {
  std::vector<std::string> delegates;
  for (const auto& id : p.delegates) delegates.push_back(id.value);
  std::vector<std::string> targets;
  for (const auto& id : p.targets) targets.push_back(id.value);
  return Json{{"format", 1}, {"exchange", p.exchange}, {"targets", targets}, {"family", p.family}, {"version", p.version}, {"name", p.name},
              {"instructions", p.instructions}, {"model", p.model.value}, {"tools", p.tools},
              {"delegates", delegates}, {"turns", p.turns}, {"calls", p.calls}}.dump();
}

std::optional<Preset> Decode(std::string_view value) {
  if (value.size() > 128 * 1024) return {};
  try {
    const auto json = Json::parse(value);
    if (json.at("format") != 1 || !json.at("delegates").is_array()) return {};
    for (auto key : {"version", "tools", "turns", "calls"})
      if (!json.at(key).is_number_unsigned()) return {};
    if (json.at("tools").get<std::uint64_t>() > 2) return {};
    Preset p{.family = json.at("family").get<std::string>(), .version = json.at("version").get<std::uint64_t>(),
             .name = json.at("name").get<std::string>(), .instructions = json.at("instructions").get<std::string>(),
             .model = {json.at("model").get<std::string>()}, .tools = json.at("tools").get<PresetTools>(),
             .turns = json.at("turns").get<std::uint64_t>(), .calls = json.at("calls").get<std::uint64_t>()};
    for (const auto& target : json.at("delegates")) p.delegates.push_back({target.get<std::string>()});
    p.exchange = json.value("exchange", false);
    if (json.contains("targets")) {
      if (!json.at("targets").is_array()) return {};
      for (const auto& target : json.at("targets")) p.targets.push_back({target.get<std::string>()});
    }
    return p;
  } catch (const Json::exception&) {
    return {};
  }
}

bool Valid(const Preset& p, const Registry& all) {
  if (p.family.empty() || p.family.size() > 96 ||
      p.family.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") != std::string::npos ||
      !p.version || p.version > 1000000 || p.name.size() > 96 || p.name.find_first_not_of(" \t") == std::string::npos ||
      p.name.find_first_of("\n\r\t") != std::string::npos || p.instructions.size() > 8192 ||
      p.instructions.find_first_not_of(" \t\n\r") == std::string::npos || p.name.contains('\0') ||
      p.instructions.contains('\0') || p.tools < PresetTools::None || p.tools > PresetTools::Edit ||
      !p.turns || p.turns > 32 || p.calls > 64 || p.delegates.size() > 8) return false;
  if (p.exchange && (p.tools != PresetTools::None || !p.delegates.empty())) return false;
  if ((!p.exchange && !p.targets.empty()) || p.targets.size() > 8) return false;
  std::set<kit::AgentId> seen;
  for (const auto& id : p.targets) {
    auto target = all.find(id);
    if (!seen.insert(id).second || target == all.end() || target->second.family == p.family ||
        !target->second.exchange) return false;
  }
  for (const auto& id : p.delegates) {
    auto child = all.find(id);
    if (!seen.insert(id).second || child == all.end() || child->second.family == p.family ||
        child->second.exchange || child->second.model != p.model || child->second.tools > p.tools || !child->second.delegates.empty()) return false;
  }
  return true;
}

kit::AgentError InvalidPreset() {
  return {.code = kit::ErrorCode::InvalidArgument, .message = "Invalid agent preset.",
          .provider_code = "invalid_preset"};
}
} // namespace

std::vector<Preset> AgentAppState::Presets() const {
  (void)settings_revision.Get();
  std::map<std::string, Preset> latest;
  for (const auto& [id, preset] : presets_) {
    auto& selected = latest[preset.family];
    if (selected.version < preset.version) selected = preset;
  }
  std::vector<Preset> result;
  for (auto& [family, preset] : latest) result.push_back(std::move(preset));
  return result;
}

std::string AgentAppState::AgentLabel(const kit::AgentRef& ref) const {
  auto it = presets_.find(ref.id);
  return it != presets_.end() && it->second.Ref() == ref ? it->second.Label() : std::string{};
}

bool AgentAppState::CanStartPreset(const Preset& p) const {
  (void)settings_revision.Get();
  return phase.Get() == Phase::Ready && !busy && registered_presets_.contains(p.Ref().id) && !Disabled(p.model);
}

bool AgentAppState::CanUseModel(const Preset& p) const {
  for (const auto& model : Models(true)) {
    if (p.model != model.ref.id) continue;
    return (p.tools == PresetTools::None && p.delegates.empty()) || folders_->ToolCapable(model.ref);
  }
  return false;
}

Result AgentAppState::RegisterPresets() {
  Registry loaded;
  for (const auto& [key, value] : profile_->settings) {
    if (!key.starts_with(prefix)) continue;
    auto item = Decode(value);
    if (!item || item->Ref().id.value != key.substr(prefix.size())) return Result::Failure(InvalidPreset());
    loaded.emplace(item->Ref().id, *item);
  }
  for (const auto& [id, p] : loaded) {
    if (!Valid(p, loaded) || !CanUseModel(p)) return Result::Failure(InvalidPreset());
    kit::AgentDefinition definition{.ref = p.Ref(), .display_name = p.name, .instructions = p.instructions,
        .model = p.model, .delegates = p.delegates, .collaboration_targets = p.targets,
        .capabilities = {kit::Capability::ReadGoal},
        .budget = {.tokens = 65536, .model_turns = p.turns, .tool_calls = p.calls,
                   .context_bytes = 1048576, .deadline = kit::Duration{900000}}};
    for (const auto& target : p.delegates)
      definition.instructions += "\nDelegate " + loaded.at(target).name + " using agent ID " + target.value + ".";
    auto available = folders_->Tools();
    if (folders_->Available() && p.tools != PresetTools::None) {
      for (const auto& tool : available) {
        if (tool.value == "read_file" || tool.value == "search_files" ||
            (p.tools == PresetTools::Edit && (tool.value == "edit_file" || tool.value == "revert_edit" ||
                                              tool.value == "create_file" || tool.value == "write_office")))
          definition.tools.push_back(tool);
      }
    }
    if (!p.exchange && p.calls && (!definition.tools.empty() || !p.delegates.empty()))
      definition.tools.push_back({"ask_user"});
    folders_->SetPreset(definition);
    auto registration = p.exchange ? exchange_->Register(std::move(definition)) :
                                     kit::AgentRegistration{.definition = std::move(definition)};
    auto registered = runtime_->RegisterAgent(std::move(registration));
    if (!registered.Succeeded()) return registered;
    registered_presets_.insert(id);
  }
  presets_ = std::move(loaded);
  return Result::Success();
}

void AgentAppState::SavePreset(Preset p) {
  if (busy || !profile_ || phase.Get() != Phase::Ready) return;
  error = std::nullopt;
  if (p.family.empty() && !p.version) p.family = kit::NewCommandId().value;
  else if (!presets_.contains(p.Ref().id)) {
    error = InvalidPreset();
    return;
  }
  ++p.version;
  if (presets_.contains(p.Ref().id) || !Valid(p, presets_) || !CanUseModel(p) || Disabled(p.model)) {
    error = InvalidPreset();
    return;
  }
  busy = true;
  tasks_.Launch([self = shared_from_this(), p = std::move(p)]() -> huxerui::Task<void> {
    const auto id = p.Ref().id;
    const auto key = std::string(prefix) + id.value;
    auto encoded = Encode(p);
    auto saved = co_await self->profile_->insert(key, encoded);
    if (!saved.Succeeded()) self->error = saved.Error();
    else {
      self->profile_->settings[key] = std::move(encoded);
      self->presets_.emplace(id, p);
      ++self->settings_revision;
    }
    self->FinishOperation();
  });
}

void AgentAppState::StartPreset(kit::AgentId id, bool in_folder) {
  const auto found = presets_.find(id);
  if (found == presets_.end() || !CanStartPreset(found->second)) return;
  const auto current = Folder();
  if (in_folder && (found->second.tools == PresetTools::None || !current || current->path.empty() || !CanOpenFolder())) return;
  auto folder = in_folder ? std::optional{current->id} : std::nullopt;
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), id, folder]() -> huxerui::Task<void> {
    auto chat = co_await self->CreateConversationAsync(folder, id);
    if (!chat.Succeeded()) self->error = chat.Error();
    else if (self->phase.Get() == Phase::Ready && !self->pending_open_) self->conversation = chat.Value();
    self->FinishOperation();
  });
}

} // namespace ariamist
