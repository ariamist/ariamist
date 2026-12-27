#include <app_resources.h>
#include <algorithm>
#include <charconv>
#include <map>
#include "ui/design.h"
#include "ui/notifications.h"
#include "ui/provider.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
import ariamist.mcp;
#else
#include "agent/runtime.h"
#include "mcp/catalog.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

StringResource HostError(const kit::AgentError& error) {
  using enum kit::ErrorCode;
  if (error.provider_code == "project_busy") return app::strings::project_busy;
  if (error.provider_code == "project_invalid") return app::strings::project_invalid;
  if (error.provider_code == "invalid_preset") return app::strings::preset_invalid;
  if (error.provider_code == "preset_model") return app::strings::preset_model;
  if (error.provider_code == "default_model") return app::strings::switch_default;
  if (error.provider_code == "keyring_locked") return app::strings::unlock_keyring;
  if (error.provider_code == "awaiting_approval") return app::strings::await_approval;
  switch (error.code) {
    case Conflict: case CursorExpired: return app::strings::refresh_item;
    case ResultUnknown: case CommitUncertain: return app::strings::check_result;
    case PersistenceFailure: return app::strings::storage_error;
    case PermissionDenied: return app::strings::check_permission;
    case NotFound: return app::strings::restore_item;
    case InvalidArgument: return app::strings::invalid_input;
    case Unsupported: return app::strings::unsupported;
    case Busy: return app::strings::in_use;
    case DeadlineExceeded: return app::strings::timed_out;
    case RateLimited: return app::strings::rate_limit;
    default: return app::strings::check_settings;
  }
}

