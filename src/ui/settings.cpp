#include <app_resources.h>
#include <algorithm>
#include "ui/design.h"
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
  bool custom = false;
};

constexpr ProviderPreset provider_presets[] = {
    {"openai", "OpenAI", "chat-completions", "openai", "https://api.openai.com/v1"},
    {"deepseek", "DeepSeek", "chat-completions", "deepseek", "https://api.deepseek.com"},
    {"glm-cn", "GLM (bigmodel.cn)", "chat-completions", "zhipu", "https://open.bigmodel.cn/api/paas/v4"},
    {"glm-zai", "GLM (z.ai)", "chat-completions", "zhipu", "https://api.z.ai/api/paas/v4"},
    {"anthropic", "Anthropic Claude", "messages", "anthropic", "https://api.anthropic.com/v1"},
    {"gemini", "Google Gemini", "generate-content", "google", "https://generativelanguage.googleapis.com/v1beta"},
    {"gemini-chat", "Gemini (OpenAI Chat)", "chat-completions", "google", "https://generativelanguage.googleapis.com/v1beta/openai"},
    {"kimi-cn", "Kimi (moonshot.cn)", "chat-completions", "compatible", "https://api.moonshot.cn/v1"},
    {"kimi-global", "Kimi Global (moonshot.ai)", "chat-completions", "compatible", "https://api.moonshot.ai/v1"},
    {"openrouter", "OpenRouter", "chat-completions", "compatible", "https://openrouter.ai/api/v1"},
    {"siliconflow", "SiliconFlow", "chat-completions", "compatible", "https://api.siliconflow.cn/v1"},
    {"xai", "xAI (Grok)", "chat-completions", "compatible", "https://api.x.ai/v1"},
    {"mistral", "Mistral AI", "chat-completions", "compatible", "https://api.mistral.ai/v1"},
    {"groq", "Groq", "chat-completions", "compatible", "https://api.groq.com/openai/v1"},
    {"ollama", "Ollama (Local)", "chat-completions", "compatible", "http://127.0.0.1:11434/v1"},
    {"custom", "", "", "", "", true},
};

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

struct EffortChoice {
  std::string value;
  std::string label;
};

// Reasoning effort names stay in their original English form in every locale.
const EffortChoice reasoning_efforts[] = {
    {"", "Default (provider)"},
    {"none", "Off / Minimal"},
    {"low", "Low"},
    {"medium", "Medium"},
    {"high", "High"},
};

std::string EffortText(const std::string& effort) {
  if (effort == "none") return "Off / Minimal";
  if (effort == "low") return "Low";
  if (effort == "medium") return "Medium";
  if (effort == "high") return "High";
  return "Default (provider)";
}

} // namespace

[[huxerui::composable]]
View SettingsPanel(std::vector<View> fields, View actions) {
  return DialogFrame(DialogSize::Standard, std::move(fields), std::move(actions));
}

