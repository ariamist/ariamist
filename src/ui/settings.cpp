#include <app_resources.h>
#include <algorithm>
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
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
    case ModelNotice::Saved: return Text(app::strings::model_saved);
    case ModelNotice::MemoryOnly: return Text(app::strings::memory_only);
    case ModelNotice::Testing: return Text(app::strings::testing);
    case ModelNotice::Cancelled: return Text(app::strings::test_cancelled);
    case ModelNotice::Failed:
      return Text(ConnectionError(state->test_error)).With(Foreground(UseTheme().colors.error));
    case ModelNotice::Connected: {
      const auto& caps = state->tested_capabilities;
      auto summary = UseString(app::strings::connected);
      if (caps.image_input) summary += " · " + UseString(app::strings::images_cap);
      if (caps.file_input) summary += " · " + UseString(app::strings::files_cap);
      if (caps.structured_output) summary += " · " + UseString(app::strings::structured_cap);
      return Text(summary);
    }
  }
  return View{};
}

struct Protocol {
  std::string label;
  std::string provider;
  std::string protocol;
};

const Protocol protocols[] = {
    {"OpenAI Chat", "openai", "chat-completions"},
    {"DeepSeek", "deepseek", "chat-completions"},
    {"GLM", "zhipu", "chat-completions"},
    {"Gemini Chat", "google", "chat-completions"},
    {"Compatible", "compatible", "chat-completions"},
    {"Anthropic Messages", "anthropic", "messages"},
    {"OpenAI Responses", "openai", "responses"},
    {"Gemini GenerateContent", "google", "generate-content"},
    {"Gemini Interactions", "google", "interactions"},
};

} // namespace

