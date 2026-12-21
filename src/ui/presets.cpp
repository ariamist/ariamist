#include <app_resources.h>
#include "ui/workspace.h"

#include <algorithm>
#include <charconv>
#include <set>
#include <ranges>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {

unsigned Limit(const std::string& value) {
  unsigned number{};
  const auto end = value.data() + value.size();
  const auto [last, ec] = std::from_chars(value.data(), end, number);
  return ec == std::errc{} && last == end ? number : 1000;
}

[[huxerui::composable]]
View EditPreset(DialogContext dialog, Preset initial) {
  auto host = UseService<AgentAppState>();
  auto name = UseState(TextEditingValue::FromText(initial.name));
  auto instructions = UseState(TextEditingValue::FromText(initial.instructions));
  auto model = UseState(initial.model);
  auto tools = UseState(initial.tools);
  auto exchange = UseState(initial.exchange);
  auto delegates = UseState(initial.exchange ? initial.targets : initial.delegates);
  auto turns = UseState(TextEditingValue::FromText(std::to_string(initial.turns)));
  auto calls = UseState(TextEditingValue::FromText(std::to_string(initial.calls)));
  auto submitted = UseState(false);
  auto anchor = UseViewHandle();
  auto menu = UseMenu();
  const auto echo = UseString(app::strings::local_echo);
  auto label = UseString(app::strings::choose_model);
  for (auto& item : host->Models()) {
    if (item.ref.id == model.Get()) label = item.ref.id.value == "ariamist.echo" ? echo : host->Describe(item.ref);
  }
  std::vector<View> rows{
    Text(initial.family.empty() ? UseString(app::strings::new_preset) : initial.Label(), TextRole::Title),
    TextField(name).Label(app::strings::preset_name).OnChanged([name](const TextEditingValue& v) { name = v; }).Key("preset-name"),
    TextField(instructions).Label(app::strings::preset_instructions).LineLimits(TextFieldLineLimits::MultiLine(2, 5))
        .OnChanged([instructions](const TextEditingValue& v) { instructions = v; }).Key("preset-instructions"),
    Text(app::strings::default_model, TextRole::Label),
    Chip(label).With(anchor).OnClick([=] {
      std::vector<MenuEntry> entries;
      for (auto& item : host->Models()) {
        auto id = item.ref.id;
        entries.emplace_back(MenuItem(id.value == "ariamist.echo" ? echo : host->Describe(item.ref), [=] {
          if (model.Get() != id) {
            model = id;
            delegates = std::vector<kit::AgentId>{};
          }
        }).Checked(id == model.Get()));
      }
      menu.Show(anchor, std::move(entries));
    }).Key("preset-model"),
    Chip(app::strings::exchange_enable, exchange.Get()).OnChanged([=](bool value) {
      exchange = value;
      tools = PresetTools::None;
      delegates = std::vector<kit::AgentId>{};
    }).Key("exchange-toggle"),
    exchange.Get() ? View{} : Text(app::strings::preset_tools, TextRole::Label),
  };
  std::vector<View> access;
  for (const auto level : {PresetTools::None, PresetTools::Read, PresetTools::Edit}) {
    auto title = level == PresetTools::None ? app::strings::preset_none :
                 level == PresetTools::Read ? app::strings::preset_read : app::strings::preset_edit;
    access.push_back(Chip(title, tools.Get() == level).OnChanged([=](bool) {
      if (level < tools.Get()) delegates = std::vector<kit::AgentId>{};
      tools = level;
    }));
  }
  if (!exchange.Get()) rows.push_back(Flow(std::move(access)).With(Spacing(6.0F)));
  rows.push_back(Text(exchange.Get() ? app::strings::exchange_allowed : app::strings::preset_delegates, TextRole::Label));
  rows.push_back(Text(exchange.Get() ? app::strings::exchange_scope : app::strings::preset_scope, TextRole::Label));
  std::set<kit::AgentId> displayed;
  for (auto& p : host->Presets()) {
    if (p.family == initial.family || p.exchange != exchange.Get()) continue;
    if (!exchange.Get() && (p.model != model.Get() || p.tools > tools.Get() || !p.delegates.empty())) continue;
    const auto id = p.Ref().id;
    displayed.insert(id);
    rows.push_back(Chip(p.Label(), std::ranges::find(delegates.Get(), id) != delegates->end()).OnChanged([=](bool on) {
      auto selected = delegates.Get();
      std::erase(selected, id);
      if (on) selected.push_back(id);
      delegates = std::move(selected);
    }));
  }
  // Older bindings stay visible until explicitly removed.
  for (const auto& id : delegates.Get()) {
    if (!displayed.contains(id)) rows.push_back(Chip(id.value, true).OnChanged([delegates, id](bool) {
      auto selected = delegates.Get();
      std::erase(selected, id);
      delegates = std::move(selected);
    }));
  }
  rows.push_back(Text(app::strings::preset_limits, TextRole::Label));
  rows.push_back(TextField(turns).Label(app::strings::preset_turns).OnChanged([turns](const TextEditingValue& v) { turns = v; }));
  rows.push_back(TextField(calls).Label(app::strings::preset_calls).OnChanged([calls](const TextEditingValue& v) { calls = v; }));
  const bool valid = !name->text.empty() && !instructions->text.empty() && !model->value.empty() &&
                     Limit(turns->text) > 0 && Limit(turns->text) <= 32 && Limit(calls->text) <= 64 && delegates->size() <= 8;
  if (submitted.Get() && !host->busy && !host->error->has_value()) {
    return SettingsPanel({Text(app::strings::preset_note)},
        Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }).Key("preset-saved"));
  }
  if (host->error->has_value()) rows.push_back(Text(HostError(host->error->value())).With(Foreground(UseTheme().colors.error)));
  return SettingsPanel(std::move(rows), Row {
    Chip(app::strings::cancel).OnClick([dialog] { dialog.Dismiss(); }),
    Spacer(),
    Button(app::strings::save).OnClick([=] {
      auto value = initial;
      value.name = name->text;
      value.instructions = instructions->text;
      value.model = model.Get();
      value.tools = tools.Get();
      value.exchange = exchange.Get();
      value.delegates.clear();
      value.targets.clear();
      (value.exchange ? value.targets : value.delegates) = delegates.Get();
      value.turns = Limit(turns->text);
      value.calls = Limit(calls->text);
      submitted = true;
      host->SavePreset(std::move(value));
    }).With(Enabled{valid && !host->busy}).Key("preset-save"),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace

[[huxerui::composable]]
View PresetsDialog(DialogContext dialog) {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto folder = host->Folder();
  auto edit = [host, dialogs](Preset p) {
    host->error = std::nullopt;
    dialogs.Show([p](DialogContext context) { return EditPreset(context, p); });
  };
  std::vector<View> rows{
    Text(app::strings::presets, TextRole::Title),
    Text(app::strings::preset_note, TextRole::Label),
    Text(app::strings::preset_context, TextRole::Label),
  };
  for (const auto& p : host->Presets()) {
    auto id = p.Ref().id;
    auto start = [=](bool in_folder) {
      host->StartPreset(id, in_folder);
      workspace->compact_list = false;
      dialog.Dismiss();
    };
    const bool ready = host->CanStartPreset(p);
    rows.push_back(Divider());
    rows.push_back(Row {
      Text(p.Label()).With(Grow()),
      Chip(app::strings::edit).OnClick([=] { edit(p); }),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    if (ready) {
      rows.push_back(Chip(app::strings::preset_chat).OnClick([=] { start(false); }).Key("preset-start-" + id.value));
      if (folder && !folder->path.empty() && host->CanOpenFolder() && p.tools != PresetTools::None)
        rows.push_back(Chip(app::strings::preset_folder).OnClick([=] { start(true); }));
    } else if (!host->busy) {
      rows.push_back(Text(host->Disabled(p.model) ? app::strings::unavailable : app::strings::preset_pending));
    }
  }
  return SettingsPanel(std::move(rows), Row {
    Chip(app::strings::new_preset).OnClick([=] {
      Preset p;
      if (host->next->model) p.model = host->next->model->id;
      edit(p);
    }).Key("preset-add"),
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}

namespace {

StringResource Status(const kit::RunSnapshot& run) {
  using namespace app::strings;
  using End = kit::RunEndReason;
  if (run.result && run.result->structured) {
    auto detail = std::get_if<kit::JsonValue::Object>(&run.result->structured->value);
    if (detail && detail->contains("request") && detail->contains("status")) {
      if (auto status = std::get_if<std::string>(&detail->at("status").value)) {
        if (*status == "expired") return exchange_expired;
        if (*status == "declined") return exchange_declined;
        if (*status == "received") return exchange_received;
        if (*status == "withdrawn") return exchange_withdrawn;
        return exchange_failed;
      }
    }
  }
  if (run.end_reason == End::ParentCancelled) return agent_parent_stopped;
  if (run.end_reason == End::Deadline) return agent_timeout;
  if (run.end_reason == End::Budget || (run.failure && run.failure->code == kit::ErrorCode::BudgetExceeded))
    return agent_limit;
  if (run.end_reason == End::Interrupted) return agent_interrupted;
  if (run.end_reason == End::ToolOutcomeUnknown) return check_result;
  using enum kit::RunState;
  switch (run.state) {
    case WaitingForInput: return run.work_request ? exchange_review : agent_pending;
    case WaitingForReply: return agent_reply;
    case WaitingForDependency: return agent_waiting;
    case Cancelling: return agent_stopping;
    case Cancelled: return agent_stopped;
    case Succeeded: return agent_done;
    case Failed: return agent_failed;
    default: return agent_working;
  }
}

[[huxerui::composable]]
View ActivityDialog(DialogContext dialog, std::shared_ptr<kit::Conversation> chat) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto snapshot = UseState(chat->Snapshot());
  Lifecycle([chat, tasks, snapshot] {
    auto subscription = std::make_shared<std::optional<kit::Subscription>>();
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto observed = co_await chat->ObserveAsync([snapshot](auto result) {
        snapshot = result.Succeeded() ? result.Value() : nullptr;
      });
      if (observed.Succeeded()) *subscription = std::move(observed).Value();
      else snapshot = nullptr;
    });
    return [worker, subscription] { worker.Cancel(); subscription->reset(); };
  }, chat);
  std::vector<View> rows{Text(app::strings::agent_activity, TextRole::Title)};
  auto current = snapshot.Get();
  if (current) {
    for (const auto& run : std::views::reverse(current->runs)) {
      rows.push_back(Divider());
      rows.push_back(Text(host->AgentLabel(run.agent) + " · " + UseString(Status(run))).Key("agent-run-" + run.id.value));
      rows.push_back(Text(run.id.value, TextRole::Label));
      if (run.parent) rows.push_back(Text(StringVariant::Format(app::strings::agent_parent, run.parent->value), TextRole::Label));
      rows.push_back(Text(StringVariant::Format(app::strings::agent_history, run.usage.model_turns, run.usage.tool_calls),
                          TextRole::Label));
      for (const auto& item : current->interactions) {
        if (item.run == run.id && item.state == kit::InteractionState::Pending) {
          if (auto approval = std::get_if<kit::ToolApproval>(&item.body))
            rows.push_back(Text(UseString(app::strings::agent_pending) + " · " + approval->preview.title));
        }
      }
    }
  }
  return SettingsPanel(std::move(rows), Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }));
}

} // namespace

[[huxerui::composable]]
View AgentActivity() {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto chat = host->conversation.Get();
  auto view = chat ? chat->Snapshot() : nullptr;
  if (!view) return View{};
  return Chip(host->AgentLabel(view->summary.agent)).OnClick([dialogs, chat] {
    dialogs.Show([chat](DialogContext dialog) { return ActivityDialog(dialog, chat); });
  }).With(Tooltip(app::strings::agent_activity)).Key("agent-activity");
}

} // namespace ariamist
