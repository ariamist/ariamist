#include <app_resources.h>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <map>
#include <set>
#include <utility>
#include "ui/design.h"
#include "ui/effort_track.h"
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

// Keep the single-color symbols for navigation. Gallery artwork must bypass
// Icon's automatic foreground tint, including the two Kimi theme variants.
[[huxerui::composable]]
View ProviderCardLogo(const ImageResource& logo) {
  using namespace app::images;
  struct Pair {
    const ImageResource& symbol;
    const ImageResource& artwork;
  };
  static constexpr Pair brands[] = {
    {brand_anthropic, brand_claude_color},
    {brand_deepseek, brand_deepseek_color},
    {brand_fireworks, brand_fireworks_color},
    {brand_gemini, brand_gemini_color},
    {brand_kimi, brand_kimi_color},
    {brand_minimax, brand_minimax_color},
    {brand_mistral, brand_mistral_color},
    {brand_modelscope, brand_modelscope_color},
    {brand_moonshot, brand_kimi_color},
    {brand_openrouter, brand_openrouter_color},
    {brand_qwen, brand_qwen_color},
    {brand_siliconcloud, brand_siliconcloud_color},
    {brand_stepfun, brand_stepfun_color},
    {brand_tencent, brand_tencent_color},
    {brand_together, brand_together_color},
    {brand_volcengine, brand_volcengine_color},
    {brand_zhipu, brand_zhipu_color},
  };
  const auto& theme = UseTheme();
  for (const auto& brand : brands) {
    if (logo != brand.symbol) continue;
    const bool dark_kimi = brand.artwork == brand_kimi_color && theme.brightness == ThemeBrightness::Dark;
    return Image(dark_kimi ? brand_kimi_color_dark : brand.artwork)
        .Fit(ImageFit::Contain).With(Frame{.width = 22.0F, .height = 22.0F});
  }
  return Icon(logo, 22.0F, theme.colors.on_surface);
}

