#include <app_resources.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace {
namespace kit = huxerui::agentkit;
using namespace std::chrono;

std::tm LocalTime(std::int64_t seconds) {
  auto time = static_cast<std::time_t>(seconds);
  if (auto local = std::localtime(&time)) return *local;
  return {};
}

std::string TimeLabel(std::int64_t seconds) {
  auto local = LocalTime(seconds);
  char label[32]{};
  std::strftime(label, sizeof(label), "%Y-%m-%d %H:%M", &local);
  return label;
}

std::string ClockLabel(minutes time) {
  std::tm value{};
  value.tm_hour = int(time.count() / 60);
  value.tm_min = int(time.count() % 60);
  char label[8]{};
  std::strftime(label, sizeof(label), "%H:%M", &value);
  return label;
}

std::int64_t Timestamp(year_month_day date, minutes time) {
  std::tm value{};
  value.tm_year = int(date.year()) - 1900;
  value.tm_mon = int(unsigned(date.month())) - 1;
  value.tm_mday = int(unsigned(date.day()));
  value.tm_hour = int(time.count() / 60);
  value.tm_min = int(time.count() % 60);
  value.tm_isdst = -1;
  auto stamp = std::mktime(&value);
  // Reject local times inside a daylight-saving gap.
  return value.tm_hour * 60 + value.tm_min == time.count() ? stamp : -1;
}

std::string SessionLabel(const kit::SessionSummary& session, const std::string& placeholder) {
  const auto& id = session.id.value;
  return (session.title_source == kit::SessionTitleSource::Placeholder ? placeholder : session.title) +
         " · " + id.substr(id.size() > 6 ? id.size() - 6 : 0);
}