[[huxerui::composable]]
View SettingsPanel(std::vector<View> fields, View actions) {
  const auto size = UseWindow().ClientSize();
  const auto max_height = std::clamp(size.height - 156.0F, 80.0F, 520.0F);
  return Column {
    ScrollView {
      Column(std::move(fields)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(Frame{.max_height = max_height}, ScrollBar()),
    std::move(actions),
  }.With(Padding(20.0F), Spacing(12.0F), Frame{.width = 360.0F}, CrossAlign(CrossAxisAlignment::Stretch),
         Background(UseTheme().colors.surface), CornerRadius(14.0F));
}

namespace {

[[huxerui::composable]]
View ModelDialog(DialogContext dialog, ModelVersion input) {
  auto state = UseService<AgentAppState>();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  int index = 0;
  for (int i = 0; i < std::size(protocols); ++i) {
    if (protocols[i].provider == input.endpoint.provider && protocols[i].protocol == input.endpoint.protocol) index = i;
  }
  auto selected = UseState(index);
  auto images = UseState(input.image_input);
  const auto& protocol = protocols[selected.Get()].protocol;
  const bool supports_images = protocol == "chat-completions" || protocol == "generate-content" ||
                               protocol == "interactions";
  auto name = UseState(TextEditingValue::FromText(input.endpoint.model));
  auto url = UseState(TextEditingValue::FromText(input.endpoint.base_url.value_or("https://api.openai.com/v1")));
  auto token = UseState(TextEditingValue{});
  auto submit = [=](bool test) {
    const auto& type = protocols[selected.Get()];
    ModelVersion model{input.ref, {type.provider, name->text, type.protocol, url->text}, "", supports_images && images.Get()};
    if (test) {
      state->TestConnection(std::move(model), token->text);
      return;
    }
    state->SaveModel(std::move(model), token->text);
    token = TextEditingValue{};
  };
  const bool valid = !state->busy && !token->text.empty() && !name->text.empty() && !url->text.empty();
  Lifecycle([state] { return [state] { state->CancelTest(); }; });
  return SettingsPanel({
    Text(input.ref.id.value.empty() ? app::strings::add_model : app::strings::edit_model, TextRole::Title),
    Chip(protocols[selected.Get()].label).With(anchor).OnClick([menu, anchor, selected, images] {
      std::vector<MenuEntry> entries;
      for (int i = 0; i < std::size(protocols); ++i)
        entries.emplace_back(MenuItem(protocols[i].label, [selected, i, images] { if (selected.Get() != i) images = false; selected = i; }).Checked(selected == i));
      menu.Show(anchor, std::move(entries));
    }),
    TextField(url).Label(app::strings::base_url).OnChanged([url](const TextEditingValue& value) { url = value; }).Key("model-url"),
    TextField(name).Label(app::strings::model).OnChanged([name](const TextEditingValue& value) { name = value; }).Key("model-name"),
    TextField(token).Label(app::strings::api_key).Secure().OnChanged([token](const TextEditingValue& value) { token = value; })
        .Key("model-secret"),
    supports_images ? Chip(app::strings::image_capability, images.Get())
        .OnChanged([images](bool on) { images = on; }).Key("model-images") : View{},
    state->testing ? Chip(app::strings::cancel_test).OnClick([state] { state->CancelTest(); })
                   : Chip(app::strings::test_connection).OnClick([submit] { submit(true); }).With(Enabled{valid}).Key("probe"),
    state->error->has_value() ? Text(HostError(state->error->value())).With(Foreground(UseTheme().colors.error)) : View{},
    ModelFeedback(),
  }, Row {
    Spacer(),
    Chip(app::strings::close).OnClick([dialog] { dialog.Dismiss(); }),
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
  return Row {
    Chip(disabled ? StringVariant::Format(app::strings::disabled_model, label) : StringVariant(label), state->Preference("default_model") == id.value)
        .OnChanged([state, id](bool) { state->SelectModel(id, false); }).With(Grow(), Enabled{!disabled && !state->busy}),
    id.value.starts_with("user-") ? Chip("…").With(anchor).OnClick([=] {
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
  }.With(Spacing(6.0F));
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
      return SettingsPanel({
        Text(state->Describe(model->ref), TextRole::Title),
        Text(model->endpoint.base_url.value_or("")),
        Text(rejected ? app::strings::rejected_key : app::strings::temporary_key),
        TextField(key).Label(app::strings::api_key).Secure()
            .OnChanged([key](const TextEditingValue& value) { key = value; }).OnSubmitted([tasks, apply] { tasks.Post(apply); }).Key("restore-secret"),
      }, Row {
        Spacer(),
        Chip(app::strings::cancel).OnClick([context] { context.Dismiss(); }),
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

[[huxerui::composable]]
View SettingsDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto appearance = state->Preference("appearance");
  auto language = state->Preference("language");
  auto dialogs = UseDialog();
  auto edit = [dialogs, state](ModelVersion model) {
    state->notice = ModelNotice::None;
    state->error = std::nullopt;
    dialogs.Show([model](DialogContext context) { return ModelDialog(context, model); });
  };
  std::vector<View> rows;
  for (const auto& model : state->Models(true)) rows.push_back(ModelRow(model).Key(model.ref.id.value));
  return SettingsPanel({
    Text(app::strings::settings, TextRole::Title),
    Text(app::strings::appearance, TextRole::Label),
    Row {
      Chip(app::strings::system, appearance != "light" && appearance != "dark")
          .OnChanged([state](bool) { state->SetPreference("appearance", "system"); }),
      Chip(app::strings::light, appearance == "light").OnChanged([state](bool) { state->SetPreference("appearance", "light"); }),
      Chip(app::strings::dark, appearance == "dark").OnChanged([state](bool) { state->SetPreference("appearance", "dark"); }),
    }.With(Spacing(6.0F)),
    Text(app::strings::language, TextRole::Label),
    Row {
      Chip(app::strings::system, language != "en" && language != "zh").OnChanged([state](bool) { state->SetPreference("language", "system"); }),
      Chip("English", language == "en").OnChanged([state](bool) { state->SetPreference("language", "en"); }).Key("lang-en"),
      Chip("中文", language == "zh").OnChanged([state](bool) { state->SetPreference("language", "zh"); }).Key("lang-zh"),
    }.With(Spacing(6.0F)),
    Text(app::strings::default_model, TextRole::Label),
    state->error->has_value() ? Text(HostError(state->error->value())).With(Foreground(UseTheme().colors.error)) : View{},
    rows.empty() ? View(Text(state->next->model && state->next->model->id.value == "ariamist.echo" ?
                                UseString(app::strings::local_echo) : state->model_label.Get()))
                 : Column(std::move(rows)).With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    Chip(app::strings::user_rules).OnClick([dialogs] { dialogs.Show([](DialogContext d) { return RuleEditor(d, {}); }); }),
    Chip(app::strings::mcp_servers).OnClick([dialogs] { dialogs.Show(McpDialog); }).Key("mcp-settings"),
#if ARIAMIST_DESKTOP
    UpdateSettings(),
#endif
  }, Row {
    state->Models().empty() ? View{} : Chip(app::strings::add_model).OnClick([edit] { edit({}); }),
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View ModelPicker(std::optional<kit::RunStartBinding> running) {
  auto state = UseService<AgentAppState>();
  auto anchor = UseViewHandle();
  auto menu = UseMenu();
  const auto echo = UseString(app::strings::local_echo);
  const auto next = state->MissingSelection() ? UseString(app::strings::choose_model)
                    : state->next->model && state->next->model->id.value == "ariamist.echo" ? echo : state->model_label.Get();
  return Flow {
    state->UsingPreset() ? AgentActivity() : View{},
    state->Collaborative() ? Collaboration() : View{},
    state->CanUseImages() ? ImagePicker() : View{},
    running ? Text(StringVariant::Format(app::strings::running_model,
        running->model.id.value == "ariamist.echo" ? echo : state->Describe(running->model)), TextRole::Label) : View{},
    Chip(StringVariant::Format(state->HasOverride() ? app::strings::once_model : app::strings::next_model, next)).With(anchor).OnClick([state, anchor, menu, echo] {
      std::vector<MenuEntry> entries;
      std::vector<MenuEntry> once;
      for (const auto& model : state->Models()) {
        once.emplace_back(MenuItem(model.ref.id.value == "ariamist.echo" ? echo : state->Describe(model.ref), [state, ref = model.ref] { state->SelectOnce(ref); }));
      }
      entries.emplace_back(MenuItem(app::strings::use_once, std::move(once)));
      if (state->HasOverride()) entries.emplace_back(MenuItem(app::strings::clear_override, [state] { state->SelectOnce({}); }));
      entries.emplace_back(MenuSection{});
      entries.emplace_back(MenuItem(app::strings::use_default, [state] { state->SelectModel({}, true); }));
      for (const auto& model : state->Models()) {
        entries.emplace_back(MenuItem(model.ref.id.value == "ariamist.echo" ? echo : state->Describe(model.ref), [state, id = model.ref.id] {
          state->SelectModel(id, true);
        }).Checked(!state->HasOverride() && state->next->model == model.ref));
      }
      menu.Show(anchor, std::move(entries));
    }),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center));
}

} // namespace ariamist