const ProviderPreset& PresetFor(const std::string& base) {
  for (const auto& preset : provider_presets)
    if (!preset.custom && ProviderKeyScope(base) == preset.base_url) return preset;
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

StringVariant EffortText(const std::string& effort, std::string_view protocol) {
  if (effort.empty()) return app::strings::effort_auto;
  if (effort == "none") {
    const bool minimal = protocol == "generate-content" || protocol == "interactions";
    return minimal ? app::strings::effort_minimal : app::strings::effort_none;
  }
  if (effort == "low") return app::strings::effort_low;
  if (effort == "medium") return app::strings::effort_medium;
  if (effort == "high") return app::strings::effort_high;
  return effort;
}

std::string ProviderLabel(const ProviderInfo& info, const std::string& base) {
  if (!info.name.empty()) return info.name;
  const auto& preset = PresetFor(base);
  if (!preset.custom) return std::string(preset.label);
  return base;
}

std::map<std::string, std::string> ProviderLabels(const std::vector<ProviderAccount>& providers) {
  std::map<std::string, std::string> labels;
  std::map<std::string, int> counts;
  for (const auto& provider : providers) {
    auto& label = labels[provider.info.id];
    label = ProviderLabel(provider.info, provider.models.front().endpoint.base_url.value_or(""));
    ++counts[label];
  }
  for (auto& [id, label] : labels) {
    if (counts[label] > 1) label += " · " + id.substr(id.size() > 6 ? id.size() - 6 : 0);
  }
  return labels;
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

struct ModelDraft {
  TextEditingValue context;
  TextEditingValue output;
  bool images = false;
  bool enabled = true;

  bool Valid() const {
    const auto window = TokenLimit(context.text);
    const auto cap = TokenLimit(output.text);
    return window && cap && (!*window || *cap < *window);
  }
  bool operator==(const ModelDraft&) const = default;
};

using ModelDrafts = std::map<std::string, ModelDraft>;

void ResetImageInputs(State<ModelDrafts> drafts) {
  drafts.Update([](ModelDrafts& entries) {
    for (auto& [id, draft] : entries) draft.images = false;
  });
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
View EffortChecks(std::string id, const ProviderInfo& info, std::string_view protocol, const std::string& active,
                  State<ModelEfforts> custom, State<ModelEfforts> disabled) {
  auto field = UseState(TextEditingValue{});
  const auto levels = info.EffortLevels(id, active);
  std::vector<View> checks;
  for (const auto& level : levels) {
    checks.push_back(Checkbox(EffortText(level, protocol), info.EffortEnabled(id, level))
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
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key("model-reasoning-effort");
}

[[huxerui::composable]]
View ModelControls(std::string id, State<std::string> probed, bool ready, std::function<void()> test,
                   bool enabled, std::function<void(bool)> toggle) {
  auto state = UseService<AgentAppState>();
  const bool testing = state->testing && probed.Get() == id;
  return Row {
    ActionIcon(testing ? app::images::ic_window_close : app::images::ic_plug,
               testing ? app::strings::cancel_test : app::strings::test_connection,
               [state, probed, id, test, testing] {
                 if (testing) return state->CancelTest();
                 probed = id;
                 test();
               }, false, testing || (ready && !state->busy), "probe/" + id, 28.0F),
    Switch(enabled).OnChanged(std::move(toggle))
        .With(Enabled{!state->busy}, Tooltip(enabled ? app::strings::disable : app::strings::enable))
        .Key("model-enabled/" + id),
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View ProviderEditor(ProviderAccount account_data, View navigation, std::function<void()> reload,
                    std::function<void()> discard) {
  const auto& models = account_data.models;
  const bool adding = models.empty();
  const ModelVersion input = adding ? ModelVersion{} : models.front();
  std::vector<std::string> initial_names;
  ModelDrafts initial_drafts;
  std::map<std::string, const ModelVersion*> existing;
  for (const auto& model : models) {
    existing.emplace(model.endpoint.model, &model);
    initial_names.push_back(model.endpoint.model);
    initial_drafts[model.endpoint.model] = {
        TextEditingValue::FromText(model.context_window ? std::to_string(model.context_window) : ""),
        TextEditingValue::FromText(model.max_output_tokens ? std::to_string(model.max_output_tokens) : ""),
        model.image_input};
  }
  auto drafts = UseState(std::move(initial_drafts));
  auto ids = UseState(initial_names);
  auto expanded = UseState(initial_names.size() == 1 ? initial_names.front() : std::string{});
  auto state = UseService<AgentAppState>();
  constexpr int custom_index = static_cast<int>(std::size(provider_presets)) - 1;
  auto selected_preset = UseState(-1);
  auto search = UseState(TextEditingValue{});
  auto selected_protocol = UseState(WireProtocolIndex(input.endpoint.protocol));
  auto selected_dialect = UseState(ChatDialectIndex(input.endpoint.protocol == "messages" &&
      ProviderKeyScope(input.endpoint.base_url.value_or("")) == "https://api.deepseek.com" ? "deepseek" : input.endpoint.provider));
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
  auto url = UseState(TextEditingValue::FromText(ProviderBase(
      input.endpoint.base_url.value_or(std::string(wire.default_url)), protocol)));
  auto token = UseState(TextEditingValue{});
  auto key_changed = UseState(false);
  auto key_failed = UseState(false);
  auto tasks = UseTaskScope();
  // ProviderEditor is unmounted when switching accounts. Load once per editor,
  // and never replace an edit with a delayed vault response.
  Lifecycle([state, tasks, token, key_changed, key_failed, credential = input.credential_ref,
             address = input.endpoint.base_url.value_or("")] {
    if (credential.empty()) return;
    tasks.Launch([=]() -> Task<void> {
      auto result = co_await state->ProviderKeyAsync(credential, address);
      if (key_changed.Get() || !token->text.empty()) co_return;
      if (result.Succeeded()) token = TextEditingValue::FromText(std::move(result).Value());
      else key_failed = true;
    });
  });
  const auto base = ProviderBase(url->text, protocol);
  const bool reuse = !input.credential_ref.empty() && input.endpoint.base_url &&
      ProviderKeyScope(*input.endpoint.base_url) == ProviderKeyScope(base);
  const bool connection_changed = input.endpoint.provider != provider_tag || input.endpoint.protocol != protocol ||
      input.endpoint.base_url != base;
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
  const bool limits_valid = std::ranges::all_of(names, [&](const auto& id) {
    auto it = drafts->find(id);
    return it == drafts->end() || it->second.Valid();
  });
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
  if (adding && selected_preset.Get() >= 0 && ProviderKeyScope(base) == provider_presets[selected_preset.Get()].base_url) {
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
  auto probed = UseState(std::string{});
  const auto notice = state->notice.Get();
  const bool probe_feedback = notice == ModelNotice::Testing || notice == ModelNotice::Connected ||
                              notice == ModelNotice::Failed || notice == ModelNotice::Cancelled;
  const bool has_key = key_changed.Get() ? !token->text.empty() : reuse;
  const bool valid = limits_valid && urls_valid && has_key && !names.empty();
  const auto options = info.Encode();
  auto initial_info = saved;
  if (adding && selected_preset.Get() >= 0) initial_info.name = provider_presets[selected_preset.Get()].label;
  bool dirty = key_changed.Get() || names.size() != models.size() || options != initial_info.Encode() ||
               (adding ? selected_preset.Get() >= 0 && url->text != provider_presets[selected_preset.Get()].base_url : connection_changed);
  std::vector<ModelVersion> batch;
  std::set<std::string> initially_disabled;
  std::vector<View> model_rows;
  for (const auto& id : names) {
    View details;
    const auto it = drafts->find(id);
    const bool valid_limits = it == drafts->end() || it->second.Valid();
    const auto draft = it == drafts->end() ? ModelDraft{} : it->second;
    const auto found = existing.find(id);
    auto& model = batch.emplace_back(found == existing.end() ? ModelVersion{} : *found->second);
    model.endpoint = {provider_tag, id, protocol, base};
    model.credential_ref = input.credential_ref;
    model.context_window = TokenLimit(draft.context.text).value_or(0);
    model.max_output_tokens = TokenLimit(draft.output.text).value_or(0);
    model.image_input = supports_images && draft.images;
    if (!info.EffortEnabled(id, model.reasoning_effort)) model.reasoning_effort.clear();
    if (found == existing.end()) {
      dirty = true;
      if (!draft.enabled) initially_disabled.insert(id);
    } else {
      const auto& old = *found->second;
      dirty |= !valid_limits || model.context_window != old.context_window ||
               model.max_output_tokens != old.max_output_tokens || model.image_input != old.image_input;
      existing.erase(found);
    }
    // Pending IDs in the text field are saved too, but only accepted IDs have rows.
    if (batch.size() > ids->size()) continue;
    const auto& ref = model.ref.id;
    const bool open = expanded.Get() == id;
    if (open) {
      auto limits = Row {
        TextField(draft.context).Variant(TextFieldVariant::Outlined).Label(app::strings::model_context_window)
            .OnChanged([drafts, id](const TextEditingValue& value) {
              drafts.Update([&](ModelDrafts& rows) { rows[id].context = value; });
            }).With(Grow()).Key("model-context-window"),
        TextField(draft.output).Variant(TextFieldVariant::Outlined).Label(app::strings::model_output_tokens)
            .OnChanged([drafts, id](const TextEditingValue& value) {
              drafts.Update([&](ModelDrafts& rows) { rows[id].output = value; });
            }).With(Grow()).Key("model-max-output"),
      }.With(Spacing(8.0F));
      details = Column {
        std::move(limits),
        Text(valid_limits ? app::strings::model_limits_hint : app::strings::model_limits_error, TextRole::Label)
            .With(Foreground(valid_limits ? UseTheme().colors.on_surface_variant : UseTheme().colors.error)),
        supports_images ? SettingRow(app::strings::image_capability, Switch(draft.images)
            .OnChanged([drafts, id](bool on) {
              drafts.Update([&](ModelDrafts& rows) { rows[id].images = on; });
            }).Key("model-images")) : View{},
        EffortChecks(id, info, wire.id, model.reasoning_effort, custom, disabled),
      }.With(Spacing(8.0F), Padding(EdgeInsets{.bottom = 8.0F, .left = 20.0F}),
             CrossAlign(CrossAxisAlignment::Stretch)).Key("model-options/" + id);
    } else if (!valid_limits) {
      details = Text(app::strings::model_limits_error, TextRole::Label)
          .With(Foreground(UseTheme().colors.error)).Key("model-error/" + id);
    }
    model_rows.push_back(Column {
      Row {
        Row {
          Icon(open ? app::images::ic_chevron_down : app::images::ic_chevron_right),
          Text(id).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        }.With(Spacing(6.0F), Grow(), Frame{.height = 34.0F}, CrossAlign(CrossAxisAlignment::Center))
            .OnClick([expanded, id, open] { expanded = open ? std::string{} : id; }).Key("provider-model/" + id),
        ModelControls(id, probed, has_key && !token->text.empty() && urls_valid && valid_limits,
            [state, token, model] { state->TestConnection(model, token->text); },
            ref.value.empty() ? draft.enabled : !state->Disabled(ref),
            [state, drafts, id, ref](bool on) {
              if (!ref.value.empty()) return state->SetModelEnabled(ref, on);
              drafts.Update([&](ModelDrafts& rows) { rows[id].enabled = on; });
            }),
        ActionIcon(app::images::ic_trash, app::strings::provider_model_remove, [ids, expanded, id] {
          auto next = ids.Get();
          std::erase(next, id);
          ids = std::move(next);
          if (expanded.Get() == id) expanded = std::string{};
        }, false, !state->busy, "remove-model/" + id, 28.0F),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
      probe_feedback && probed.Get() == id ? ModelFeedback().Key("probe-result/" + id) : View{},
      std::move(details),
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

  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto saving = UseState(false);
  auto pending = UseState(std::make_shared<std::function<void()>>()).Get();
  auto exit = UseState(std::make_shared<Workspace::ProviderExit>()).Get();
  std::string removed;
  for (const auto& [id, _] : existing) {
    if (!removed.empty()) removed += ", ";
    removed += id;
  }
  auto save_failed = UseState(false);
  Lifecycle([save_failed] { save_failed = false; },
            options, protocol, provider_tag, url->text, token->text, ids.Get(), drafts.Get());
  auto confirm_removal = UseState(false);
  *exit = [=](std::function<void()> next) {
    if (saving.Get() || state->busy) return;
    if (!dirty) {
      if (next) next();
      return;
    }
    if (!valid) {
      if (next) dialogs.Show(app::strings::provider_discard_title, app::strings::provider_discard_reason,
                             app::strings::provider_discard, app::strings::provider_continue, next);
      return;
    }
    auto save = [=] {
      if (saving.Get() || state->busy) return;
      *pending = [reload, next, token, key_changed, key_failed, submitted = token->text] {
        if (token->text == submitted) {
          key_changed = false;
          key_failed = false;
        }
        reload();
        if (next) next();
      };
      save_failed = false;
      saving = true;
      state->SaveProvider({info, batch}, key_changed.Get() ? token->text : std::string{}, initially_disabled);
    };
    if (removed.empty()) return save();
    confirm_removal = true;
    dialogs.Show(app::strings::provider_model_remove, StringVariant::Format(app::strings::provider_remove_reason, removed),
                 app::strings::delete_action, app::strings::provider_continue, save);
  };
  Lifecycle([state, workspace, exit] {
    workspace->provider_exit = exit;
    return [state, workspace, exit] {
      if (workspace->provider_exit.lock() == exit) workspace->provider_exit.reset();
      state->CancelTest();
    };
  });
  // Only complete model IDs leave the editor automatically. Navigation also accepts pending text.
  const bool can_save = dirty && valid && name->text.empty() && !saving.Get() && !save_failed.Get() && !state->busy;
  Lifecycle([=] {
    if (!can_save || (confirm_removal.Get() && !removed.empty())) return std::function<void()>{[] {}};
    auto worker = tasks.Launch([exit]() -> Task<void> {
      co_await Delay(std::chrono::milliseconds(750));
      (*exit)({});
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, can_save, options, protocol, provider_tag, url->text, token->text, ids.Get(), drafts.Get());
  Lifecycle([pending, saving, save_failed, confirm_removal,
             busy = state->busy.Get(), notice = state->notice.Get(),
             failed = state->error->has_value()] {
    if (!saving.Get() || busy) return;
    auto finish = std::exchange(*pending, {});
    saving = false;
    if (!failed && (notice == ModelNotice::Saved || notice == ModelNotice::MemoryOnly)) {
      confirm_removal = false;
      if (finish) finish();
    } else {
      save_failed = true;
    }
  }, saving.Get(), state->busy.Get(), state->notice.Get(), state->error->has_value());

  if (adding && selected_preset.Get() < 0) {
    const auto& theme = UseTheme();
    auto lower = [](std::string text) {
      for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      return text;
    };
    const auto term = lower(search->text);
    std::vector<View> cards;
    for (int i = -1; i < custom_index; ++i) {
      const int idx = i < 0 ? custom_index : i;
      const auto& item = provider_presets[idx];
      const auto label = item.custom ? UseString(app::strings::model_provider_custom) : std::string(item.label);
      if (!lower(label + " " + std::string(item.id) + " " + std::string(item.base_url)).contains(term)) continue;
      cards.push_back(Row {
        ProviderCardLogo(item.logo),
        Text(label, TextRole::Label).LineLimit(2).Overflow(TextOverflow::Ellipsis).With(Grow()),
      }.With(Frame{.width = 178.0F, .height = 60.0F}, Padding(10.0F), Spacing(10.0F),
             CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface_container),
             CornerRadius(theme.shapes.medium), SurfaceHover(theme, theme.shapes.medium), Semantics{.label = label})
          .OnClick([=] {
            selected_protocol = WireProtocolIndex(item.protocol);
            selected_dialect = ChatDialectIndex(item.provider);
            url = TextEditingValue::FromText(std::string(item.base_url));
            account = TextEditingValue::FromText(std::string(item.label));
            selected_preset = idx;
          }).Key("model-provider-" + std::string(item.id)));
    }
    return Column {
      std::move(navigation),
      Column {
        TextField(search).Variant(TextFieldVariant::Outlined).Placeholder(app::strings::search_providers)
            .OnChanged([search](const TextEditingValue& value) { search = value; }).Key("provider-search"),
        ScrollView(Column {
          Spacer().With(Frame{.height = 12.0F}),
          cards.empty() ? View(Text(app::strings::provider_no_results)) : Flow(std::move(cards)).With(Spacing(10.0F)),
        }.With(Spacing(0.0F), CrossAlign(CrossAxisAlignment::Stretch)))
            .With(Grow(), ScrollBar()).Key("provider-gallery-scroll"),
      }.With(Grow(), Spacing(0.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(Grow(), Padding(18.0F), Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key("provider-gallery");
  }
  std::vector<View> fields{
    std::move(navigation),
    adding && UseCompactWorkspace() ? SecondaryButton(app::strings::model_provider, [workspace, discard] {
      workspace->LeaveProvider(discard);
    }, !state->busy, "back-to-providers") : View{},
    saved.id.empty() ? View{} : Row {
      Text(app::strings::provider_id, TextRole::Label),
      SelectionArea(Text(saved.id, TextRole::Label).Key("provider-id")).With(Grow()),
    }.With(Spacing(8.0F), Foreground(UseTheme().colors.on_surface_variant)),
    TextField(account).Variant(TextFieldVariant::Outlined).Label(app::strings::provider_name)
        .OnChanged([account](const TextEditingValue& value) { account = value; }).Key("provider-account"),
    Column {
      Text(app::strings::model_protocol, TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(wire_protocols, static_cast<std::size_t>(selected_protocol.Get()), [](const WireProtocol& item) {
        return Text(StringVariant(item.label)).Key("model-wire-" + std::string(item.id));
      }).OnChanged([selected_protocol, drafts, url](std::size_t next) {
        const int next_index = static_cast<int>(next);
        if (next_index == selected_protocol.Get()) return;
        ResetImageInputs(drafts);
        const auto address = ProviderBase(url->text, wire_protocols[next].id);
        if (address != ProviderBase(url->text)) url = TextEditingValue::FromText(address);
        selected_protocol = next_index;
      }).Key("model-protocol-select"),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    dialect_field,
    TextField(url).Variant(TextFieldVariant::Outlined).Label(app::strings::base_url)
        .Placeholder(StringVariant(wire.default_url))
        .OnChanged([url](const TextEditingValue& value) { url = value; }).Key("model-url"),
    ProviderSecret(token, key_changed, "model-secret").Key("provider-secret-field"),
    !key_changed.Get() && (key_failed.Get() || (!reuse && !input.credential_ref.empty()))
        ? Text(app::strings::provider_key_needed, TextRole::Label).With(Foreground(UseTheme().colors.error)) : View{},
    input.credential_ref.empty() ? View{} :
        Text(app::strings::provider_shared, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
    ProviderLookup(query, has_key, token, ids, catalog)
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
    state->notice.Get() == ModelNotice::MemoryOnly ? ModelFeedback() : View{},
    (dirty || saving.Get() || state->notice.Get() == ModelNotice::Saved) ?
        Text(saving.Get() || can_save ? app::strings::provider_saving : dirty ? app::strings::provider_pending :
             app::strings::provider_autosaved, TextRole::Label)
            .With(Foreground(UseTheme().colors.on_surface_variant)) : View{},
  };
  return Column {
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
    save_failed.Get() ? SecondaryButton(app::strings::provider_discard, discard, !state->busy, "discard-provider") : View{},
    ScrollView {
      Row {
        Column(std::move(fields)).With(Grow(), Frame{.max_width = 640.0F}, Padding(18.0F),
            CrossAlign(CrossAxisAlignment::Stretch), Spacing(10.0F)),
      }.With(MainAlign(MainAxisAlignment::Center)),
    }.With(Grow(), ScrollBar()).Key("provider-scroll"),
  }.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch)).Key("provider-editor");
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
        ProviderSecret(key, UseState(false), "restore-secret", apply),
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
  const auto notifications = UseApplication().LocalNotifications();
  const auto tasks = UseTaskScope();
  auto requesting = UseState(false);
  auto denied = UseState(false);
  const auto appearance = state->Preference("appearance");
  const auto language = state->Preference("language");
  const auto transition = UseSceneTransition();
  const auto system = UseSystemThemeBrightness();
  const auto brightness = UseTheme().brightness;
  const auto motion = UseTheme().motion;
  const auto changing = UseState(false);
  const auto change_theme = [=](std::size_t index) {
    if (changing.Get()) return;
    const auto target = index == 1 ? ThemeBrightness::Light : index == 2 ? ThemeBrightness::Dark : system;
    const auto apply = [state, index] {
      state->SetPreference("appearance", index == 1 ? "light" : index == 2 ? "dark" : "system");
    };
    if (brightness == target || motion.reduced_motion) return apply();
    changing = true;
    tasks.Launch([changing, duration = motion.slow + motion.fast]() -> Task<void> {
      co_await Delay(std::chrono::duration<double>{duration});
      changing = false;
    });
    transition.RunFromCurrentInteraction(
        Transition{CircularRevealTransition{}, TweenSpec{.duration = motion.slow, .easing = Easing::EaseInOut}}, apply);
  };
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

  const auto prediction = state->Preference("draft_prediction");
  const auto compaction = state->Preference("context_compaction");
  const std::vector<ChoiceItem> compaction_modes{
      {"compaction-hybrid", app::strings::compaction_hybrid, ""},
      {"compaction-local", app::strings::compaction_local, ""},
      {"compaction-model", app::strings::compaction_model, ""},
  };
  const std::vector<ChoiceItem> prediction_modes{
      {"prediction-local", app::strings::prediction_local, ""},
      {"prediction-model", app::strings::prediction_model, ""},
      {"prediction-off", app::strings::prediction_off, ""},
  };
  const bool queue_default = state->Preference("send_mode") == "queue";
  const std::vector<ChoiceItem> send_modes{
      {"send-mode-steer", app::strings::send_mode_steer, ""},
      {"send-mode-queue", app::strings::send_mode_queue, ""},
  };

  std::vector<View> items;
  if (show_header) items.push_back(DialogHeader(app::strings::settings_general));
  items.push_back(SettingsList({
      SettingRow(app::strings::appearance,
          Select(appearances, app_index, ChoiceText)
              .OnChanged(change_theme).With(Frame{.width = 176.0F}).Key("setting-appearance"),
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
      SettingRow(app::strings::settings_prediction,
          Select(prediction_modes, prediction == "model" ? 1 : prediction == "off" ? 2 : 0, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("draft_prediction", idx == 1 ? "model" : idx == 2 ? "off" : "local");
              }).With(Frame{.width = 176.0F}).Key("setting-prediction"),
          app::strings::settings_prediction_desc),
      SettingRow(app::strings::settings_compaction,
          Select(compaction_modes, compaction == "local" ? 1 : compaction == "model" ? 2 : 0, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("context_compaction", idx == 1 ? "local" : idx == 2 ? "model" : "hybrid");
              }).With(Frame{.width = 176.0F}).Key("setting-compaction"),
          app::strings::settings_compaction_desc),
      SettingRow(app::strings::settings_context_usage,
          Switch(state->Preference("show_context_usage") != "off").OnChanged([state](bool on) {
            state->SetPreference("show_context_usage", on ? "on" : "off");
          }).With(Enabled{!state->busy}).Key("setting-context-usage")),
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

#if ARIAMIST_DESKTOP
  const auto tray = UseApplication().SystemTray();
  const bool tray_available = tray.IsAvailable();
  const bool tray_enabled = state->Preference("tray_enabled") != "off";
  const bool close_to_tray = state->Preference("close_action") != "quit";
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
    case kUsage: return app::strings::usage_title;
    case kCloud: return app::strings::cloud_agent;
    case kConnections: return app::strings::connections;
    case kBrowser: return app::strings::browser_control;
#if ARIAMIST_DESKTOP
    case kComputer: return app::strings::computer_control;
#endif
    case kSchedules: return app::strings::settings_schedules;
    case kShortcuts: return app::strings::settings_shortcuts;
    case kModels: return app::strings::settings_models;
    case kInstructions: return app::strings::settings_instructions;
#if ARIAMIST_DESKTOP
    case kSkills: return app::strings::settings_skills;
#endif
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
    if (list[i].id == saved || std::ranges::find(list[i].aliases, saved) != list[i].aliases.end()) {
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
View BrowserSettings() {
  auto state = UseService<AgentAppState>();
  const auto& theme = UseTheme();
  return Column {
    SettingRow(app::strings::browser_builtin,
        Switch(state->Preference("browser_control") == "on").OnChanged([state](bool on) {
          state->SetPreference("browser_control", on ? "on" : "off");
        }).With(Enabled{!state->busy}).Key("setting-browser-control"),
        app::strings::browser_control_desc),
    Divider(),
    Text(app::strings::browser_permissions, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View SettingsSectionBody(int section) {
  switch (section) {
    case kModels: return View{};
    case kUsage: return UsageSettings();
    case kCloud: return CloudSettings();
    case kConnections: return ConnectionSettings();
    case kBrowser: return BrowserSettings();
#if ARIAMIST_DESKTOP
    case kComputer: return ComputerSettings();
#endif
    case kSchedules: return ScheduleSettings();
    case kShortcuts: return ShortcutSettings();
    case kInstructions: return InstructionsSection(false);
#if ARIAMIST_DESKTOP
    case kSkills: return SkillSettings();
#endif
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
    return NavRow(icon, label, [workspace, idx] {
      if (workspace->settings_section.Get() == idx) return;
      workspace->LeaveProvider([workspace, idx] { workspace->settings_section = idx; });
    }, true, std::move(key), current == idx ? RowSelection::Sliding : RowSelection::None);
  };
  return Column {
    NavRow(app::images::ic_arrow_left, workspace->show_cloud.Get() ? app::strings::cloud_agent : app::strings::back_to_chats,
           [workspace] { workspace->LeaveProvider([workspace] { workspace->show_settings = false; }); },
           true, "settings-back"),
    ScrollView(WithSlidingSelection(Column {
      item(kGeneral, app::images::ic_settings, app::strings::settings_general, "settings-nav-general"),
      item(kShortcuts, app::images::ic_keyboard, app::strings::settings_shortcuts, "settings-nav-shortcuts"),
      item(kCloud, app::images::ic_agents, app::strings::cloud_agent, "settings-nav-ami"),
      item(kConnections, app::images::ic_exchange, app::strings::connections, "settings-nav-connections"),
      item(kBrowser, app::images::ic_globe, app::strings::browser_control, "settings-nav-browser"),
#if ARIAMIST_DESKTOP
      item(kComputer, app::images::ic_computer, app::strings::computer_control, "settings-nav-computer"),
#endif
      item(kSchedules, app::images::ic_clock, app::strings::settings_schedules, "settings-nav-schedules"),
      item(kModels, app::images::ic_agents, app::strings::settings_models, "settings-nav-models"),
      item(kUsage, app::images::ic_usage, app::strings::usage_title, "settings-nav-usage"),
      item(kInstructions, app::images::ic_file_text, app::strings::settings_instructions, "settings-nav-instructions"),
#if ARIAMIST_DESKTOP
      item(kSkills, app::images::ic_skill, app::strings::settings_skills, "settings-nav-skills"),
#endif
      item(kMcp, app::images::ic_plug, app::strings::mcp_servers, "settings-nav-mcp"),
#if ARIAMIST_DESKTOP
      item(kTerminal, app::images::ic_terminal, app::strings::settings_terminal, "settings-nav-terminal"),
#endif
#if ARIAMIST_HAS_PLUGINS
      item(kPlugins, app::images::ic_plugin, app::strings::plugins, "settings-nav-plugins"),
#endif
      item(kAbout, app::images::ic_info, app::strings::settings_about, "settings-nav-about"),
    }.With(Spacing(3.0F), CrossAlign(CrossAxisAlignment::Stretch)), UseTheme())).With(Grow(), ScrollBar()),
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
  auto dialogs = UseDialog();
  auto selected = workspace->selected_provider;
  const auto providers = section == kModels ? state->Providers() : std::vector<ProviderAccount>{};
  const float available = UseWindow().ClientSize().width - workspace->left_sidebar_width.Get();
  const bool split = section == kModels && !compact && available >= 620.0F;
  const auto labels = ProviderLabels(providers);
  std::vector<ChoiceItem> entries;
  std::size_t current = 0;
  for (const auto& provider : providers) {
    if (provider.info.id == selected.Get() || (!labels.contains(selected.Get()) &&
        std::ranges::any_of(provider.models, [&](const auto& m) {
          return state->next->model && m.ref.id == state->next->model->id;
        }))) current = entries.size();
    entries.push_back({provider.info.id, app::strings::settings_models, labels.at(provider.info.id)});
  }
  const auto adding = providers.empty() || selected.Get() == "+";
  const auto target = adding ? std::string{"+"} : entries[current].key;
  const bool editing = section == kModels && editor.Get() != nullptr;
  auto discard = [editor, state] {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
    editor = std::shared_ptr<ProviderAccount>{};
  };
  auto choose = [workspace, selected, discard, target](std::string id) {
    if (id == target && id != "+") return;
    workspace->LeaveProvider([selected, discard, id] {
      discard();
      selected = id;
    });
  };
  // Unmount the previous form before initializing another account's controlled fields.
  Lifecycle([=] {
    if (section != kModels) {
      if (selected.Get() == "+") selected = std::string{};
      editor = std::shared_ptr<ProviderAccount>{};
      return;
    }
    if (!editor.Get()) {
      state->notice = ModelNotice::None;
      state->error = std::nullopt;
      selected = target;
      editor = std::make_shared<ProviderAccount>(adding ? ProviderAccount{} : providers[current]);
    } else if (!editor.Get()->models.empty() && !labels.contains(editor.Get()->info.id)) {
      discard();
    }
  }, section, target, editing);
  auto reload = [state, editor, selected, labels] {
    const auto original = editor.Get();
    if (!original) return;
    for (const auto& refreshed : state->Providers()) {
      if (original->models.empty() ? !labels.contains(refreshed.info.id) : refreshed.info.id == original->info.id) {
        selected = refreshed.info.id;
        editor = std::make_shared<ProviderAccount>(refreshed);
        return;
      }
    }
  };
  View provider_nav;
  if (section == kModels) {
    if (split) {
      std::vector<View> rows;
      for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        const auto& preset = PresetFor(providers[i].models.front().endpoint.base_url.value_or(""));
        rows.push_back(NavRow(preset.logo, entry.literal, [choose, id = entry.key] { choose(id); },
                              !state->busy, "provider-select/" + entry.key,
                              target == entry.key ? RowSelection::Sliding : RowSelection::None));
      }
      provider_nav = Column {
        Row {
          Text(app::strings::settings_models, TextRole::Title).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
        }.With(Frame{.height = kHeaderHeight}, CrossAlign(CrossAxisAlignment::Center),
               Padding(EdgeInsets::Symmetric(8.0F, 0.0F))),
        NavRow(app::images::ic_plus, app::strings::provider_new, [choose] { choose("+"); },
               !state->busy, "add-model", adding ? RowSelection::Static : RowSelection::None),
        ScrollView(WithSlidingSelection(
            Column(std::move(rows)).With(Spacing(3.0F), CrossAlign(CrossAxisAlignment::Stretch)), theme))
            .With(Grow(), ScrollBar()),
      }.With(Frame{.width = std::clamp(available * 0.24F, 172.0F, 236.0F)},
             CrossAlign(CrossAxisAlignment::Stretch), Padding(EdgeInsets::Symmetric(8.0F, 0.0F)),
             Background(theme.colors.surface)).Key("provider-list");
    } else if (!entries.empty()) {
      entries.push_back({"+", app::strings::provider_new, UseString(app::strings::provider_new)});
      provider_nav = Select(entries, adding ? entries.size() - 1 : current, ChoiceText)
          .OnChanged([choose, entries](std::size_t i) { choose(entries.at(i).key); })
          .With(Enabled{!state->busy}).Key("provider-picker");
    }
  }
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
          .OnChanged([workspace, id](bool) {
            if (workspace->settings_section.Get() == id) return;
            workspace->LeaveProvider([workspace, id] { workspace->settings_section = id; });
          }).Key(std::move(key));
    };
    compact_nav = ProvideEnvironment(std::move(style), Flow {
      tab(kGeneral, "settings-nav-general"),
      tab(kShortcuts, "settings-nav-shortcuts"),
      tab(kCloud, "settings-nav-ami"),
      tab(kConnections, "settings-nav-connections"),
      tab(kBrowser, "settings-nav-browser"),
#if ARIAMIST_DESKTOP
      tab(kComputer, "settings-nav-computer"),
#endif
      tab(kSchedules, "settings-nav-schedules"),
      tab(kModels, "settings-nav-models"),
      tab(kUsage, "settings-nav-usage"),
      tab(kInstructions, "settings-nav-instructions"),
#if ARIAMIST_DESKTOP
      tab(kSkills, "settings-nav-skills"),
#endif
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
    auto navigation = split ? View{} : View(Column {
      std::move(compact_nav), std::move(provider_nav),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch)));
    body = ProvideEnvironment(std::move(select), ProviderEditor(*editor.Get(), std::move(navigation), reload, discard));
  } else {
    body = ScrollView {
      Row {
        Column {
          compact ? std::move(compact_nav) : View{},
          split ? View{} : std::move(provider_nav),
          ProvideEnvironment(DividerStyle{theme.colors.outline, 1.0F},
              ProvideEnvironment(std::move(select), SettingsSectionBody(section))),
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
  auto detail = Column {
    Row {
      compact ? ActionIcon(app::images::ic_arrow_left, workspace->show_cloud.Get() ? app::strings::cloud_agent : app::strings::back_to_chats, [workspace] {
        workspace->LeaveProvider([workspace] { workspace->show_settings = false; });
      }, false, true, "settings-back", 28.0F) : View{},
      Text(section != kModels ? StringVariant(SettingsSectionTitle(section)) :
           adding ? StringVariant(app::strings::provider_new) : StringVariant(entries[current].literal), TextRole::Title)
          .LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow(), Foreground(theme.colors.on_surface)),
      section == kModels ? ActionIcon(app::images::ic_agents, app::strings::presets, [dialogs, workspace] {
        workspace->LeaveProvider([dialogs] { dialogs.Show(PresetsDialog); });
      }, false, !state->busy, "settings-presets", 30.0F) : View{},
      section == kModels && !adding ? ActionIcon(app::images::ic_trash, app::strings::delete_provider,
          [dialogs, state, target, labels] {
            dialogs.Show(app::strings::delete_provider, StringVariant::Format(app::strings::delete_provider_reason, labels.at(target)),
                         app::strings::delete_action, app::strings::cancel, [state, target] { state->DeleteProvider(target); });
          }, false, !state->busy, "provider-delete", 30.0F) : View{},
    }.With(
        Frame{.height = kHeaderHeight},
        Spacing(8.0F),
        Padding(EdgeInsets::Symmetric(compact ? 12.0F : 18.0F, 0.0F)),
        CrossAlign(CrossAxisAlignment::Center),
        Background(theme.colors.surface)
    ),
    std::move(body),
  }.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface)).Key("settings-detail");
  return Row {
    split ? std::move(provider_nav) : View{},
    split ? Divider(Axis::Vertical).Key("provider-divider") : View{},
    std::move(detail),
  }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key("settings-page");
}

namespace {

std::vector<std::string> ChatEfforts(const AgentAppState& state, const ModelVersion& model) {
  const auto info = ProviderInfo::Decode(state.Preference("provider/" + model.credential_ref));
  const auto& id = model.endpoint.model;
  auto levels = info.EffortLevels(id, model.reasoning_effort);
  std::erase_if(levels, [&](const auto& level) { return !info.EffortEnabled(id, level); });
  levels.insert(levels.begin(), std::string{});
  return levels;
}

[[huxerui::composable]]
View EffortBar(ModelVersion initial) {
  auto state = UseService<AgentAppState>();
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  const auto levels = ChatEfforts(*state, initial);
  // A saved change can bind a new model revision while the same popup stays open.
  const auto model = state->SelectedModel();
  if (!model || model->ref.id != initial.ref.id) return {};
  const auto requested = state->pending_effort->value_or(model->reasoning_effort);
  const auto found = std::ranges::find(levels, requested);
  const auto saved = found == levels.end() ? 0U : static_cast<std::size_t>(found - levels.begin());
  auto preview = UseState(std::optional<std::size_t>{});
  const auto selected = std::min(preview->value_or(saved), levels.size() - 1);
  const auto& current = levels[selected];
  // The local preview belongs to the drag. The host owns a committed choice until the save finishes.
  auto commit = [state, preview, id = initial.ref.id](const std::string& effort) {
    preview = std::nullopt;
    auto active = state->SelectedModel();
    if (state->busy || !active || active->ref.id != id || active->reasoning_effort == effort) return;
    state->SetReasoningEffort(*active, effort);
  };

  const float last = static_cast<float>(levels.size() - 1);
  const auto title = EffortText(current, initial.endpoint.protocol);
  const auto shortcut = EffortShortcut(state->Preference("shortcuts"));
  auto style = UseEnvironment<SliderStyle>();
  style.height = 48.0F;
  style.track_height = 0.0F;
  style.thumb_width = style.thumb_height = EffortTrack::thumb;
  style.hovered_thumb_width = style.hovered_thumb_height = EffortTrack::thumb;
  style.pressed_thumb_width = style.pressed_thumb_height = EffortTrack::thumb - 2.0F;
  style.inactive_track = style.disabled_inactive_track = Color::Transparent();
  style.active_track = style.disabled_active_track = Color::Transparent();
  style.tick_size = style.stop_indicator_size = 0.0F;
  style.thumb = style.disabled_thumb = Color::White();
  style.thumb_border = Border{WithAlpha(Color::Black(), 0.06F), 1.0F};
  style.thumb_shadow = Shadow{WithAlpha(Color::Black(), 0.18F), {0.0F, 1.5F}, 4.0F};
  auto slider = Slider(static_cast<float>(selected)).Range(0.0F, std::max(1.0F, last)).Step(1.0F)
      .OnChanged([preview](float value) { preview = static_cast<std::size_t>(value); })
      .OnCanceled([preview] { preview = std::nullopt; })
      .OnCommitted([commit, levels](float value) {
        const auto index = static_cast<std::size_t>(value);
        commit(levels.at(index));
      })
      .With(Enabled{last > 0}, Semantics{.label = app::strings::effort_title, .value = title})
      .Key("effort-slider");
  const EffortTrack rail{static_cast<float>(selected) / std::max(1.0F, last),
                         colors.surface_container_highest, colors.outline, WithAlpha(colors.on_surface, 0.3F)};
  return Column {
    Row {
      Text(app::strings::effort_title, TextRole::Body).With(Foreground(colors.on_surface_variant)),
      Text(title, TextRole::Title).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Foreground(colors.on_surface), Tooltip(title)).Key("effort-value"),
      shortcut.empty() ? View{} : Text(shortcut, TextRole::Label)
          .With(Padding(EdgeInsets::Symmetric(8.0F, 3.0F)), Foreground(colors.on_surface_variant),
                Background(colors.surface_container_high), CornerRadius(theme.shapes.medium)).Key("effort-shortcut"),
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center)),
    Column {
      ProvideEnvironment(std::move(style), std::move(slider)),
    }.With(rail, CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(Padding(EdgeInsets::Symmetric(12.0F, 8.0F)), Spacing(6.0F),
         CrossAlign(CrossAxisAlignment::Stretch)).Key("effort-popup");
}

struct ModelOption {
  std::string id;
  std::string label;
  ImageResource icon;
  std::vector<ModelOption> children;
};

[[huxerui::composable]]
View ModelChoice(ModelOption option, State<std::string> opened) {
  auto state = UseService<AgentAppState>();
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  const bool current = state->next->model && state->next->model->id.value == option.id;
  return Row {
    Icon(option.icon, 15.0F, current ? colors.primary : colors.on_surface_variant),
    Text(option.label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Foreground(colors.on_surface), Tooltip(option.label)),
    current ? Icon(app::images::ic_check, 14.0F, colors.primary) : View{},
  }.With(Padding(EdgeInsets::Symmetric(10.0F, 6.0F)), Spacing(9.0F), CrossAlign(CrossAxisAlignment::Center),
         Background(current ? WithAlpha(colors.primary, 0.10F) : Color::Transparent()),
         CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small), Enabled{!state->ComposerBusy()})
      .OnClick([state, opened, id = option.id] {
        opened = std::string{};
        if (!state->next->model || state->next->model->id.value != id) state->SelectModel({id});
      }).Key("picker-model/" + option.id);
}

[[huxerui::composable]]
View ProviderModelsMenu(ModelOption group, State<std::string> opened, std::function<void(const HoverEvent&)> hover) {
  const auto& theme = UseTheme();
  const auto size = UseWindow().ClientSize();
  const float height = std::min(34.0F * group.children.size(), std::clamp(size.height * 0.5F, 34.0F, 340.0F));
  return Column {
    VirtualList(group.children, [opened](const ModelOption& model) {
      return ModelChoice(model, opened);
    }).ItemExtent(34.0F).With(Frame{.height = height}, ScrollBar()),
  }.With(Frame{.width = std::clamp(size.width - 24.0F, 120.0F, 304.0F)}, Padding(6.0F),
         CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface_container),
         Border{theme.colors.outline, 1.0F}, CornerRadius(theme.shapes.large),
         Shadow{WithAlpha(Color::Black(), 0.14F), {0.0F, 5.0F}, 16.0F})
      .On<ViewEvents::Hover>(std::move(hover)).Key("provider-model-menu");
}

[[huxerui::composable]]
View ProviderOptionRow(ModelOption group, State<std::string> opened) {
  auto state = UseService<AgentAppState>();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  const bool active = opened.Get() == group.id;
  const auto tasks = UseTaskScope();
  const auto pending = UseState(std::make_shared<TaskHandle>()).Get();
  // The pointer crosses a small gap when travelling between the two popup layers.
  const auto hover = [opened, id = group.id, tasks, pending](const HoverEvent& event) {
    if (event.type == HoverEventType::Move) return;
    pending->Cancel();
    if (event.type == HoverEventType::Enter) {
      opened = id;
    } else if (opened.Get() == id) {
      *pending = tasks.Launch([opened, id]() -> Task<void> {
        co_await Delay(std::chrono::milliseconds(180));
        if (opened.Get() == id) opened = std::string{};
      });
    }
  };
  const bool selected = state->next->model && std::ranges::any_of(group.children, [&](const auto& model) {
    return model.id == state->next->model->id.value;
  });
  // The child only intercepts its own content. The parent still handles hover,
  // effort changes and outside clicks. Recycling the anchor dismisses its child.
  Lifecycle([=] {
    if (!active) return std::function<void()>{[] {}};
    auto layer = popup.Show(anchor, [group, opened, hover] { return ProviderModelsMenu(group, opened, hover); },
        {.placement = {AnchorSide::Right, AnchorAlignment::Start}, .gap = 4.0F,
         .dismiss_on_outside_press = false,
         .on_dismiss_request = [opened, id = group.id] {
           if (opened.Get() == id) opened = std::string{};
         }});
    return std::function<void()>{[popup, layer, pending] {
      pending->Cancel();
      popup.Dismiss(layer);
    }};
  }, active, group.id);
  return Row {
    Icon(group.icon, 15.0F, selected ? colors.primary : colors.on_surface_variant),
    Text(group.label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Foreground(colors.on_surface)),
    Icon(app::images::ic_chevron_right, 12.0F, colors.on_surface_variant),
  }.With(anchor, Padding(EdgeInsets::Symmetric(10.0F, 6.0F)), Spacing(9.0F), CrossAlign(CrossAxisAlignment::Center),
         Background(active ? colors.surface_container_high : selected ? WithAlpha(colors.primary, 0.10F) : Color::Transparent()),
         CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small))
      .On<ViewEvents::Hover>(hover)
      .OnClick([opened, id = group.id] { opened = id; }).Key("picker-provider/" + group.id);
}

[[huxerui::composable]]
View ModelPanel(PopupContext popup) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto opened = UseState(std::string{});
  const auto& theme = UseTheme();
  const auto size = UseWindow().ClientSize();
  const bool grouped = state->Preference("model_layout") != "flat";
  auto providers = state->Providers();
  const auto labels = ProviderLabels(providers);
  std::map<std::string, int> counts;
  for (auto& provider : providers) {
    std::erase_if(provider.models, [&](const auto& model) { return state->Disabled(model.ref.id); });
    for (const auto& model : provider.models) ++counts[model.endpoint.model];
  }
  std::vector<ModelOption> rows;
  for (auto& provider : providers) {
    if (provider.models.empty()) continue;
    const auto& id = provider.info.id;
    const auto& label = labels.at(id);
    if (grouped) {
      const auto& preset = PresetFor(provider.models.front().endpoint.base_url.value_or(""));
      rows.push_back({id, label, preset.logo});
      std::ranges::sort(provider.models, {}, [](const auto& model) { return model.endpoint.model; });
    }
    auto& choices = grouped ? rows.back().children : rows;
    for (const auto& model : provider.models) {
      const auto& name = model.endpoint.model;
      choices.push_back({model.ref.id.value, !grouped && counts[name] > 1 ? name + " · " + label : name,
                      app::images::ic_model});
    }
  }
  if (!grouped) std::ranges::stable_sort(rows, {}, &ModelOption::label);
  for (const auto& model : state->Models()) {
    const auto& id = model.ref.id.value;
    if (!id.starts_with("user-") || model.credential_ref.empty())
      rows.push_back({id, id == "ariamist.echo" ? UseString(app::strings::local_echo) : state->Describe(model.ref, false),
                      app::images::ic_model});
  }

  const auto model = state->MissingSelection() ? std::nullopt : state->SelectedModel();
  const bool effort = model && model->ref.id.value.starts_with("user-");
  constexpr float row_height = 34.0F;
  const float width = std::clamp(size.width - 24.0F, 120.0F, 376.0F);
  const float height = std::min(row_height * rows.size(), std::clamp(size.height * 0.36F, row_height, 272.0F));
  return Column {
    Row {
      Text(app::strings::model, TextRole::Body).With(Grow()),
      !providers.empty() ? CompactPillButton(grouped ? app::strings::models_flat : app::strings::models_group,
          [state, grouped, opened] {
            opened = std::string{};
            state->SetPreference("model_layout", grouped ? "flat" : "grouped");
          },
          grouped ? app::images::ic_list : app::images::ic_group, false, !state->ComposerBusy(), "picker-layout") : View{},
    }.With(Padding(EdgeInsets::Symmetric(10.0F, 4.0F)), CrossAlign(CrossAxisAlignment::Center)),
    rows.empty() ? View{} : View(VirtualList(std::move(rows), [opened](const ModelOption& row) {
      return row.children.empty() ? ModelChoice(row, opened) : ProviderOptionRow(row, opened);
    }).ItemExtent(row_height).With(Frame{.height = height}, ScrollBar()).Key("picker-models")),
    providers.empty() ? NavRow(app::images::ic_plus, app::strings::provider_new, [workspace, popup] {
      popup.Dismiss();
      workspace->settings_section = kModels;
      workspace->show_settings = true;
    }, true, "picker-add-provider") : View{},
    effort ? Divider() : View{},
    effort ? EffortBar(*model).Key("effort/" + model->ref.id.value) : View{},
  }.With(
      Frame{.width = width},
      Padding(6.0F),
      Spacing(5.0F),
      CrossAlign(CrossAxisAlignment::Stretch),
      Background(theme.colors.surface_container),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.large),
      Shadow{WithAlpha(Color::Black(), 0.14F), {0.0F, 5.0F}, 16.0F}
  ).Key("model-popup");
}

[[huxerui::composable]]
View ComposerPicker(ViewHandle anchor) {
  auto state = UseService<AgentAppState>();
  auto popup = UsePopup();
  const auto& theme = UseTheme();
  const auto model = state->MissingSelection() ? std::nullopt : state->SelectedModel();
  const auto label = state->MissingSelection() ? UseString(app::strings::choose_model)
      : state->next->model && state->next->model->id.value == "ariamist.echo" ? UseString(app::strings::local_echo)
      : state->model_label.Get();
  const float max_label = std::clamp(UseWindow().ClientSize().width * 0.32F, 96.0F, 300.0F);
  View effort;
  float gap = 0.0F;
  if (model && model->ref.id.value.starts_with("user-")) {
    const auto value = EffortText(state->pending_effort->value_or(model->reasoning_effort), model->endpoint.protocol);
    // Reserve one slot for all levels so dragging the slider never reflows the editor.
    const auto& type = theme.typography;
    const TextStyle style{Font::FromFamily(type.family, type.label_large).WithWeight(type.label_weight),
                          theme.colors.on_surface};
    auto& measurer = UseTextMeasurer();
    const auto width = measurer.MeasureText(UseString(app::strings::effort_medium), style).size.width;
    gap = measurer.MeasureText(" ", style).size.width;
    effort = Text(value, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Frame{.width = std::max(44.0F, width + 4.0F)}, Foreground(theme.colors.on_surface_variant),
              Tooltip(value)).Key("picker-effort");
  }
  return Row {
    Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Frame{.max_width = max_label}, Foreground(theme.colors.on_surface), Tooltip(label)),
    std::move(effort),
  }.With(
      anchor, Spacing(gap), CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets::Symmetric(8.0F, 4.0F)), Frame{.height = kComposerActionSize},
      CornerRadius(kComposerActionRadius), SurfaceHover(theme, kComposerActionRadius), Enabled{!state->ComposerBusy()}
  ).OnClick([popup, anchor] {
    popup.Show(anchor, [](PopupContext context) { return ModelPanel(context); },
               {.placement = {AnchorSide::Above, AnchorAlignment::Start}, .gap = 6.0F, .trap_focus = true});
  }).Key("model-picker");
}

} // namespace

bool CycleEffort(AgentAppState& state) {
  const auto model = state.SelectedModel();
  if (state.busy || state.MissingSelection() || !model || !model->ref.id.value.starts_with("user-")) return false;
  const auto levels = ChatEfforts(state, *model);
  if (levels.size() < 2) return false;
  const auto found = std::ranges::find(levels, model->reasoning_effort);
  state.SetReasoningEffort(*model, found == levels.end() || found + 1 == levels.end() ? levels.front() : *(found + 1));
  return true;
}

[[huxerui::composable]]
View ModelPicker(ViewHandle anchor) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  const auto& draft = workspace->drafts[state->active->value];
  return Flow {
    ComposerAddMenu(),
    ComposerPicker(anchor),
    !draft.skills->empty() ? Badge(SkillLabel(draft.skills->front(), false), BadgeTone::Accent) : View{},
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

} // namespace ariamist