[[huxerui::composable]]
View ScheduleEditor(DialogContext dialog, ScheduledPrompt item) {
  auto state = UseService<AgentAppState>();
  auto target = UseState(item.session.empty() ? state->active->value : item.session);
  auto prompt = UseState(TextEditingValue::FromText(item.prompt));
  auto interval = UseState(TextEditingValue::FromText(item.interval_minutes ? std::to_string(item.interval_minutes) : ""));
  const auto now = std::time(nullptr);
  const auto initial = LocalTime(item.due > now ? item.due : now + 300);
  auto date = UseState(year{initial.tm_year + 1900}/unsigned(initial.tm_mon + 1)/unsigned(initial.tm_mday));
  auto calendar = UseState(false);
  auto clock = UseState(false);
  auto time = UseState(minutes{initial.tm_hour * 60 + initial.tm_min});
  const auto due = Timestamp(date.Get(), time.Get());
  std::uint32_t repeat = 0;
  auto end = interval->text.data() + interval->text.size();
  auto parsed = std::from_chars(interval->text.data(), end, repeat);
  const bool valid = interval->text.empty() ||
      (parsed.ec == std::errc{} && parsed.ptr == end && repeat > 0 && repeat <= 525600);
  auto rows = state->sessions.Get();
  std::erase_if(rows, [](const auto& row) { return row.lifecycle != kit::SessionLifecycle::Open; });
  const auto placeholder = UseString(app::strings::new_conversation);
  const auto selected = std::ranges::find_if(rows, [&](const auto& row) { return row.id.value == target.Get(); });
  const bool ready = selected != rows.end() && valid && due > now && !state->busy &&
                     prompt->text.find_first_not_of(" \t\n\r") != std::string::npos;
  auto saving = UseState(false);
  Lifecycle([=] {
    if (!saving.Get() || state->busy) return;
    saving = false;
    if (!state->error->has_value()) dialog.Dismiss();
  }, saving.Get(), state->busy.Get());
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(item.id.empty() ? app::strings::schedule_add : app::strings::edit),
    Text(app::strings::schedule_session, TextRole::Label),
    rows.empty() ? View{} : Select(rows, selected == rows.end() ? 0 : std::size_t(selected - rows.begin()),
        [placeholder](const kit::SessionSummary& row) {
          return Text(SessionLabel(row, placeholder)).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
              .Key("schedule-target/" + row.id.value);
        }).OnChanged([rows, target](std::size_t i) { target = rows.at(i).id.value; }).Key("schedule-session"),
    state->has_more ? SecondaryButton(app::strings::load_more, [state] { state->LoadMore(); }) : View{},
    TextField(prompt).Label(app::strings::schedule_prompt).Variant(TextFieldVariant::Outlined)
        .LineLimits(TextFieldLineLimits::MultiLine(3, 7))
        .OnChanged([prompt](const TextEditingValue& value) { prompt = value; }).Key("schedule-prompt"),
    SettingRow(app::strings::schedule_date, SecondaryButton(TimeLabel(Timestamp(date.Get(), hours{12})).substr(0, 10),
        [calendar, clock] { clock = false; calendar = !calendar.Get(); }, true, "schedule-date")),
    calendar.Get() ? DatePicker(date).OnChanged([date, calendar](year_month_day next) {
      date = next;
      calendar = false;
    }).Key("schedule-calendar") : View{},
    SettingRow(app::strings::schedule_time, SecondaryButton(ClockLabel(time.Get()),
        [clock, calendar] { calendar = false; clock = !clock.Get(); }, true, "schedule-time")),
    clock.Get() ? TimePicker(time).Step(minutes{1})
        .OnChanged([time](minutes next) { time = next; }).Key("schedule-clock") : View{},
    TextField(interval).Label(app::strings::schedule_interval).Variant(TextFieldVariant::Outlined)
        .OnChanged([interval](const TextEditingValue& value) { interval = value; }).Key("schedule-interval"),
    Text(!valid ? app::strings::schedule_invalid : due <= now ? app::strings::schedule_future :
          app::strings::schedule_hint, TextRole::Label)
        .With(Foreground(!valid || due <= now ? UseTheme().colors.error : UseTheme().colors.on_surface_variant)),
    state->error->has_value() ? StatusBanner(BannerTone::Error, HostError(state->error->value())) : View{},
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([=] {
      if (!ready || state->busy || due <= std::time(nullptr)) return;
      saving = true;
      state->SaveSchedule({item.id, target.Get(), prompt->text, due, repeat});
    }).With(Enabled{ready}).Key("schedule-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace

[[huxerui::composable]]
View ScheduleSettings() {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  const auto secondary = UseTheme().colors.on_surface_variant;
  auto edit = [dialogs](ScheduledPrompt item) {
    dialogs.Show([item](DialogContext dialog) { return ScheduleEditor(dialog, item); });
  };
  std::vector<View> rows{
    Text(app::strings::schedule_note, TextRole::Label).With(Foreground(secondary)),
    SecondaryButton(app::strings::schedule_add, [edit] { edit({}); }, !state->busy, "schedule-add"),
  };
  if (state->error->has_value()) rows.push_back(StatusBanner(BannerTone::Error, HostError(state->error->value())));
  const auto placeholder = UseString(app::strings::new_conversation);
  for (const auto& item : state->Schedules()) {
    const auto& sessions = state->sessions.Get();
    auto session = std::ranges::find_if(sessions, [&](const auto& row) { return row.id.value == item.session; });
    auto label = session == sessions.end() ? item.session : SessionLabel(*session, placeholder);
    const bool complete = !item.interval_minutes && item.last_attempt != 0;
    const auto status = item.status == "failed" ? app::strings::schedule_failed :
        item.status == "sent" ? app::strings::schedule_sent : app::strings::schedule_reserved;
    rows.push_back(Column {
      Divider(),
      Row {
        Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        complete ? View{} : Switch(item.enabled).OnChanged([state, item](bool enabled) {
          auto changed = item;
          changed.enabled = enabled;
          state->SaveSchedule(std::move(changed));
        }).With(Enabled{!state->busy}).Key("schedule-enabled/" + item.id),
        ActionIcon(app::images::ic_settings, app::strings::edit, [edit, item] { edit(item); },
                   false, !state->busy, "schedule-edit/" + item.id),
        ActionIcon(app::images::ic_trash, app::strings::delete_action, [state, dialogs, item] {
          dialogs.Show(app::strings::schedule_delete, item.prompt, app::strings::delete_action,
                       app::strings::cancel, [state, item] { state->RemoveSchedule(item.id); });
        }, false, !state->busy, "schedule-delete/" + item.id),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
      Text(item.prompt).LineLimit(3).Overflow(TextOverflow::Ellipsis),
      Text(TimeLabel(item.due) + " · " + (item.interval_minutes ?
          UseString(StringVariant::Format(app::strings::schedule_every, item.interval_minutes)) :
          UseString(app::strings::schedule_once)), TextRole::Label).With(Foreground(secondary)),
      item.last_attempt ? Text(UseString(status) + " · " + TimeLabel(item.last_attempt), TextRole::Label)
          .With(Foreground(item.status == "failed" ? UseTheme().colors.error : secondary)) : View{},
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key("schedule/" + item.id));
  }
  return Column(std::move(rows)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
} // namespace ariamist