namespace {

[[huxerui::composable]]
View ModelDialog(DialogContext dialog, ModelVersion input) {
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
  auto effort = UseState(input.reasoning_effort);
  std::size_t effort_index = 0;
  for (std::size_t i = 0; i < std::size(reasoning_efforts); ++i)
    if (reasoning_efforts[i].value == effort.Get()) effort_index = i;

  const auto& wire = wire_protocols[selected_protocol.Get()];
  const std::string protocol(wire.id);
  std::string provider_tag(wire.default_provider);
  if (protocol == "chat-completions") provider_tag = std::string(chat_dialects[selected_dialect.Get()].provider);
  const bool supports_images = protocol == "chat-completions" || protocol == "generate-content" ||
                               protocol == "interactions";
  auto name = UseState(TextEditingValue::FromText(input.endpoint.model));
  auto url = UseState(TextEditingValue::FromText(input.endpoint.base_url.value_or(std::string(wire.default_url))));
  auto token = UseState(TextEditingValue{});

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
  auto submit = [=](bool test) {
    ModelVersion model{input.ref, {provider_tag, name->text, protocol, url->text}, "",
                       supports_images && images.Get(), effort.Get()};
    if (test) {
      state->TestConnection(std::move(model), token->text);
      return;
    }
    saving = true;
    state->SaveModel(std::move(model), token->text);
    token = TextEditingValue{};
  };
  const bool valid = !state->busy && !token->text.empty() && !name->text.empty() && !url->text.empty();
  Lifecycle([state] { return [state] { state->CancelTest(); }; });
  Lifecycle([dialog, saving, busy = state->busy.Get(), notice = state->notice.Get(), failed = state->error->has_value()] {
    if (!saving.Get() || busy) return;
    if (!failed && (notice == ModelNotice::Saved || notice == ModelNotice::MemoryOnly)) {
      saving = false;
      dialog.Dismiss();
    } else {
      saving = false;
    }
  }, saving.Get(), state->busy.Get(), state->notice.Get(), state->error->has_value());

  return DialogFrame(DialogSize::Standard, {
    DialogHeader(input.ref.id.value.empty() ? app::strings::add_model : app::strings::edit_model),
    Column {
      Text(app::strings::model_provider, TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(provider_presets, static_cast<std::size_t>(selected_preset.Get()), [](const ProviderPreset& item) {
        return Text(item.custom ? StringVariant(app::strings::model_provider_custom) : StringVariant(item.label))
            .Key("model-provider-" + std::string(item.id));
      }).OnChanged([selected_preset, selected_protocol, selected_dialect, url, images](std::size_t next) {
        const int idx = static_cast<int>(next);
        if (selected_preset.Get() == idx) return;
        const auto& next_preset = provider_presets[idx];
        selected_preset = idx;
        if (next_preset.custom) return;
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
    TextField(name).Variant(TextFieldVariant::Outlined).Label(app::strings::model)
        .OnChanged([name](const TextEditingValue& value) { name = value; }).Key("model-name"),
    Column {
      Text("Reasoning effort", TextRole::Label)
          .With(Foreground(UseTheme().colors.on_surface_variant)),
      Select(reasoning_efforts, effort_index, [](const EffortChoice& item) {
        return Text(item.label).Key(std::string("effort-") + (item.value.empty() ? "default" : item.value));
      }).OnChanged([effort](std::size_t index) {
        effort = reasoning_efforts[index].value;
      }).Key("model-reasoning-effort"),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    TextField(token).Variant(TextFieldVariant::Outlined).Label(app::strings::api_key).Secure()
        .OnChanged([token](const TextEditingValue& value) { token = value; }).Key("model-secret"),
    supports_images ? SectionCard({
      SettingRow(app::strings::image_capability, Switch(images.Get()).OnChanged([images](bool on) {
        images = on;
      }).Key("model-images")),
    }, 8.0F, 0.0F) : View{},
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
    ModelFeedback(),
  }, Row {
    state->testing ? SecondaryButton(app::strings::cancel_test, [state] { state->CancelTest(); })
                   : SecondaryButton(app::strings::test_connection, [submit] { submit(true); }, valid, "probe"),
    Spacer(),
    SecondaryButton(app::strings::close, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([submit] { submit(false); }).With(Enabled{valid}),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View ModelRow(ModelVersion model) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto id = model.ref.id;
  auto label = model.ref.id.value == "ariamist.echo" ? UseString(app::strings::local_echo) : state->Describe(model.ref);
  const bool disabled = state->Disabled(id);
  const bool active = state->Preference("default_model") == id.value;
  const auto& theme = UseTheme();
  return Row {
    Row {
      Text(disabled ? StringVariant::Format(app::strings::disabled_model, label) : StringVariant(label), TextRole::Label)
          .LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Foreground(active ? theme.colors.on_primary_container : theme.colors.on_surface)),
      model.reasoning_effort.empty() ? View{} : Badge(EffortText(model.reasoning_effort), BadgeTone::Neutral),
      active ? Badge(app::strings::default_model, BadgeTone::Accent) : View{},
    }.With(Grow(), Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(8.0F, 6.0F)), Enabled{!disabled && !state->busy})
        .OnClick([state, id] { state->SelectModel(id, false); }),
    id.value.starts_with("user-") ? Row {
      Icon(app::images::ic_more, 13.0F, theme.colors.on_surface_variant),
    }.With(anchor, MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
           Frame{.width = 24.0F, .height = 24.0F}, CornerRadius(12.0F), CircleHover(theme))
        .OnClick([=] {
          std::vector<MenuEntry> items;
          if (!disabled) items.emplace_back(MenuItem(app::strings::edit, [state, dialogs, model] {
            state->notice = ModelNotice::None;
            state->error = std::nullopt;
            dialogs.Show([model](DialogContext context) { return ModelDialog(context, model); });
          }));
          items.emplace_back(MenuItem(disabled ? app::strings::enable : app::strings::disable, [state, id, disabled] {
            state->SetModelEnabled(id, disabled);
          }));
          if (disabled) items.emplace_back(MenuItem(app::strings::delete_action, [dialogs, state, label, id] {
            dialogs.Show(app::strings::delete_model, StringVariant::Format(app::strings::delete_model_reason, label), app::strings::delete_action,
                         app::strings::cancel, [state, id] { state->DeleteModel(id); });
          }));
          menu.Show(anchor, std::move(items));
        }).Key("model-actions-" + id.value) : View{},
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
         Padding(EdgeInsets::Symmetric(2.0F, 1.0F)),
         Background(active ? WithAlpha(theme.colors.primary_container, 0.6F) : theme.colors.surface),
         Border{active ? WithAlpha(theme.colors.primary, 0.35F) : theme.colors.outline, 1.0F},
         CornerRadius(theme.shapes.small));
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
      // Retire the input client only after HuxerUI finishes dispatching Enter.
      auto tasks = UseTaskScope();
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
        TextField(key).Variant(TextFieldVariant::Outlined).Label(app::strings::api_key).Secure()
            .OnChanged([key](const TextEditingValue& value) { key = value; })
            .OnSubmitted([tasks, apply] { tasks.Post(apply); }).Key("restore-secret"),
      }, Row {
        Spacer(),
        SecondaryButton(app::strings::cancel, [context] { context.Dismiss(); }),
        Button(app::strings::use_key).OnClick(apply).With(Enabled{!key->text.empty() && !state->busy}).Key("apply-secret"),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
    });
  }).Key(rejected ? "replace-key" : "enter-key");
}

[[huxerui::composable]]
View RunFeedback() {
  auto state = UseService<AgentAppState>();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->runs.empty()) return View{};
  const auto root = std::ranges::find_if(snapshot->runs.rbegin(), snapshot->runs.rend(),
                                         [](const auto& run) { return !run.parent; });
  if (root == snapshot->runs.rend()) return View{};
  const auto& last = *root;
  if (last.state != kit::RunState::Failed || !last.failure) return View{};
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
  return View{};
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
  items.push_back(SectionCard({
      SettingRow(app::strings::theme,
          Select(themes, theme_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("theme", idx == 1 ? "modern" : "ink");
              }).With(Frame{.width = 176.0F}).Key("setting-theme"),
          app::strings::settings_theme_desc),
      Divider(),
      SettingRow(app::strings::appearance,
          Select(appearances, app_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("appearance", idx == 1 ? "light" : idx == 2 ? "dark" : "system");
              }).With(Frame{.width = 176.0F}).Key("setting-appearance"),
          app::strings::settings_appearance_desc),
      Divider(),
      SettingRow(app::strings::language,
          Select(languages, lang_index, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("language", idx == 1 ? "en" : idx == 2 ? "zh" : "system");
              }).With(Frame{.width = 176.0F}).Key("setting-language"),
          app::strings::settings_language_desc),
      Divider(),
      SettingRow(app::strings::settings_send_mode,
          Select(send_modes, queue_default ? 1 : 0, ChoiceText)
              .OnChanged([state](std::size_t idx) {
                state->SetPreference("send_mode", idx == 1 ? "queue" : "steer");
              }).With(Frame{.width = 176.0F}).Key("setting-send-mode"),
          app::strings::settings_send_mode_desc),
    }, 12.0F, 10.0F));
  items.push_back(SectionTitle(app::strings::settings_layout_section));
  items.push_back(SectionCard({
      SettingRow(app::strings::settings_show_sidebar,
          Switch(sidebar_shown).OnChanged([state](bool on) {
            state->SetPreference("sidebar", on ? "visible" : "hidden");
          }).Key("setting-sidebar")),
      Divider(),
      SettingRow(app::strings::settings_show_right,
          Switch(right_shown).OnChanged([state, workspace](bool on) {
            state->SetPreference("right_sidebar", on ? "visible" : "hidden");
            workspace->show_right_sidebar = on;
          }).Key("setting-right-sidebar")),
    }, 12.0F, 10.0F));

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
  items.push_back(SectionTitle(app::strings::settings_tray_section));
  items.push_back(SectionCard({
    Row {
      Text(app::strings::settings_tray_section, TextRole::Label).With(Grow()),
      Badge(tray_available ? app::strings::settings_tray_ready : app::strings::settings_tray_unavailable,
            tray_available ? BadgeTone::Success : BadgeTone::Neutral),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    SettingRow(app::strings::settings_tray_enabled,
        Switch(tray_enabled).OnChanged([state](bool on) {
          state->SetPreference("tray_enabled", on ? "on" : "off");
        }).Key("setting-tray-enabled"),
        app::strings::settings_tray_desc),
    Divider(),
    SettingRow(app::strings::settings_minimize_tray,
        Switch(min_to_tray).OnChanged([state](bool on) {
          state->SetPreference("minimize_to_tray", on ? "on" : "off");
        }).With(Enabled{tray_enabled && tray_available}).Key("setting-minimize-tray"),
        app::strings::settings_minimize_desc),
    Divider(),
    SettingRow(app::strings::settings_close_action,
        Select(close_choices, close_to_tray ? 1 : 0, ChoiceText)
            .OnChanged([state](std::size_t idx) {
              state->SetPreference("close_action", idx == 1 ? "tray" : "quit");
            }).With(Enabled{tray_enabled && tray_available}, Frame{.width = 176.0F}).Key("setting-close-action"),
        app::strings::settings_close_desc),
  }, 12.0F, 10.0F));
#endif
  return Column(std::move(items)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View ModelsSection(bool show_header = true) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto echo = UseString(app::strings::local_echo);
  std::vector<View> rows;
  for (const auto& model : state->Models(true)) rows.push_back(ModelRow(model).Key(model.ref.id.value));
  return Column {
    show_header ? DialogHeader(app::strings::default_model) : View{},
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
    rows.empty() ? SectionCard({
      Text(state->next->model && state->next->model->id.value == "ariamist.echo" ?
           echo : state->model_label.Get(), TextRole::Label),
    }) : SectionCard(std::move(rows), 10.0F, 6.0F),
    !state->Models().empty() ? NavRow(app::images::ic_agents, app::strings::presets,
        [dialogs] { dialogs.Show(PresetsDialog); }, true, "settings-presets") : View{},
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
    SectionCard({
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
    }, 12.0F, 10.0F),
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
    SectionCard(std::move(card), 12.0F, 10.0F),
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
    SectionCard({
      Row {
        Image(app::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 36.0F, .height = 36.0F}),
        Column {
          Text("Ariamist " ARIAMIST_VERSION, TextRole::Title),
          Text(app::strings::settings_about_tagline, TextRole::Label)
              .With(Foreground(theme.colors.on_surface_variant)),
        }.With(Grow(), Spacing(2.0F)),
      }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Center)),
      Divider(),
      Row {
        Text(app::strings::settings_environment, TextRole::Label).With(Grow(), Foreground(theme.colors.on_surface_variant)),
        Badge(env, BadgeTone::Neutral),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    }, 12.0F, 10.0F),
#if ARIAMIST_DESKTOP
    SectionTitle(app::strings::settings_updates),
    SectionCard({
      UpdateSettings(),
    }, 12.0F, 8.0F),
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
  const auto& theme = UseTheme();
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
    items.push_back({"shell-missing", app::strings::settings_shell_system, saved});
    ids.push_back(saved);
  }

  std::vector<View> rows;
  if (show_header) rows.push_back(DialogHeader(app::strings::settings_terminal));
  if (missing) {
    rows.push_back(StatusBanner(BannerTone::Warning, app::strings::settings_shell_missing, "shell-missing-banner"));
  }
  rows.push_back(SectionCard({
    SettingRow(
        app::strings::settings_default_shell,
        Row {
          Select(items, selected, ChoiceText)
              .OnChanged([state, ids](std::size_t idx) {
                if (idx < ids.size()) state->SetPreference("default_shell", ids[idx]);
              })
              .With(Frame{.width = 240.0F})
              .Key("setting-default-shell"),
          ActionIcon(app::images::ic_refresh, app::strings::settings_shell_refresh,
                     [scan_rev] { scan_rev = scan_rev.Get() + 1; }, false, true, "setting-shell-refresh", 26.0F),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
        app::strings::settings_default_shell_desc),
    saved.empty() ? View{} : Text(saved, TextRole::Label)
        .LineLimit(1)
        .Overflow(TextOverflow::MiddleEllipsis)
        .With(Foreground(theme.colors.on_surface_variant)),
  }, 12.0F, 10.0F));
  return Column(std::move(rows)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
#endif

[[huxerui::composable]]
View SettingsSectionBody(int section) {
  switch (section) {
    case kModels: return ModelsSection(false);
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
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const auto& theme = UseTheme();
  const int section = workspace->settings_section.Get();
  auto edit = [dialogs, state](ModelVersion model) {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
    dialogs.Show([model](DialogContext context) { return ModelDialog(context, model); });
  };
  View compact_nav;
  if (compact) {
    compact_nav = Flow {
      CompactPillButton(app::strings::settings_general, [workspace] { workspace->settings_section = kGeneral; },
                        std::nullopt, section == kGeneral, true, "settings-nav-general"),
      CompactPillButton(app::strings::settings_models, [workspace] { workspace->settings_section = kModels; },
                        std::nullopt, section == kModels, true, "settings-nav-models"),
      CompactPillButton(app::strings::settings_instructions, [workspace] { workspace->settings_section = kInstructions; },
                        std::nullopt, section == kInstructions, true, "settings-nav-instructions"),
      CompactPillButton(app::strings::mcp_servers, [workspace] { workspace->settings_section = kMcp; },
                        std::nullopt, section == kMcp, true, "settings-nav-mcp"),
#if ARIAMIST_HAS_PLUGINS
      CompactPillButton(app::strings::plugins, [workspace] { workspace->settings_section = kPlugins; },
                        std::nullopt, section == kPlugins, true, "settings-nav-plugins"),
#endif
      CompactPillButton(app::strings::settings_about, [workspace] { workspace->settings_section = kAbout; },
                        std::nullopt, section == kAbout, true, "settings-nav-about"),
    }.With(Spacing(6.0F));
  }
  return Column {
    Row {
      compact ? ActionIcon(app::images::ic_arrow_left, app::strings::back_to_chats,
                           [workspace] { workspace->show_settings = false; }, false, true, "settings-back", 28.0F)
              : View{},
      Text(SettingsSectionTitle(section), TextRole::Title)
          .LineLimit(1)
          .Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Foreground(theme.colors.on_surface)),
      section == kModels && !state->Models().empty()
          ? SecondaryButton(app::strings::add_model, [edit] { edit({}); }, true, "add-model")
          : View{},
    }.With(
        Frame{.height = kHeaderHeight},
        Spacing(8.0F),
        Padding(EdgeInsets::Symmetric(compact ? 12.0F : 18.0F, 0.0F)),
        CrossAlign(CrossAxisAlignment::Center),
        Background(theme.colors.surface)
    ),
    ScrollView {
      Row {
        Column {
          compact ? std::move(compact_nav) : View{},
          SettingsSectionBody(section),
        }.With(
            Frame{.max_width = 640.0F},
            Grow(),
            Padding(EdgeInsets::Symmetric(20.0F, 18.0F)),
            Spacing(12.0F),
            CrossAlign(CrossAxisAlignment::Stretch)
        ),
      }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Start)),
    }.With(Grow(1.0F), ScrollBar()),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface)).Key("settings-page");
}