namespace {

StringResource ConnectionError(kit::ErrorCode code) {
  using enum kit::ErrorCode;
  switch (code) {
    case InvalidArgument: return app::strings::bad_endpoint;
    case PermissionDenied: return app::strings::auth_error;
    case RateLimited: return app::strings::rate_limit;
    case DeadlineExceeded: return app::strings::timed_out;
    case ProtocolError: return app::strings::incomplete;
    case AlreadyClosed: return app::strings::test_cancelled;
    default: return app::strings::connection_failed;
  }
}

[[huxerui::composable]]
View ModelFeedback() {
  const auto state = UseService<AgentAppState>();
  switch (state->notice.Get()) {
    case ModelNotice::None: return View{};
    case ModelNotice::Saved: return StatusBanner(BannerTone::Success, app::strings::model_saved);
    case ModelNotice::MemoryOnly: return StatusBanner(BannerTone::Warning, app::strings::memory_only);
    case ModelNotice::Testing:
      return StatusBannerView(BannerTone::Info, Row {
        ProgressCircle().With(Frame{.width = 12.0F, .height = 12.0F}),
        Text(app::strings::testing, TextRole::Label),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    case ModelNotice::Cancelled: return StatusBanner(BannerTone::Info, app::strings::test_cancelled);
    case ModelNotice::Failed:
      return StatusBanner(BannerTone::Error, ConnectionError(state->test_error));
    case ModelNotice::Connected: {
      const auto& caps = state->tested_capabilities;
      auto summary = UseString(app::strings::connected);
      if (caps.image_input) summary += " · " + UseString(app::strings::images_cap);
      if (caps.file_input) summary += " · " + UseString(app::strings::files_cap);
      if (caps.structured_output) summary += " · " + UseString(app::strings::structured_cap);
      return StatusBanner(BannerTone::Success, std::move(summary));
    }
  }
  return View{};
}

struct WireProtocol {
  std::string_view id;
  std::string_view label;
  std::string_view default_provider;
  std::string_view default_url;
};

constexpr WireProtocol wire_protocols[] = {
    {"chat-completions", "OpenAI Chat Completions", "openai", "https://api.openai.com/v1"},
    {"responses", "OpenAI Responses", "openai", "https://api.openai.com/v1"},
    {"messages", "Anthropic Messages", "anthropic", "https://api.anthropic.com/v1"},
    {"generate-content", "Gemini GenerateContent", "google", "https://generativelanguage.googleapis.com/v1beta"},
    {"interactions", "Gemini Interactions", "google", "https://generativelanguage.googleapis.com/v1beta"},
};

struct ChatDialect {
  std::string_view provider;
  std::string_view label;
};

constexpr ChatDialect chat_dialects[] = {
    {"openai", "OpenAI"},
    {"deepseek", "DeepSeek"},
    {"zhipu", "GLM"},
    {"google", "Gemini"},
    {"compatible", "Compatible"},
};

struct ProviderPreset {
  std::string_view id;
  std::string_view label;
  std::string_view protocol;
  std::string_view provider;
  std::string_view base_url;
  // Generated image IDs initialize dynamically. Never copy one during static initialization.
  const ImageResource& logo;
  std::string_view suggestions;
  bool custom = false;
};

constexpr ProviderPreset provider_presets[] = {
    {"openai", "OpenAI", "chat-completions", "openai",
     "https://api.openai.com/v1", app::images::brand_openai, "gpt-5.4,gpt-5-mini"},
    {"deepseek", "DeepSeek", "chat-completions", "deepseek",
     "https://api.deepseek.com", app::images::brand_deepseek, "deepseek-flash,deepseek-v4-pro"},
    {"glm-cn", "GLM (bigmodel.cn)", "chat-completions", "zhipu",
     "https://open.bigmodel.cn/api/paas/v4", app::images::brand_zhipu, "GLM-5.4,GLM-5.3-Flash"},
    {"glm-zai", "GLM (z.ai)", "chat-completions", "zhipu",
     "https://api.z.ai/api/paas/v4", app::images::brand_zai, "GLM-5.4,GLM-5.3-Flash"},
    {"glm-code", "GLM Coding Plan (CN)", "chat-completions", "zhipu",
     "https://open.bigmodel.cn/api/coding/paas/v4", app::images::brand_zhipu, "GLM-5.4,GLM-5.3-Flash"},
    {"zai-code", "Z.ai Coding Plan", "chat-completions", "zhipu",
     "https://api.z.ai/api/coding/paas/v4", app::images::brand_zai, "GLM-5.4,GLM-5.3-Flash"},
    {"anthropic", "Anthropic Claude", "messages", "anthropic",
     "https://api.anthropic.com/v1", app::images::brand_anthropic, "claude-opus-5-5,claude-sonnet-5-5"},
    {"gemini", "Google Gemini", "generate-content", "google",
     "https://generativelanguage.googleapis.com/v1beta", app::images::brand_gemini, "gemini-4-carbon,gemini-4-neon"},
    {"gemini-chat", "Gemini (OpenAI Chat)", "chat-completions", "google",
     "https://generativelanguage.googleapis.com/v1beta/openai", app::images::brand_gemini, "gemini-4-carbon"},
    {"kimi-cn", "Kimi (moonshot.cn)", "chat-completions", "compatible",
     "https://api.moonshot.cn/v1", app::images::brand_moonshot, "kimi-k3.1-pro,kimi-k3"},
    {"kimi-global", "Kimi Global (moonshot.ai)", "chat-completions", "compatible",
     "https://api.moonshot.ai/v1", app::images::brand_moonshot, "kimi-k3.1-pro,kimi-k3"},
    {"kimi-code", "Kimi Code (CN)", "chat-completions", "compatible",
     "https://api.kimi.com/coding/v1", app::images::brand_kimi, "k3.1-pro,k3"},
    {"kimi-code-global", "Kimi Code (Global)", "chat-completions", "compatible",
     "https://api.kimi.ai/coding/v1", app::images::brand_kimi, "k3.1-pro,k3"},
    {"minimax", "MiniMax", "messages", "anthropic",
     "https://api.minimaxi.com/anthropic/v1", app::images::brand_minimax, "MiniMax-M4,MiniMax-M3.1-Flash"},
    {"minimax-plan", "MiniMax M-Plan", "messages", "anthropic",
     "https://api.minimax.cn/anthropic/v1", app::images::brand_minimax, "MiniMax-M4,MiniMax-M3.1-Flash"},
    {"minimax-global", "MiniMax (Global)", "messages", "anthropic",
     "https://api.minimax.io/anthropic/v1", app::images::brand_minimax, "MiniMax-M4,MiniMax-M3.1-Flash"},
    {"qwen", "Qwen (CN)", "chat-completions", "compatible",
     "https://dashscope.aliyuncs.com/compatible-mode/v1", app::images::brand_qwen, "qwen3.8-max,qwen3.8-flash"},
    {"qwen-global", "Qwen (Global)", "chat-completions", "compatible",
     "https://dashscope-intl.aliyuncs.com/compatible-mode/v1", app::images::brand_qwen, "qwen3.8-max,qwen3.8-flash"},
    {"qwen-code", "Qwen Coding Plan", "chat-completions", "compatible",
     "https://coding.dashscope.aliyuncs.com/v1", app::images::brand_qwen, "qwen3.7-plus"},
    {"qwen-plan", "Qwen Token Plan", "chat-completions", "compatible",
     "https://token-plan.cn-beijing.maas.aliyuncs.com/compatible-mode/v1", app::images::brand_qwen, "qwen3.8-max,qwen3.8-flash"},
    {"mimo", "Xiaomi MiMo", "chat-completions", "compatible",
     "https://api.xiaomimimo.com/v1", app::images::brand_xiaomimimo, "mimo-v2.6-pro,mimo-v2.6-flash"},
    {"mimo-plan", "MiMo Token Plan", "chat-completions", "compatible",
     "https://token-plan-cn.xiaomimimo.com/v1", app::images::brand_xiaomimimo, "mimo-v2.6-pro,mimo-v2.6-flash"},
    {"tokenhub", "Tencent TokenHub (CN)", "chat-completions", "compatible",
     "https://tokenhub.tencentmaas.com/v1", app::images::brand_tencent, "hy3,minimax-m4"},
    {"tokenhub-global", "Tencent TokenHub (Global)", "chat-completions", "compatible",
     "https://tokenhub-intl.tencentmaas.com/v1", app::images::brand_tencent, "hy3,glm-5.4"},
    {"ark", "Volcengine Ark", "chat-completions", "compatible",
     "https://ark.cn-beijing.volces.com/api/v3", app::images::brand_volcengine, "doubao-seed-2-1-pro-260915"},
    {"ark-code", "Volcengine Coding Plan", "chat-completions", "compatible",
     "https://ark.cn-beijing.volces.com/api/coding/v3", app::images::brand_volcengine, "doubao-seed-2.1-pro"},
    {"ark-plan", "Volcengine Agent Plan", "chat-completions", "compatible",
     "https://ark.cn-beijing.volces.com/api/plan/v3", app::images::brand_volcengine, "doubao-seed-2.1-pro"},
    {"step", "StepFun", "chat-completions", "compatible",
     "https://api.stepfun.com/v1", app::images::brand_stepfun, "step-5-preview,step-3.7-flash"},
    {"step-plan", "StepFun Step Plan", "messages", "anthropic",
     "https://api.stepfun.com/step_plan/v1", app::images::brand_stepfun, "step-5-preview,step-3.7-flash"},
    {"openrouter", "OpenRouter", "chat-completions", "compatible",
     "https://openrouter.ai/api/v1", app::images::brand_openrouter, ""},
    {"siliconflow", "SiliconFlow", "chat-completions", "compatible",
     "https://api.siliconflow.cn/v1", app::images::brand_siliconcloud, "deepseek-ai/DeepSeek-V4-Flash"},
    {"siliconflow-global", "SiliconFlow (Global)", "chat-completions", "compatible",
     "https://api.siliconflow.com/v1", app::images::brand_siliconcloud, ""},
    {"opencode-go", "OpenCode Go", "chat-completions", "compatible",
     "https://opencode.ai/zen/go/v1", app::images::brand_opencode, "minimax-m3.1-flash"},
    {"opencode-zen", "OpenCode Zen", "chat-completions", "compatible",
     "https://opencode.ai/zen/v1", app::images::brand_opencode, "kimi-k3"},
    {"xai", "xAI (Grok)", "chat-completions", "compatible",
     "https://api.x.ai/v1", app::images::brand_xai, "grok-4.7"},
    {"mistral", "Mistral AI", "chat-completions", "compatible",
     "https://api.mistral.ai/v1", app::images::brand_mistral, "mistral-large-latest"},
    {"groq", "Groq", "chat-completions", "compatible",
     "https://api.groq.com/openai/v1", app::images::brand_groq, ""},
    {"together", "Together AI", "chat-completions", "compatible",
     "https://api.together.xyz/v1", app::images::brand_together, ""},
    {"fireworks", "Fireworks AI", "chat-completions", "compatible",
     "https://api.fireworks.ai/inference/v1", app::images::brand_fireworks, ""},
    {"modelscope", "ModelScope", "chat-completions", "compatible",
     "https://api-inference.modelscope.cn/v1", app::images::brand_modelscope, ""},
    {"ollama", "Ollama (Local)", "chat-completions", "compatible",
     "http://127.0.0.1:11434/v1", app::images::brand_ollama, ""},
    {"lmstudio", "LM Studio (Local)", "chat-completions", "compatible",
     "http://127.0.0.1:1234/v1", app::images::brand_lmstudio, ""},
    {"custom", "", "", "", "", app::images::ic_agents, "", true},
};

const ProviderPreset& PresetFor(const std::string& base) {
  for (const auto& preset : provider_presets)
    if (!preset.custom && base == preset.base_url) return preset;
  return provider_presets[std::size(provider_presets) - 1];
}

int WireProtocolIndex(std::string_view protocol) {
  for (int i = 0; i < std::size(wire_protocols); ++i) {
    if (wire_protocols[i].id == protocol) return i;
  }
  return 0;
}

int ChatDialectIndex(std::string_view provider) {
  for (int i = 0; i < std::size(chat_dialects); ++i) {
    if (chat_dialects[i].provider == provider) return i;
  }
  return std::size(chat_dialects) - 1;
}

std::string EffortText(const std::string& effort) {
  if (effort.empty()) return "Default (provider)";
  if (effort == "none") return "Off / Minimal";
  if (effort == "low") return "Low";
  if (effort == "medium") return "Medium";
  if (effort == "high") return "High";
  return effort;
}

std::string ProviderLabel(const ProviderInfo& info, const std::string& base) {
  if (!info.name.empty()) return info.name;
  const auto& preset = PresetFor(base);
  if (!preset.custom) return std::string(preset.label);
  return base;
}

} // namespace

[[huxerui::composable]]
View SettingsPanel(std::vector<View> fields, View actions) {
  return DialogFrame(DialogSize::Standard, std::move(fields), std::move(actions));
}

namespace {

std::optional<std::uint32_t> TokenLimit(std::string_view text) {
  if (text.empty()) return 0;
  std::uint32_t value = 0;
  const auto end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc{} || result.ptr != end || !value) return {};
  return value;
}

void ToggleEffort(State<ModelEfforts> disabled, const std::string& id, const std::string& level, bool enabled) {
  auto next = disabled.Get();
  auto& list = next[id];
  std::erase(list, level);
  if (!enabled) list.push_back(level);
  if (list.empty()) next.erase(id);
  disabled = std::move(next);
}

[[huxerui::composable]]
View EffortChecks(std::string id, const ProviderInfo& info, const std::string& active,
                  State<ModelEfforts> custom, State<ModelEfforts> disabled) {
  auto field = UseState(TextEditingValue{});
  const auto levels = info.EffortLevels(id, active);
  std::vector<View> checks;
  for (const auto& level : levels) {
    checks.push_back(Checkbox(EffortText(level), info.EffortEnabled(id, level))
        .OnChanged([disabled, id, level](bool on) { ToggleEffort(disabled, id, level, on); })
        .Key("effort-" + level));
  }
  auto add = [field, custom, disabled, id, levels] {
    const auto level = field->text;
    if (!ValidEffort(level)) return;
    if (std::ranges::find(levels, level) == levels.end()) {
      auto next = custom.Get();
      next[id].push_back(level);
      custom = std::move(next);
    }
    ToggleEffort(disabled, id, level, true);
    field = TextEditingValue{};
  };
  return Column {
    Text(app::strings::effort_choices, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
    checks.empty() ? View{} : Flow(std::move(checks)).With(Spacing(10.0F)),
    Row {
      TextField(field).Variant(TextFieldVariant::Outlined).Placeholder(app::strings::effort_edit)
          .OnChanged([field](const TextEditingValue& value) { field = value; })
          .OnSubmitted(add).With(Grow()).Key("provider-custom-effort"),
      ActionIcon(app::images::ic_plus, app::strings::effort_add, add, false, ValidEffort(field->text), "add-effort"),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    field->text.empty() || ValidEffort(field->text) ? View{} :
        Text(app::strings::effort_hint, TextRole::Label).With(Foreground(UseTheme().colors.error)),
  }.With(Spacing(6.0F), Padding(EdgeInsets{.bottom = 8.0F, .left = 20.0F}), CrossAlign(CrossAxisAlignment::Stretch))
      .Key("model-reasoning-effort");
}

[[huxerui::composable]]
View ProviderEditor(ProviderAccount account_data, std::function<void()> close, bool embedded) {
  const auto& models = account_data.models;
  const bool adding = models.empty();
  const ModelVersion input = adding ? ModelVersion{} : models.front();
  std::vector<std::string> initial_names;
  for (const auto& model : models) initial_names.push_back(model.endpoint.model);
  auto ids = UseState(initial_names);
  auto expanded = UseState(initial_names.size() == 1 ? initial_names.front() : std::string{});
  auto state = UseService<AgentAppState>();
  constexpr int custom_index = static_cast<int>(std::size(provider_presets)) - 1;
  int initial_provider = 0;
  if (!input.endpoint.protocol.empty()) {
    initial_provider = custom_index;
    for (int i = 0; i < custom_index; ++i) {
      const auto& preset = provider_presets[i];
      if (input.endpoint.protocol == preset.protocol && input.endpoint.provider == preset.provider &&
          input.endpoint.base_url.value_or("") == preset.base_url) {
        initial_provider = i;
        break;
      }
    }
  }
  auto selected_preset = UseState(initial_provider);
  auto selected_protocol = UseState(WireProtocolIndex(input.endpoint.protocol.empty()
      ? provider_presets[initial_provider].protocol : input.endpoint.protocol));
  auto selected_dialect = UseState(ChatDialectIndex(input.endpoint.protocol == "chat-completions"
      ? input.endpoint.provider : provider_presets[initial_provider].provider));
  auto images = UseState(input.image_input);
  auto custom = UseState(account_data.info.custom_efforts);
  auto disabled = UseState(account_data.info.disabled_efforts);
  auto catalog = UseState(EffortCatalog{input.endpoint.base_url.value_or(""), account_data.info.efforts});

  const auto& wire = wire_protocols[selected_protocol.Get()];
  const std::string protocol(wire.id);
  std::string provider_tag(wire.default_provider);
  if (protocol == "chat-completions") provider_tag = std::string(chat_dialects[selected_dialect.Get()].provider);
  const bool supports_images = protocol == "chat-completions" || protocol == "generate-content" ||
                               protocol == "interactions";
  auto name = UseState(TextEditingValue{});
  auto url = UseState(TextEditingValue::FromText(input.endpoint.base_url.value_or(std::string(wire.default_url))));
  auto token = UseState(TextEditingValue{});
  auto context = UseState(TextEditingValue::FromText(input.context_window ? std::to_string(input.context_window) : ""));
  auto output = UseState(TextEditingValue::FromText(input.max_output_tokens ? std::to_string(input.max_output_tokens) : ""));
  const auto window = TokenLimit(context->text);
  const auto cap = TokenLimit(output->text);
  const bool limits_valid = window && cap && (!*window || *cap < *window);
  const auto base = ProviderBase(url->text);
  const bool reuse = !input.credential_ref.empty() && input.endpoint.provider == provider_tag &&
      input.endpoint.protocol == protocol && input.endpoint.base_url == base;
  const auto& saved = account_data.info;
  auto account = UseState(TextEditingValue::FromText(saved.name));
  auto list_url = UseState(TextEditingValue::FromText(saved.models_url));
  auto balance_url = UseState(TextEditingValue::FromText(saved.balance_url));
  auto balance_field = UseState(TextEditingValue::FromText(saved.balance_field));
  auto post = UseState(saved.post);
  auto advanced = UseState(false);
  ProviderInfo info{account->text, list_url->text, balance_url->text, balance_field->text, post.Get(), saved.id};
  ProviderQuery query{base, protocol, info};
  const bool urls_valid = !ProviderUrls(query).empty() && !ProviderUrls({base, protocol, info, true}).empty() &&
                          (!post.Get() || !balance_url->text.empty());
  auto names = ids.Get();
  for (const auto& id : SplitModels(name->text))
    if (std::ranges::find(names, id) == names.end()) names.push_back(id);
  for (const auto& id : names) {
    if (catalog->base == base)
      if (auto it = catalog->models.find(id); it != catalog->models.end()) info.efforts.emplace(*it);
    if (auto it = custom->find(id); it != custom->end()) info.custom_efforts.emplace(*it);
    if (auto it = disabled->find(id); it != disabled->end()) info.disabled_efforts.emplace(*it);
  }
  auto add_models = [ids, name, expanded, names] {
    if (names.size() > ids->size()) expanded = names.back();
    ids = names;
    name = TextEditingValue{};
  };
  std::vector<View> suggestions;
  if (base == provider_presets[selected_preset.Get()].base_url) {
    for (const auto& id : SplitModels(provider_presets[selected_preset.Get()].suggestions)) {
      if (std::ranges::find(names, id) != names.end()) continue;
      suggestions.push_back(CompactPillButton(id, [ids, expanded, id] {
        auto next = ids.Get();
        next.push_back(id);
        ids = std::move(next);
        expanded = id;
      }, app::images::ic_plus, false, true, "suggest/" + id));
    }
  }
  std::vector<View> model_rows;
  for (const auto& id : ids.Get()) {
    const bool open = expanded.Get() == id;
    View levels;
    if (open) {
      auto existing = std::ranges::find_if(models, [&](const auto& m) { return m.endpoint.model == id; });
      levels = EffortChecks(id, info, existing == models.end() ? "" : existing->reasoning_effort, custom, disabled);
    }
    model_rows.push_back(Column {
      Row {
        Row {
          Icon(open ? app::images::ic_chevron_down : app::images::ic_chevron_right),
          Text(id).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        }.With(Spacing(6.0F), Grow(), Frame{.height = 34.0F}, CrossAlign(CrossAxisAlignment::Center))
            .OnClick([expanded, id, open] { expanded = open ? std::string{} : id; }).Key("provider-model/" + id),
        ActionIcon(app::images::ic_trash, app::strings::provider_model_remove, [ids, expanded, id] {
          auto next = ids.Get();
          std::erase(next, id);
          ids = std::move(next);
          if (expanded.Get() == id) expanded = std::string{};
        }, false, true, "remove-model/" + id, 28.0F),
      }.With(CrossAlign(CrossAxisAlignment::Center)),
      std::move(levels),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key("model-row/" + id));
  }
  View dialect_field;
  if (protocol == "chat-completions") {
    dialect_field = Column {
      Text(app::strings::model_chat_dialect, TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(chat_dialects, static_cast<std::size_t>(selected_dialect.Get()), [](const ChatDialect& item) {
        return Text(StringVariant(item.label)).Key("model-dialect-" + std::string(item.provider));
      }).OnChanged([selected_dialect](std::size_t next) {
        selected_dialect = static_cast<int>(next);
      }).Key("model-chat-dialect"),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch));
  }

  auto saving = UseState(false);
  const bool valid = !state->busy && limits_valid && urls_valid && (reuse || !token->text.empty()) &&
                     !names.empty();
  auto submit = [=](bool test) {
    if (!valid) return;
    std::vector<ModelVersion> batch;
    for (const auto& id : names) {
      auto found = std::ranges::find_if(models, [&](const auto& m) { return m.endpoint.model == id; });
      ModelVersion model = found == models.end() ? ModelVersion{} : *found;
      model.endpoint = {provider_tag, id, protocol, base};
      model.credential_ref = input.credential_ref;
      model.image_input = supports_images && images.Get();
      if (!info.EffortEnabled(id, model.reasoning_effort)) model.reasoning_effort.clear();
      model.context_window = *window;
      model.max_output_tokens = *cap;
      batch.push_back(std::move(model));
    }
    if (test) {
      state->TestConnection(std::move(batch.front()), token->text);
      return;
    }
    saving = true;
    state->SaveProvider({info, std::move(batch)}, token->text);
    token = TextEditingValue{};
  };
  Lifecycle([state] { return [state] { state->CancelTest(); }; });
  Lifecycle([close, saving, busy = state->busy.Get(), notice = state->notice.Get(), failed = state->error->has_value()] {
    if (!saving.Get() || busy) return;
    if (!failed && (notice == ModelNotice::Saved || notice == ModelNotice::MemoryOnly)) {
      saving = false;
      close();
    } else {
      saving = false;
    }
  }, saving.Get(), state->busy.Get(), state->notice.Get(), state->error->has_value());

  std::vector<View> fields{
    embedded ? View{} : DialogHeader(adding ? app::strings::provider_new : app::strings::provider_edit),
    Column {
      Text(app::strings::model_provider, TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(provider_presets, static_cast<std::size_t>(selected_preset.Get()),
             [custom_label = UseString(app::strings::model_provider_custom)](const ProviderPreset& item) {
        const auto label = item.custom ? custom_label : std::string(item.label);
        return Row {
          Icon(item.logo, 18.0F),
          Text(label).LineLimit(1).Overflow(TextOverflow::Ellipsis),
        }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center), Semantics{.label = label})
            .Key("model-provider-" + std::string(item.id));
      }).OnChanged([selected_preset, selected_protocol, selected_dialect, url, images](std::size_t next) {
        const int idx = static_cast<int>(next);
        if (selected_preset.Get() == idx) return;
        const auto& next_preset = provider_presets[idx];
        const auto previous = provider_presets[selected_preset.Get()].base_url;
        selected_preset = idx;
        if (next_preset.custom) {
          if (url->text == previous) url = TextEditingValue{};
          return;
        }
        const int next_protocol = WireProtocolIndex(next_preset.protocol);
        if (next_protocol != selected_protocol.Get()) images = false;
        selected_protocol = next_protocol;
        if (next_preset.protocol == "chat-completions") selected_dialect = ChatDialectIndex(next_preset.provider);
        url = TextEditingValue::FromText(std::string(next_preset.base_url));
      }).Key("model-provider-select"),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    Column {
      Text(app::strings::model_protocol, TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(wire_protocols, static_cast<std::size_t>(selected_protocol.Get()), [](const WireProtocol& item) {
        return Text(StringVariant(item.label)).Key("model-wire-" + std::string(item.id));
      }).OnChanged([selected_protocol, images](std::size_t next) {
        const int next_index = static_cast<int>(next);
        if (next_index != selected_protocol.Get()) images = false;
        selected_protocol = next_index;
      }).Key("model-protocol-select"),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    dialect_field,
    TextField(url).Variant(TextFieldVariant::Outlined).Label(app::strings::base_url)
        .Placeholder(StringVariant(wire.default_url))
        .OnChanged([url](const TextEditingValue& value) { url = value; }).Key("model-url"),
    ProviderSecret(token, reuse ? input.credential_ref : "", base, "model-secret"),
    input.credential_ref.empty() ? View{} :
        Text(app::strings::provider_shared, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
    ProviderLookup(query, reuse ? input.credential_ref : "", token, ids, catalog)
        .Key("lookup/" + base + "/" + protocol),
    Row {
      TextField(name).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_ids)
          .Placeholder(app::strings::provider_models_hint)
          .OnChanged([name](const TextEditingValue& value) { name = value; })
          .OnSubmitted(add_models).With(Grow()).Key("model-name"),
      ActionIcon(app::images::ic_plus, app::strings::provider_model_add, add_models, false,
                 names.size() > ids->size(), "add-model-id"),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    suggestions.empty() ? View{} : Flow(std::move(suggestions)).With(Spacing(6.0F)),
    model_rows.empty() ? View{} : Column(std::move(model_rows)).With(CrossAlign(CrossAxisAlignment::Stretch)),
    TextField(account).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_name)
        .OnChanged([account](const TextEditingValue& value) { account = value; }).Key("provider-account"),
    SecondaryButton(app::strings::provider_api, [advanced] { advanced = !advanced.Get(); }, true, "provider-api"),
    advanced.Get() ? Column {
      TextField(list_url).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_models_url)
          .Placeholder(app::strings::provider_auto)
          .OnChanged([list_url](const TextEditingValue& value) { list_url = value; }).Key("provider-models-url"),
      TextField(balance_url).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_balance_url)
          .Placeholder(app::strings::provider_auto)
          .OnChanged([balance_url](const TextEditingValue& value) { balance_url = value; }).Key("provider-balance-url"),
      SettingRow(app::strings::provider_post, Switch(post.Get()).OnChanged([post](bool on) { post = on; })
          .Key("provider-balance-post")),
      TextField(balance_field).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_balance_field)
          .OnChanged([balance_field](const TextEditingValue& value) { balance_field = value; }).Key("provider-balance-field"),
      Text(app::strings::provider_origin, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch)) : View{},
    urls_valid ? View{} : Text(app::strings::provider_invalid, TextRole::Label).With(Foreground(UseTheme().colors.error)),
    Row {
      TextField(context).Variant(TextFieldVariant::Outlined).Label(app::strings::model_context_window)
          .OnChanged([context](const TextEditingValue& value) { context = value; })
          .With(Grow()).Key("model-context-window"),
      TextField(output).Variant(TextFieldVariant::Outlined).Label(app::strings::model_output_tokens)
          .OnChanged([output](const TextEditingValue& value) { output = value; })
          .With(Grow()).Key("model-max-output"),
    }.With(Spacing(8.0F)),
    Text(limits_valid ? app::strings::model_limits_hint : app::strings::model_limits_error, TextRole::Label)
        .With(Foreground(limits_valid ? UseTheme().colors.on_surface_variant : UseTheme().colors.error)),
    supports_images ? SectionCard({
      SettingRow(app::strings::image_capability, Switch(images.Get()).OnChanged([images](bool on) {
        images = on;
      }).Key("model-images")),
    }, 8.0F, 0.0F) : View{},
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
    ModelFeedback(),
  };
  View actions = Row {
    state->testing ? SecondaryButton(app::strings::cancel_test, [state] { state->CancelTest(); })
                   : SecondaryButton(app::strings::test_connection, [submit] { submit(true); }, valid, "probe"),
    Spacer(),
    SecondaryButton(app::strings::close, close, !saving.Get(), "provider-close"),
    Button(app::strings::save).OnClick([submit] { submit(false); }).With(Enabled{valid}).Key("provider-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center));
  if (!embedded) return DialogFrame(DialogSize::Standard, std::move(fields), std::move(actions));
  return Column {
    ScrollView {
      Row {
        Column(std::move(fields)).With(Grow(), Frame{.max_width = 640.0F}, Padding(18.0F),
            CrossAlign(CrossAxisAlignment::Stretch), Spacing(10.0F)),
      }.With(MainAlign(MainAxisAlignment::Center)),
    }.With(Grow(), ScrollBar()),
    Divider(),
    Row {
      Column { std::move(actions) }.With(Grow(), Frame{.max_width = 640.0F},
          Padding(EdgeInsets::Symmetric(18.0F, 10.0F)), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(MainAlign(MainAxisAlignment::Center)),
  }.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch)).Key("provider-editor");
}

void ShowProviderDialog(DialogHandle dialogs, ProviderAccount provider) {
  dialogs.Show([provider](DialogContext context) {
    return ProviderEditor(provider, [context] { context.Dismiss(); }, false);
  });
}

} // namespace

[[huxerui::composable]]
View CredentialPrompt(bool rejected) {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto model = rejected ? state->RejectedKey() : state->MissingKey();
  if (!model) return View{};
  return Button(StringVariant::Format(rejected ? app::strings::replace_key : app::strings::enter_key,
                                      state->Describe(model->ref))).OnClick([=] {
    dialog.Show([state, model, rejected](DialogContext context) {
      auto key = UseState(TextEditingValue{});
      auto apply = [=] {
        if (state->UseTemporaryKey(model->ref, key->text)) {
          key = TextEditingValue{};
          context.Dismiss();
        }
      };
      return DialogFrame(DialogSize::Standard, {
        DialogHeader(state->Describe(model->ref), model->endpoint.base_url.value_or("")),
        StatusBanner(rejected ? BannerTone::Error : BannerTone::Warning,
                     rejected ? app::strings::rejected_key : app::strings::temporary_key),
        ProviderSecret(key, {}, {}, "restore-secret", apply),
      }, Row {
        Spacer(),
        SecondaryButton(app::strings::cancel, [context] { context.Dismiss(); }),
        Button(app::strings::use_key).OnClick(apply).With(Enabled{!key->text.empty() && !state->busy}).Key("apply-secret"),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
    });
  }).Key(rejected ? "replace-key" : "enter-key");
}

[[huxerui::composable]]
std::optional<View> RunFeedback() {
  auto state = UseService<AgentAppState>();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->runs.empty()) return {};
  const auto root = std::ranges::find_if(snapshot->runs.rbegin(), snapshot->runs.rend(),
                                         [](const auto& run) { return !run.parent; });
  if (root == snapshot->runs.rend()) return {};
  const auto& last = *root;
  if (last.state != kit::RunState::Failed || !last.failure) return {};
  using enum kit::ErrorCode;
  auto code = last.failure->code;
  if (code == Conflict && last.failure->provider_code == "expired_plan") return Text(app::strings::change_conflict);
  if (code == Conflict && last.failure->provider_code == "skill_changed")
    return Text(app::strings::skill_changed);
  if (code == PermissionDenied && state->RejectedKey()) return CredentialPrompt(true);
  if (code == ResultUnknown || code == CommitUncertain) return Text(app::strings::check_result);
  if (code == BudgetExceeded) return Text(app::strings::preset_budget);
  if (code == RateLimited) return Text(app::strings::wait_retry);
  if (last.failure->provider_code == "stream_interrupted") return Text(app::strings::interrupted);
  if (code == DeadlineExceeded || code == ProtocolError || code == ProviderFailure || code == PermissionDenied)
    return Text(ConnectionError(code));
  return {};
}

namespace {

enum SettingsSection { kGeneral = 0, kModels = 1, kInstructions = 2, kMcp = 3, kAbout = 4, kPlugins = 5, kTerminal = 6 };

struct ChoiceItem {
  std::string key;
  StringResource label;
  std::string literal;
};

View ChoiceText(const ChoiceItem& item) {
  if (!item.literal.empty()) return Text(item.literal).Key(item.key);
  return Text(item.label).Key(item.key);
}

[[huxerui::composable]]
View GeneralSection(bool show_header = true) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  const auto notifications = UseApplication().LocalNotifications();
  const auto tasks = UseTaskScope();
  auto requesting = UseState(false);
  auto denied = UseState(false);
  const auto theme_pref = state->Preference("theme");
  const auto appearance = state->Preference("appearance");
  const auto language = state->Preference("language");
  const std::vector<ChoiceItem> themes{
      {"theme-ink", app::strings::theme_ink, ""},
      {"theme-modern", app::strings::theme_modern, ""},
  };
  const std::size_t theme_index = theme_pref == "modern" ? 1 : 0;

  const std::vector<ChoiceItem> appearances{
      {"appearance-system", app::strings::system, ""},
      {"appearance-light", app::strings::light, ""},
      {"appearance-dark", app::strings::dark, ""},
  };
  const std::size_t app_index = appearance == "light" ? 1 : appearance == "dark" ? 2 : 0;

  const std::vector<ChoiceItem> languages{
      {"lang-system", app::strings::system, ""},
      {"lang-en", app::strings::system, "English"},
      {"lang-zh", app::strings::system, "中文"},
  };
  const std::size_t lang_index = language == "en" ? 1 : language == "zh" ? 2 : 0;

  const bool sidebar_shown = state->Preference("sidebar") != "hidden";
  const bool right_shown = state->Preference("right_sidebar") == "visible";
  const bool queue_default = state->Preference("send_mode") == "queue";
  const std::vector<ChoiceItem> send_modes{
      {"send-mode-steer", app::strings::send_mode_steer, ""},
      {"send-mode-queue", app::strings::send_mode_queue, ""},
  };

  std::vector<View> items;
  if (show_header) items.push_back(DialogHeader(app::strings::settings_general));
  items.push_back(SettingsList({
      SettingRow(app::strings::theme,
          Select(themes, theme_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("theme", idx == 1 ? "modern" : "ink");
              }).With(Frame{.width = 176.0F}).Key("setting-theme"),
          app::strings::settings_theme_desc),
      SettingRow(app::strings::appearance,
          Select(appearances, app_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("appearance", idx == 1 ? "light" : idx == 2 ? "dark" : "system");
              }).With(Frame{.width = 176.0F}).Key("setting-appearance"),
          app::strings::settings_appearance_desc),
      SettingRow(app::strings::language,
          Select(languages, lang_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("language", idx == 1 ? "en" : idx == 2 ? "zh" : "system");
              }).With(Frame{.width = 176.0F}).Key("setting-language"),
          app::strings::settings_language_desc),
      SettingRow(app::strings::settings_send_mode,
          Select(send_modes, queue_default ? 1 : 0, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("send_mode", idx == 1 ? "queue" : "steer");
              }).With(Frame{.width = 176.0F}).Key("setting-send-mode"),
          app::strings::settings_send_mode_desc),
      SettingRow(app::strings::settings_notifications,
          Switch(state->Preference("task_notifications") == "on").OnChanged([=](bool on) {
            denied = false;
            if (!on) {
              state->SetPreference("task_notifications", "off");
              return;
            }
            requesting = true;
            tasks.Launch([=]() -> Task<void> {
              bool allowed = false;
              try {
                allowed = co_await EnableTaskNotifications(notifications);
              } catch (const std::exception&) {
                allowed = false;
              }
              requesting = false;
              denied = !allowed;
              if (allowed) state->SetPreference("task_notifications", "on");
            });
          }).With(Enabled{!requesting.Get() && !state->busy}).Key("setting-notifications"),
          denied.Get() ? app::strings::settings_notifications_error : app::strings::settings_notifications_desc),
    }));
  items.push_back(SectionTitle(app::strings::settings_layout_section).With(Padding(EdgeInsets{.top = 12.0F})));
  items.push_back(SettingsList({
      SettingRow(app::strings::settings_show_sidebar,
          Switch(sidebar_shown).OnChanged([state](bool on) {
            state->SetPreference("sidebar", on ? "visible" : "hidden");
          }).Key("setting-sidebar")),
      SettingRow(app::strings::settings_show_right,
          Switch(right_shown).OnChanged([state, workspace](bool on) {
            state->SetPreference("right_sidebar", on ? "visible" : "hidden");
            workspace->show_right_sidebar = on;
          }).Key("setting-right-sidebar")),
    }));

#if ARIAMIST_DESKTOP
  const auto tray = UseApplication().SystemTray();
  const bool tray_available = tray.IsAvailable();
  const bool tray_enabled = state->Preference("tray_enabled") != "off";
  const bool min_to_tray = state->Preference("minimize_to_tray") != "off";
  const bool close_to_tray = state->Preference("close_action") == "tray";
  const std::vector<ChoiceItem> close_choices{
      {"close-quit", app::strings::settings_close_quit, ""},
      {"close-tray", app::strings::settings_close_tray, ""},
  };
  items.push_back(Row {
    SectionTitle(app::strings::settings_tray_section).With(Grow()),
    Badge(tray_available ? app::strings::settings_tray_ready : app::strings::settings_tray_unavailable,
          tray_available ? BadgeTone::Success : BadgeTone::Neutral),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center), Padding(EdgeInsets{.top = 12.0F})));
  items.push_back(SettingsList({
    SettingRow(app::strings::settings_tray_enabled,
        Switch(tray_enabled).OnChanged([state](bool on) {
          state->SetPreference("tray_enabled", on ? "on" : "off");
        }).Key("setting-tray-enabled"),
        app::strings::settings_tray_desc),
    SettingRow(app::strings::settings_minimize_tray,
        Switch(min_to_tray).OnChanged([state](bool on) {
          state->SetPreference("minimize_to_tray", on ? "on" : "off");
        }).With(Enabled{tray_enabled && tray_available}).Key("setting-minimize-tray"),
        app::strings::settings_minimize_desc),
    SettingRow(app::strings::settings_close_action,
        Select(close_choices, close_to_tray ? 1 : 0, ChoiceText)
            .OnChanged([state](std::size_t idx) {
              state->SetPreference("close_action", idx == 1 ? "tray" : "quit");
            }).With(Enabled{tray_enabled && tray_available}, Frame{.width = 176.0F}).Key("setting-close-action"),
        app::strings::settings_close_desc),
  }));
#endif
  return Column(std::move(items)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View ModelsSection(bool show_header = true, std::function<void(ProviderAccount)> open = {}) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto echo = UseString(app::strings::local_echo);
  std::vector<View> rows;
  const auto available = state->Models();
  const auto current = state->Preference("default_model");
  std::size_t selected = 0;
  for (std::size_t i = 0; i < available.size(); ++i)
    if (available[i].ref.id.value == current) selected = i;
  if (!available.empty()) {
    rows.push_back(SettingRow(app::strings::default_model,
        Select(available, selected, [state, echo](const ModelVersion& model) {
          return Text(model.ref.id.value == "ariamist.echo" ? echo : state->Describe(model.ref))
              .LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).Key("default/" + model.ref.id.value);
        }).OnChanged([state, available](std::size_t index) {
          state->SelectModel(available.at(index).ref.id, false);
        }).Key("provider-default")));
  }
  for (const auto& provider : state->Providers()) {
    const auto& models = provider.models;
    const auto& first = models.front();
    const auto& credential = first.credential_ref;
    const auto& info = provider.info;
    const auto base = first.endpoint.base_url.value_or("");
    const auto label = ProviderLabel(info, base);
    const auto& theme = UseTheme();
    auto edit = [dialogs, state, provider, open] {
      state->notice = ModelNotice::None;
      state->error = std::nullopt;
      if (open) open(provider);
      else ShowProviderDialog(dialogs, provider);
    };
    auto remove = [dialogs, state, id = info.id, label] {
      dialogs.Show(app::strings::delete_provider, StringVariant::Format(app::strings::delete_provider_reason, label),
                   app::strings::delete_action, app::strings::cancel, [state, id] {
        state->DeleteProvider(id);
      });
    };
    std::vector<View> model_rows;
    bool is_default = false;
    for (const auto& model : models) {
      const bool selected_model = model.ref.id.value == current;
      is_default |= selected_model;
      model_rows.push_back(Row {
        Text(model.endpoint.model, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        selected_model ? Badge(app::strings::default_model, BadgeTone::Accent) :
            ActionIcon(app::images::ic_check, app::strings::provider_use_default, [state, id = model.ref.id] {
              state->SelectModel(id, false);
            }, false, !state->busy && !state->Disabled(model.ref.id), "make-default/" + model.ref.id.value, 28.0F),
      }.With(CrossAlign(CrossAxisAlignment::Center), Spacing(6.0F), Frame{.height = 30.0F})
          .Key("account-model/" + model.ref.id.value));
    }
    rows.push_back(Column {
      Row {
        Icon(PresetFor(base).logo, 22.0F, theme.colors.on_surface),
        Text(label, TextRole::Title).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
        is_default ? Badge(app::strings::provider_default, BadgeTone::Accent) :
            Badge(std::to_string(models.size()), BadgeTone::Neutral),
        ActionIcon(app::images::ic_settings, app::strings::provider_edit, edit, false,
                   !state->busy && !state->Disabled(first.ref.id), "provider-edit", 30.0F),
        ActionIcon(app::images::ic_trash, app::strings::delete_provider, remove, false, !state->busy, "provider-delete", 30.0F),
      }.With(CrossAlign(CrossAxisAlignment::Center), Spacing(6.0F)),
      label == base ? View{} : Text(base, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
          .With(Foreground(theme.colors.on_surface_variant)),
      Column(std::move(model_rows)).With(CrossAlign(CrossAxisAlignment::Stretch)),
      // Old single-model accounts can be disabled in profiles created before provider settings.
      models.size() == 1 && state->Disabled(first.ref.id) ?
          SecondaryButton(app::strings::enable, [state, model = first.ref.id] {
            state->SetModelEnabled(model, true);
          }, !state->busy, "provider-enable") : View{},
      BalanceButton({base, first.endpoint.protocol, info, true}, credential)
          .Key("balance/" + credential + "/" + info.balance_url + "/" + info.balance_field + (info.post ? "/POST" : "/GET")),
    }.With(Spacing(5.0F), Padding(EdgeInsets{.top = 12.0F}), CrossAlign(CrossAxisAlignment::Stretch))
        .Key("provider-group/" + info.id));
  }
  if (rows.empty()) {
    rows.push_back(Text(state->next->model && state->next->model->id.value == "ariamist.echo" ?
        echo : state->model_label.Get(), TextRole::Label));
  }
  if (!state->Models().empty()) {
    rows.push_back(NavRow(app::images::ic_agents, app::strings::presets,
        [dialogs] { dialogs.Show(PresetsDialog); }, true, "settings-presets"));
  }
  return Column {
    show_header ? DialogHeader(app::strings::settings_models) : View{},
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
    SettingsList(std::move(rows)),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View InstructionsSection(bool show_header = true) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  const auto& theme = UseTheme();
  const auto& rules = state->Projects().rules;
  return Column {
    show_header ? DialogHeader(app::strings::settings_instructions) : View{},
    Column {
      Row {
        Text(app::strings::user_rules, TextRole::Label).With(Grow()),
        Badge(std::to_string(rules.size()) + " / 16384 B",
              rules.size() > 16384 ? BadgeTone::Danger : BadgeTone::Neutral),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
      Text(rules.empty() ? StringVariant(app::strings::settings_rules_empty) : StringVariant(rules),
           TextRole::Label)
          .LineLimit(6).Overflow(TextOverflow::Ellipsis)
          .With(Foreground(theme.colors.on_surface_variant)),
      Row {
        Spacer(),
        SecondaryButton(app::strings::settings_edit_rules,
                        [dialogs] { dialogs.Show([](DialogContext d) { return RuleEditor(d, {}); }); }),
      },
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View McpSection(bool show_header = true) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  const auto& theme = UseTheme();
  auto servers = state->McpServers();
  std::vector<View> card{
    Row {
      Text(app::strings::mcp_servers, TextRole::Label).With(Grow()),
      Badge(StringVariant::Format(app::strings::settings_mcp_count, std::to_string(servers.size())),
            servers.empty() ? BadgeTone::Neutral : BadgeTone::Accent),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  };
  if (servers.empty()) {
    card.push_back(Text(app::strings::inspector_no_mcp, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)));
  } else {
    for (const auto& server : servers) {
      auto status = !server.enabled ? app::strings::mcp_off : server.online ? app::strings::mcp_online : app::strings::mcp_offline;
      const auto tone = !server.enabled ? BadgeTone::Neutral : server.online ? BadgeTone::Success : BadgeTone::Warning;
      card.push_back(Row {
        Text(server.address, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        Badge(status, tone),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
    }
  }
  card.push_back(Row {
    Spacer(),
    Button(app::strings::settings_mcp_manage).OnClick([dialogs] { dialogs.Show(McpDialog); }).Key("mcp-settings"),
  });
  return Column {
    show_header ? DialogHeader(app::strings::mcp_servers) : View{},
    SettingsList(std::move(card)),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View AboutSection(bool show_header = true) {
  const auto& theme = UseTheme();
  std::string env = "C++23";
#if ARIAMIST_USE_MODULES
  env += " · Modules";
#else
  env += " · Headers";
#endif
#if ARIAMIST_WEB_STORAGE
  env += " · IndexedDB";
#elif ARIAMIST_HAS_SQLITE
  env += " · SQLite";
#endif
#if ARIAMIST_DESKTOP
  env += " · Desktop";
#endif
  return Column {
    show_header ? DialogHeader(app::strings::settings_about) : View{},
    SettingsList({
      Row {
        Image(app::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 36.0F, .height = 36.0F}),
        Column {
          Text("Ariamist " ARIAMIST_VERSION, TextRole::Title),
          Text(app::strings::settings_about_tagline, TextRole::Label)
              .With(Foreground(theme.colors.on_surface_variant)),
        }.With(Grow(), Spacing(2.0F)),
      }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Center)),
      Row {
        Text(app::strings::settings_environment, TextRole::Label).With(Grow(), Foreground(theme.colors.on_surface_variant)),
        Badge(env, BadgeTone::Neutral),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    }),
#if ARIAMIST_DESKTOP
    SectionTitle(app::strings::settings_updates).With(Padding(EdgeInsets{.top = 12.0F})),
    UpdateSettings(),
#endif
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

StringResource SettingsSectionTitle(int section) {
  switch (section) {
    case kModels: return app::strings::settings_models;
    case kInstructions: return app::strings::settings_instructions;
    case kMcp: return app::strings::mcp_servers;
    case kTerminal: return app::strings::settings_terminal;
    case kAbout: return app::strings::settings_about;
    case kPlugins: return app::strings::plugins;
    default: return app::strings::settings_general;
  }
}

#if ARIAMIST_DESKTOP
[[huxerui::composable]]
View TerminalSection(bool show_header = true) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto shells = UseState(std::vector<ShellOption>{});
  auto loaded = UseState(false);
  auto scan_rev = UseState(0);
  Lifecycle([state, tasks, shells, loaded] {
    auto worker = tasks.Launch([state, shells, loaded]() -> Task<void> {
      auto found = co_await state->AvailableShells();
      shells = std::move(found);
      loaded = true;
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, scan_rev.Get());

  const std::string saved = state->Preference("default_shell");
  const auto list = shells.Get();
  std::vector<ChoiceItem> items;
  std::vector<std::string> ids;
  items.push_back({"shell-system", app::strings::settings_shell_system, ""});
  ids.push_back("");
  std::size_t selected = 0;
  bool saved_found = saved.empty();
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i].id == saved) {
      selected = ids.size();
      saved_found = true;
    }
    items.push_back({"shell-" + std::to_string(i), app::strings::settings_shell_system, list[i].label});
    ids.push_back(list[i].id);
  }
  const bool missing = loaded.Get() && !saved_found;
  if (missing) {
    selected = ids.size();
    const auto separator = saved.find_last_of("/\\");
    items.push_back({"shell-missing", app::strings::settings_shell_system, saved.substr(separator + 1)});
    ids.push_back(saved);
  }

  std::vector<View> rows;
  if (show_header) rows.push_back(DialogHeader(app::strings::settings_terminal));
  if (missing) {
    rows.push_back(StatusBanner(BannerTone::Warning, app::strings::settings_shell_missing, "shell-missing-banner"));
  }
  rows.push_back(SettingRow(
      app::strings::settings_default_shell,
      Row {
        Select(items, selected, ChoiceText)
            .OnChanged([state, ids](std::size_t idx) {
              if (idx < ids.size()) state->SetPreference("default_shell", ids[idx]);
            })
            .With(Enabled{loaded.Get()}, Frame{.width = 220.0F})
            .Key("setting-default-shell"),
        ActionIcon(app::images::ic_refresh, app::strings::settings_shell_refresh,
                   [scan_rev] { scan_rev = scan_rev.Get() + 1; }, false, true, "setting-shell-refresh", 26.0F),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
      app::strings::settings_default_shell_desc));
  return Column(std::move(rows)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
#endif

[[huxerui::composable]]
View SettingsSectionBody(int section, std::function<void(ProviderAccount)> open) {
  switch (section) {
    case kModels: return ModelsSection(false, open);
    case kInstructions: return InstructionsSection(false);
    case kMcp: return McpSection(false);
#if ARIAMIST_DESKTOP
    case kTerminal: return TerminalSection(false);
#endif
    case kAbout: return AboutSection(false);
    case kPlugins: return PluginsSection();
    default: return GeneralSection(false);
  }
}

} // namespace

[[huxerui::composable]]
View SettingsNav() {
  auto workspace = UseService<Workspace>();
  const int current = workspace->settings_section.Get();
  auto item = [&](int idx, ImageResource icon, StringResource label, std::string key) {
    return NavRow(icon, label, [workspace, idx] { workspace->settings_section = idx; },
                  true, std::move(key), current == idx);
  };
  return Column {
    NavRow(app::images::ic_arrow_left, app::strings::back_to_chats,
           [workspace] { workspace->show_settings = false; }, true, "settings-back"),
    Column {
      item(kGeneral, app::images::ic_settings, app::strings::settings_general, "settings-nav-general"),
      item(kModels, app::images::ic_agents, app::strings::settings_models, "settings-nav-models"),
      item(kInstructions, app::images::ic_file_text, app::strings::settings_instructions, "settings-nav-instructions"),
      item(kMcp, app::images::ic_plug, app::strings::mcp_servers, "settings-nav-mcp"),
#if ARIAMIST_DESKTOP
      item(kTerminal, app::images::ic_terminal, app::strings::settings_terminal, "settings-nav-terminal"),
#endif
#if ARIAMIST_HAS_PLUGINS
      item(kPlugins, app::images::ic_plugin, app::strings::plugins, "settings-nav-plugins"),
#endif
      item(kAbout, app::images::ic_info, app::strings::settings_about, "settings-nav-about"),
    }.With(Spacing(3.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    Spacer(),
  }.With(
      CrossAlign(CrossAxisAlignment::Stretch),
      Spacing(8.0F),
      Padding(EdgeInsets::Symmetric(8.0F, 8.0F))
  );
}

[[huxerui::composable]]
View SettingsPage() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  const bool compact = UseCompactWorkspace();
  const auto& theme = UseTheme();
  const int section = workspace->settings_section.Get();
  auto select = UseEnvironment<SelectStyle>();
  select.background = WithAlpha(theme.colors.on_surface, 0.06F);
  select.border = Border{Color::Transparent(), 0.0F};
  select.trigger_shadow.reset();
  select.corner_radii = CornerRadii{8.0F};
  select.minimum_height = 36.0F;
  auto editor = UseState(std::shared_ptr<ProviderAccount>{});
  const bool editing = section == kModels && editor.Get() != nullptr;
  Lifecycle([editor, section] {
    if (section != kModels) editor = std::shared_ptr<ProviderAccount>{};
  }, section);
  auto open = [dialogs, state, editor](ProviderAccount provider) {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
#if ARIAMIST_DESKTOP
    editor = std::make_shared<ProviderAccount>(std::move(provider));
#else
    ShowProviderDialog(dialogs, std::move(provider));
#endif
  };
  auto close = [editor] { editor = std::shared_ptr<ProviderAccount>{}; };
  View compact_nav;
  if (compact) {
    auto style = UseEnvironment<ChipStyle>();
    style.normal.background = Color::Transparent();
    style.normal.border = Border{Color::Transparent(), 0.0F};
    style.selected.background = WithAlpha(theme.colors.on_surface, 0.09F);
    style.selected.foreground = theme.colors.on_surface;
    style.selected.border = style.normal.border;
    style.minimum_height = 34.0F;
    style.padding = EdgeInsets::Symmetric(10.0F, 6.0F);
    const auto tab = [workspace, section](int id, std::string key) {
      return Chip(SettingsSectionTitle(id), section == id)
          .OnChanged([workspace, id](bool) { workspace->settings_section = id; }).Key(std::move(key));
    };
    compact_nav = ProvideEnvironment(std::move(style), Flow {
      tab(kGeneral, "settings-nav-general"),
      tab(kModels, "settings-nav-models"),
      tab(kInstructions, "settings-nav-instructions"),
      tab(kMcp, "settings-nav-mcp"),
#if ARIAMIST_DESKTOP
      tab(kTerminal, "settings-nav-terminal"),
#endif
#if ARIAMIST_HAS_PLUGINS
      tab(kPlugins, "settings-nav-plugins"),
#endif
      tab(kAbout, "settings-nav-about"),
    }.With(Spacing(4.0F)));
  }
  View body;
  if (editing) {
    body = ProvideEnvironment(std::move(select), ProviderEditor(*editor.Get(), close, true));
  } else {
    body = ScrollView {
      Row {
        Column {
          compact ? std::move(compact_nav) : View{},
          ProvideEnvironment(DividerStyle{theme.colors.outline, 1.0F},
              ProvideEnvironment(std::move(select), SettingsSectionBody(section, open))),
        }.With(
            Frame{.max_width = 640.0F},
            Grow(),
            Padding(EdgeInsets::Symmetric(20.0F, 18.0F)),
            Spacing(12.0F),
            CrossAlign(CrossAxisAlignment::Stretch)
        ),
      }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Start)),
    }.With(Grow(1.0F), ScrollBar());
  }
  return Column {
    Row {
      editing ? ActionIcon(app::images::ic_arrow_left, app::strings::close, close, false, !state->busy, "back-to-providers", 28.0F) :
      compact ? ActionIcon(app::images::ic_arrow_left, app::strings::back_to_chats,
                           [workspace] { workspace->show_settings = false; }, false, true, "settings-back", 28.0F)
              : View{},
      Text(editing ? (editor.Get()->models.empty() ? app::strings::provider_new : app::strings::provider_edit)
                   : SettingsSectionTitle(section), TextRole::Title)
          .LineLimit(1)
          .Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Foreground(theme.colors.on_surface)),
      section == kModels && !editing && !state->Models().empty()
          ? SecondaryButton(app::strings::provider_new, [open] { open({}); }, true, "add-model")
          : View{},
    }.With(
        Frame{.height = kHeaderHeight},
        Spacing(8.0F),
        Padding(EdgeInsets::Symmetric(compact ? 12.0F : 18.0F, 0.0F)),
        CrossAlign(CrossAxisAlignment::Center),
        Background(theme.colors.surface)
    ),
    std::move(body),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface)).Key("settings-page");
}

[[huxerui::composable]]
View SettingsDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto edit = [dialogs, state] {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
    ShowProviderDialog(dialogs, {});
  };
  return DialogFrame(DialogSize::Wide, {
    GeneralSection(),
    ModelsSection(),
    McpSection(),
    AboutSection(),
  }, Row {
    state->Models().empty() ? View{} : SecondaryButton(app::strings::provider_new, edit),
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}

namespace {

[[huxerui::composable]]
View CustomEffort(DialogContext dialog, ModelVersion model) {
  auto state = UseService<AgentAppState>();
  auto field = UseState(TextEditingValue::FromText(model.reasoning_effort));
  auto apply = [state, model, dialog, field] {
    if (state->busy || !ValidEffort(field->text)) return;
    state->SetReasoningEffort(model, field->text);
    dialog.Dismiss();
  };
  return DialogFrame(DialogSize::Compact, {
    DialogHeader(app::strings::effort_edit, model.endpoint.model),
    TextField(field).Variant(TextFieldVariant::Outlined).Placeholder("xhigh")
        .OnChanged([field](const TextEditingValue& value) { field = value; })
        .OnSubmitted(apply).Key("custom-effort"),
    Text(app::strings::effort_hint, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick(apply).With(Enabled{!state->busy && ValidEffort(field->text)})
        .Key("apply-effort"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View EffortPicker(ModelVersion model) {
  auto state = UseService<AgentAppState>();
  auto anchor = UseViewHandle();
  auto menu = UseMenu();
  auto dialogs = UseDialog();
  const auto label = model.reasoning_effort.empty() ? UseString(app::strings::effort_title)
                                                   : EffortText(model.reasoning_effort);
  return CompactPillButton(label, [=] {
    auto info = ProviderInfo::Decode(state->Preference("provider/" + model.credential_ref));
    std::vector<MenuEntry> entries;
    const auto& id = model.endpoint.model;
    auto levels = info.EffortLevels(id, model.reasoning_effort);
    levels.insert(levels.begin(), std::string{});
    for (const auto& effort : levels) {
      if (!info.EffortEnabled(id, effort)) continue;
      entries.emplace_back(MenuItem(EffortText(effort), [state, model, effort] {
        state->SetReasoningEffort(model, effort);
      }).Checked(model.reasoning_effort == effort));
    }
    entries.emplace_back(MenuSection{});
    entries.emplace_back(MenuItem(app::strings::effort_custom, [dialogs, model] {
      dialogs.Show([model](DialogContext dialog) { return CustomEffort(dialog, model); });
    }));
    menu.Show(anchor, std::move(entries), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
  }, app::images::ic_chevron_down, false, !state->busy, "effort-picker").With(anchor);
}

std::vector<MenuEntry> ModelMenu(const std::shared_ptr<AgentAppState>& state, const std::string& echo) {
  const bool grouped = state->Preference("model_layout") != "flat";
  std::vector<MenuEntry> entries;
  entries.emplace_back(MenuItem(grouped ? app::strings::models_flat : app::strings::models_group, [state, grouped] {
    state->SetPreference("model_layout", grouped ? "flat" : "grouped");
  }));
  entries.emplace_back(MenuSection{});
  auto item = [state](const ModelVersion& model, const std::string& label) {
    return MenuItem(label, [state, id = model.ref.id] { state->SelectModel(id, true); })
        .Checked(state->next->model == model.ref);
  };
  auto providers = state->Providers();
  std::map<std::string, int> counts;
  std::map<std::string, int> model_counts;
  for (const auto& provider : providers) {
    ++counts[ProviderLabel(provider.info, provider.models.front().endpoint.base_url.value_or(""))];
    for (const auto& model : provider.models) ++model_counts[model.endpoint.model];
  }
  std::vector<std::pair<std::string, MenuEntry>> flat;
  for (auto& provider : providers) {
    std::string label = ProviderLabel(provider.info, provider.models.front().endpoint.base_url.value_or(""));
    if (counts[label] > 1) {
      const auto& id = provider.info.id;
      label += " · " + id.substr(id.size() > 6 ? id.size() - 6 : 0);
    }
    std::vector<MenuEntry> children;
    std::ranges::sort(provider.models, {}, [](const auto& m) { return m.endpoint.model; });
    for (const auto& model : provider.models) {
      if (state->Disabled(model.ref.id)) continue;
      const auto& name = model.endpoint.model;
      if (grouped) children.emplace_back(item(model, name));
      else flat.emplace_back(name, item(model, model_counts[name] > 1 ? name + " · " + label : name));
    }
    if (!children.empty()) entries.emplace_back(MenuItem(label, std::move(children)));
  }
  std::ranges::stable_sort(flat, {}, &std::pair<std::string, MenuEntry>::first);
  for (auto& row : flat) entries.push_back(std::move(row.second));
  for (const auto& model : state->Models()) {
    if (!model.ref.id.value.starts_with("user-") || model.credential_ref.empty())
      entries.emplace_back(item(model, model.ref.id.value == "ariamist.echo" ? echo : state->Describe(model.ref)));
  }
  return entries;
}

} // namespace

[[huxerui::composable]]
View ModelPicker(std::optional<kit::RunStartBinding>) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto anchor = UseViewHandle();
  auto menu = UseMenu();
  const auto echo = UseString(app::strings::local_echo);
  const auto next = state->MissingSelection() ? UseString(app::strings::choose_model)
                    : state->next->model && state->next->model->id.value == "ariamist.echo" ? echo : state->model_label.Get();
  const auto& theme = UseTheme();
  const auto& draft = workspace->drafts[state->active->value];
  std::optional<ModelVersion> selected_model;
  if (state->next->model) {
    for (const auto& model : state->Models()) {
      if (model.ref.id == state->next->model->id && model.ref.id.value.starts_with("user-")) selected_model = model;
    }
  }
  return Flow {
    ComposerAddMenu(),
    Row {
      Text(next, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Foreground(theme.colors.on_surface)),
      Icon(app::images::ic_chevron_down, 11.0F, theme.colors.on_surface_variant),
    }.With(anchor, Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(8.0F, 4.0F)), Frame{.min_height = 26.0F},
           CornerRadius(13.0F), SurfaceHover(theme, 13.0F), Enabled{!state->busy})
        .OnClick([state, anchor, menu, echo] {
          menu.Show(anchor, ModelMenu(state, echo), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
        }).Key("model-picker"),
    selected_model ? EffortPicker(*selected_model) : View{},
    !draft.skills->empty() ? Badge("skills/" + draft.skills->front().id.value, BadgeTone::Accent) : View{},
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

} // namespace ariamist
