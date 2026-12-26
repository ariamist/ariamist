#include <app_resources.h>
#include "ui/design.h"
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

[[huxerui::composable]]
View EditPreset(DialogContext dialog, Preset initial) {
  auto host = UseService<AgentAppState>();
  auto name = UseState(TextEditingValue::FromText(initial.name));
  auto instructions = UseState(TextEditingValue::FromText(initial.instructions));
  auto model = UseState(initial.model);
  auto tools = UseState(initial.tools);
  auto exchange = UseState(initial.exchange);
  auto delegates = UseState(initial.exchange ? initial.targets : initial.delegates);
  auto turns = UseState(static_cast<double>(initial.turns));
  auto calls = UseState(static_cast<double>(initial.calls));
  auto submitted = UseState(false);
  auto anchor = UseViewHandle();
  auto popup = UsePopup();
  const auto& theme = UseTheme();
  const auto echo = UseString(app::strings::local_echo);
  auto label = UseString(app::strings::choose_model);
  for (auto& item : host->Models()) {
    if (item.ref.id == model.Get()) label = item.ref.id.value == "ariamist.echo" ? echo : host->Describe(item.ref);
  }
  std::vector<View> rows{
    DialogHeader(initial.family.empty() ? UseString(app::strings::new_preset) : initial.Label()),
    TextField(name).Variant(TextFieldVariant::Outlined).Label(app::strings::preset_name)
        .OnChanged([name](const TextEditingValue& v) { name = v; }).Key("preset-name"),
    TextField(instructions).Variant(TextFieldVariant::Outlined).Label(app::strings::preset_instructions)
        .LineLimits(TextFieldLineLimits::MultiLine(2, 5))
        .OnChanged([instructions](const TextEditingValue& v) { instructions = v; }).Key("preset-instructions"),
    SectionCard({
      SettingRow(app::strings::default_model,
          Row {
            Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
                .With(Foreground(theme.colors.on_surface)),
            Icon(app::images::ic_chevron_down, 11.0F, theme.colors.on_surface_variant),
          }.With(anchor, Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
                 Padding(EdgeInsets::Symmetric(8.0F, 4.0F)), Frame{.min_height = 26.0F},
                 Background(theme.colors.surface),
                 Border{theme.colors.outline, 1.0F},
                 CornerRadius(theme.shapes.small))
              .OnClick([=] {
                std::vector<CheckPopupEntry> entries;
                for (auto& item : host->Models()) {
                  auto id = item.ref.id;
                  entries.push_back({
                      .label = id.value == "ariamist.echo" ? StringVariant(echo) : StringVariant(host->Describe(item.ref)),
                      .checked = id == model.Get(),
                      .on_click = [=] {
                        if (model.Get() != id) {
                          model = id;
                          delegates = std::vector<kit::AgentId>{};
                        }
                      },
                  });
                }
                ShowCheckPopup(popup, anchor, std::move(entries));
              }).Key("preset-model")),
      Divider(),
      SettingRow(app::strings::exchange_enable, Switch(exchange.Get()).OnChanged([=](bool value) {
        exchange = value;
        tools = PresetTools::None;
        delegates = std::vector<kit::AgentId>{};
      }).Key("exchange-toggle")),
    }, 10.0F, 8.0F),
  };
  if (!exchange.Get()) {
    std::vector<SegmentOption> access;
    for (const auto level : {PresetTools::None, PresetTools::Read, PresetTools::Edit}) {
      auto title = level == PresetTools::None ? app::strings::preset_none :
                   level == PresetTools::Read ? app::strings::preset_read : app::strings::preset_edit;
      access.push_back({title, tools.Get() == level, [=] {
        if (level < tools.Get()) delegates = std::vector<kit::AgentId>{};
        tools = level;
      }});
    }
    rows.push_back(SectionCard({
      SettingRow(app::strings::preset_tools, SegmentBar(std::move(access))),
    }, 10.0F, 0.0F));
  }
  std::vector<View> delegate_chips;
  std::set<kit::AgentId> displayed;
  for (auto& p : host->Presets()) {
    if (p.family == initial.family || p.exchange != exchange.Get()) continue;
    if (!exchange.Get() && (p.model != model.Get() || p.tools > tools.Get() || !p.delegates.empty())) continue;
    const auto id = p.Ref().id;
    displayed.insert(id);
    delegate_chips.push_back(Chip(p.Label(), std::ranges::find(delegates.Get(), id) != delegates->end())
        .OnChanged([=](bool on) {
          auto selected = delegates.Get();
          std::erase(selected, id);
          if (on) selected.push_back(id);
          delegates = std::move(selected);
        }));
  }
  // Older bindings stay visible until explicitly removed.
  for (const auto& id : delegates.Get()) {
    if (!displayed.contains(id)) {
      delegate_chips.push_back(Chip(id.value, true).OnChanged([delegates, id](bool) {
        auto selected = delegates.Get();
        std::erase(selected, id);
        delegates = std::move(selected);
      }));
    }
  }
  rows.push_back(SectionCard({
    SectionTitle(exchange.Get() ? app::strings::exchange_allowed : app::strings::preset_delegates),
    Text(exchange.Get() ? app::strings::exchange_scope : app::strings::preset_scope, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)),
    delegate_chips.empty() ? View{} : Flow(std::move(delegate_chips)).With(Spacing(6.0F)),
  }, 10.0F, 6.0F));
  rows.push_back(SectionCard({
    SectionTitle(app::strings::preset_limits),
    Row {
      SpinBox(turns.Get()).Label(app::strings::preset_turns).Range(1.0, 32.0).Step(1.0).Decimals(0)
          .Variant(TextFieldVariant::Outlined)
          .OnChanged([turns](double v) { turns = v; }).With(Grow()),
      SpinBox(calls.Get()).Label(app::strings::preset_calls).Range(0.0, 64.0).Step(1.0).Decimals(0)
          .Variant(TextFieldVariant::Outlined)
          .OnChanged([calls](double v) { calls = v; }).With(Grow()),
    }.With(Spacing(10.0F)),
  }, 10.0F, 8.0F));
  const unsigned turn_value = static_cast<unsigned>(std::clamp(turns.Get(), 0.0, 1000.0));
  const unsigned call_value = static_cast<unsigned>(std::clamp(calls.Get(), 0.0, 1000.0));
  const bool valid = !name->text.empty() && !instructions->text.empty() && !model->value.empty() &&
                     turn_value > 0 && turn_value <= 32 && call_value <= 64 && delegates->size() <= 8;
  if (submitted.Get() && !host->busy && !host->error->has_value()) {
    return DialogFrame(DialogSize::Compact, {
      StatusBanner(BannerTone::Success, app::strings::preset_note),
    }, Row {
      Spacer(),
      Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }).Key("preset-saved"),
    });
  }
  if (host->error->has_value())
    rows.push_back(StatusBanner(BannerTone::Error, HostError(host->error->value())));
  return DialogFrame(DialogSize::Wide, std::move(rows), Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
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
      value.turns = turn_value;
      value.calls = call_value;
      submitted = true;
      host->SavePreset(std::move(value));
    }).With(Enabled{valid && !host->busy}).Key("preset-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace

[[huxerui::composable]]
View PresetsDialog(DialogContext dialog) {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto folder = host->Folder();
  const auto& theme = UseTheme();
  auto edit = [host, dialogs](Preset p) {
    host->error = std::nullopt;
    dialogs.Show([p](DialogContext context) { return EditPreset(context, p); });
  };
  std::vector<View> rows{
    DialogHeader(app::strings::presets, app::strings::preset_note),
    Text(app::strings::preset_context, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
  };
  for (const auto& p : host->Presets()) {
    auto id = p.Ref().id;
    auto start = [=](bool in_folder) {
      host->StartPreset(id, in_folder);
      workspace->compact_pane = CompactPane::Chat;
      workspace->show_settings = false;
      dialog.Dismiss();
    };
    const bool ready = host->CanStartPreset(p);
    auto tool_badge = p.exchange ? Badge(app::strings::exchange, BadgeTone::Accent)
                    : p.tools == PresetTools::Edit ? Badge(app::strings::preset_edit, BadgeTone::Warning)
                    : p.tools == PresetTools::Read ? Badge(app::strings::preset_read, BadgeTone::Success)
                    : Badge(app::strings::preset_none, BadgeTone::Neutral);
    std::vector<View> card{
      Row {
        Text(p.Label(), TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
        std::move(tool_badge),
        SecondaryButton(app::strings::edit, [=] { edit(p); }),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    };
    if (ready) {
      card.push_back(Flow {
        CompactPillButton(app::strings::preset_chat, [=] { start(false); }, std::nullopt, false, true, "preset-start-" + id.value),
        (folder && !folder->path.empty() && host->CanOpenFolder() && p.tools != PresetTools::None)
            ? CompactPillButton(app::strings::preset_folder, [=] { start(true); }, app::images::ic_folder)
            : View{},
      }.With(Spacing(6.0F)));
    } else if (!host->busy) {
      card.push_back(StatusBanner(BannerTone::Warning, host->Disabled(p.model) ? app::strings::unavailable : app::strings::preset_pending));
    }
    rows.push_back(SectionCard(std::move(card), 10.0F, 8.0F));
  }
  return DialogFrame(DialogSize::Standard, std::move(rows), Row {
    SecondaryButton(app::strings::new_preset, [=] {
      Preset p;
      if (host->next->model) p.model = host->next->model->id;
      edit(p);
    }, true, "preset-add"),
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
  std::vector<View> rows{DialogHeader(app::strings::agent_activity)};
  auto current = snapshot.Get();
  const auto& theme = UseTheme();
  const auto analyst = UseString(app::strings::agent_analyst);
  const auto reviewer = UseString(app::strings::agent_reviewer);
  if (current) {
    const bool ordinary = host->AgentLabel(current->summary.agent).empty();
    if (ordinary && std::ranges::none_of(current->runs, [](const auto& run) { return run.parent.has_value(); }))
      rows.push_back(Text(app::strings::agent_empty, TextRole::Body).With(Foreground(theme.colors.on_surface_variant)));
    for (const auto& run : std::views::reverse(current->runs)) {
      if (ordinary && !run.parent) continue;
      auto label = host->AgentLabel(run.agent);
      if (run.agent.id.value == "ariamist.analyst") label = analyst;
      if (run.agent.id.value == "ariamist.reviewer") label = reviewer;
      const auto tone = run.state == kit::RunState::Succeeded ? BadgeTone::Success
                      : run.state == kit::RunState::Failed ? BadgeTone::Danger
                      : run.state == kit::RunState::WaitingForInput || run.state == kit::RunState::WaitingForReply
                            ? BadgeTone::Warning
                      : run.state == kit::RunState::Cancelled ? BadgeTone::Neutral
                      : BadgeTone::Accent;
      std::vector<View> card{
        Row {
          Text(label.empty() ? run.agent.id.value : label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
              .With(Grow()).Key("agent-run-" + run.id.value),
          Badge(Status(run), tone),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
        Text(run.id.value, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      };
      if (!run.delegated_task.empty())
        card.push_back(Text(run.delegated_task, TextRole::Body).Key("agent-task-" + run.id.value));
      if (run.parent && run.result && !run.result->summary.empty()) {
        card.push_back(SectionTitle(app::strings::agent_result));
        card.push_back(Text(run.result->summary, TextRole::Body).Key("agent-result-" + run.id.value));
      }
      if (run.parent)
        card.push_back(Text(StringVariant::Format(app::strings::agent_parent, run.parent->value), TextRole::Label)
                           .With(Foreground(theme.colors.on_surface_variant)));
      card.push_back(Text(StringVariant::Format(app::strings::agent_history, run.usage.model_turns, run.usage.tool_calls),
                          TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
      for (const auto& item : current->interactions) {
        if (item.run == run.id && item.state == kit::InteractionState::Pending) {
          if (auto approval = std::get_if<kit::ToolApproval>(&item.body))
            card.push_back(StatusBanner(BannerTone::Warning,
                UseString(app::strings::agent_pending) + " · " + approval->preview.title));
        }
      }
      rows.push_back(SectionCard(std::move(card), 10.0F, 4.0F));
    }
  }
  return DialogFrame(DialogSize::Standard, std::move(rows), Row {
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  });
}

} // namespace

[[huxerui::composable]]
View AgentActivityDialog(DialogContext dialog, std::shared_ptr<kit::Conversation> chat) {
  return ActivityDialog(dialog, std::move(chat));
}

[[huxerui::composable]]
View AgentActivity() {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto chat = host->conversation.Get();
  auto view = chat ? chat->Snapshot() : nullptr;
  if (!view) return View{};
  return CompactPillButton(host->AgentLabel(view->summary.agent), [dialogs, chat] {
    dialogs.Show([chat](DialogContext dialog) { return ActivityDialog(dialog, chat); });
  }, app::images::ic_agents, false, true, "agent-activity")
      .With(Tooltip(app::strings::agent_activity));
}

} // namespace ariamist