[[huxerui::composable]]
View SettingsDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto edit = [dialogs, state](ModelVersion model) {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
    dialogs.Show([model](DialogContext context) { return ModelDialog(context, model); });
  };
  return DialogFrame(DialogSize::Wide, {
    GeneralSection(),
    ModelsSection(),
    McpSection(),
    AboutSection(),
  }, Row {
    state->Models().empty() ? View{} : SecondaryButton(app::strings::add_model, [edit] { edit({}); }),
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View ModelPicker(std::optional<kit::RunStartBinding>) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto anchor = UseViewHandle();
  auto popup = UsePopup();
  auto open = UseState(false);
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
           Background(open.Get() ? theme.colors.surface_container_low : Color::Transparent()),
           CornerRadius(13.0F),
           SurfaceHover(theme, 13.0F))
        .OnClick([state, anchor, popup, open, echo, selected_model] {
          std::vector<CheckPopupEntry> entries;
          if (selected_model) {
            entries.push_back({.kind = CheckPopupEntry::Kind::Header, .label = "Reasoning effort"});
            for (const auto& choice : reasoning_efforts) {
              entries.push_back({
                  .label = choice.label,
                  .checked = selected_model->reasoning_effort == choice.value,
                  .on_click = [state, model = *selected_model, effort = choice.value] {
                    state->SetReasoningEffort(std::move(model), effort);
                  },
                  .key = "effort-row-" + (choice.value.empty() ? std::string("default") : choice.value),
              });
            }
            entries.push_back({.kind = CheckPopupEntry::Kind::Section});
          }
          entries.push_back({
              .label = app::strings::use_default,
              .checked = false,
              .on_click = [state] { state->SelectModel({}, true); },
              .key = "model-row-default",
          });
          for (const auto& model : state->Models()) {
            entries.push_back({
                .label = model.ref.id.value == "ariamist.echo" ? StringVariant(echo) : StringVariant(state->Describe(model.ref)),
                .checked = state->next->model == model.ref,
                .on_click = [state, id = model.ref.id] { state->SelectModel(id, true); },
                .key = "model-row-" + model.ref.id.value,
            });
          }
          open = true;
          ShowCheckPopup(popup, anchor, std::move(entries),
              {.placement = {AnchorSide::Above, AnchorAlignment::Start}, .gap = 6.0F},
              [open] { open = false; });
        }).Key("model-picker"),
    selected_model && !selected_model->reasoning_effort.empty()
        ? Badge(EffortText(selected_model->reasoning_effort)) : View{},
    !draft.skills->empty() ? Badge("skills/" + draft.skills->front().id.value, BadgeTone::Accent) : View{},
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

} // namespace ariamist
