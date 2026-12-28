#include <app_resources.h>
#include "config/cloud.h"
#include "config/discovery.h"
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

// Tab-local state survives hiding the panel and switching conversations.
// Credentials, prompts, remote task IDs and responses never enter the profile.
struct CloudTab {
  State<TextEditingValue> address{TextEditingValue{}};
  State<TextEditingValue> token{TextEditingValue{}};
  State<TextEditingValue> prompt{TextEditingValue{}};
  State<CloudAgent> agent{CloudAgent{}};
  State<CloudResult> result{CloudResult{}};
  State<bool> busy{false};
  State<bool> failed{false};
};

namespace {
StringResource StatusLabel(CloudStatus status) {
  switch (status) {
    case CloudStatus::Completed: return app::strings::cloud_done;
    case CloudStatus::Failed: return app::strings::cloud_failed;
    case CloudStatus::Canceled: return app::strings::cloud_stopped;
    case CloudStatus::Waiting: return app::strings::cloud_waiting;
    default: return app::strings::cloud_working;
  }
}

void Dispatch(TaskScope tasks, const std::shared_ptr<CloudTab>& tab, CloudAction action) {
  if (tab->busy) return;
  tab->busy = true;
  tab->failed = false;
  tasks.Launch([tab, action]() -> Task<void> {
    const auto input = action == CloudAction::Send ? tab->prompt->text : tab->result->id;
    auto result = co_await RequestAgent(tab->agent.Get(), tab->token->text, action, input);
    if (result.status == CloudStatus::Error) tab->failed = true;
    else tab->result = std::move(result);
    tab->busy = false;
  });
}
} // namespace

[[huxerui::composable]]
View CloudPanel(std::uint64_t id) {
  auto workspace = UseService<Workspace>();
  auto state = UseService<AgentAppState>();
  auto& entry = workspace->cloud_tabs[{state->active->value, id}];
  if (!entry) {
    entry = std::make_shared<CloudTab>();
    entry->address = TextEditingValue::FromText(state->Preference("cloud_origin"));
  }
  const auto tab = entry;
  auto tasks = UseApplicationTaskScope();
  auto local = UseTaskScope();
  const bool busy = tab->busy.Get();
  const bool connected = !tab->agent->endpoint.empty();
  const auto status = tab->result->status;
  const bool can_check = status == CloudStatus::Working || status == CloudStatus::Waiting;
  const bool poll = status == CloudStatus::Working && !busy && !tab->failed &&
      workspace->Pane(*state)->active.Get() == id;
  Lifecycle([=] {
    if (!poll) return std::function<void()>{[] {}};
    auto timer = local.Launch([=]() -> Task<void> {
      co_await Delay(std::chrono::seconds(3));
      if (tab->result->status == CloudStatus::Working && !tab->failed) Dispatch(tasks, tab, CloudAction::Poll);
    });
    return std::function<void()>{[timer] { timer.Cancel(); }};
  }, poll);
  const auto& theme = UseTheme();
  std::vector<View> items;
  if (!connected) {
    const auto origin = CheckedOrigin(tab->address->text);
    items.push_back(TextField(tab->address).Variant(TextFieldVariant::Outlined).Label(app::strings::cloud_url)
        .Placeholder("https://agent.example.com").OnChanged([tab](const TextEditingValue& value) {
          tab->address = value;
          tab->failed = false;
        }).With(Enabled{!busy}).Key("cloud-url"));
    if (origin.empty() && !tab->address->text.empty())
      items.push_back(Text(app::strings::cloud_invalid, TextRole::Label));
    items.push_back(Button(app::strings::cloud_connect).OnClick([=] {
      tab->busy = true;
      tab->failed = false;
      tasks.Launch([tab, state, origin]() -> Task<void> {
        tab->agent = co_await DiscoverAgent(tab->address->text);
        tab->failed = tab->agent->endpoint.empty();
        if (!tab->failed && state->Preference("cloud_origin") != origin) state->SetPreference("cloud_origin", origin);
        tab->busy = false;
      });
    }).With(Enabled{!busy && !origin.empty()}).Key("cloud-connect"));
  } else {
    items.push_back(Text(tab->agent->name, TextRole::Title).LineLimit(2));
    items.push_back(Text(tab->agent->endpoint, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
    if (status == CloudStatus::Idle || tab->failed || status == CloudStatus::Waiting)
      items.push_back(TextField(tab->token).Secure(true).Label(app::strings::cloud_token)
          .Variant(TextFieldVariant::Outlined).OnChanged([tab](const TextEditingValue& value) {
            tab->token = value;
          }).With(Enabled{!busy}).Key("cloud-token"));
    if (status == CloudStatus::Idle) {
      items.push_back(Text(app::strings::cloud_hint, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
      items.push_back(TextField(tab->prompt).LineLimits(TextFieldLineLimits::MultiLine(3, 8))
          .Variant(TextFieldVariant::Outlined).Label(app::strings::cloud_prompt)
          .OnChanged([tab](const TextEditingValue& value) { tab->prompt = value; }).With(Enabled{!busy}).Key("cloud-prompt"));
      items.push_back(Button(app::strings::cloud_run).OnClick([=] { Dispatch(tasks, tab, CloudAction::Send); })
          .With(Enabled{!busy && tab->prompt->text.find_first_not_of(" \t\n\r") != std::string::npos}).Key("cloud-send"));
      items.push_back(SecondaryButton(app::strings::close, [tab] {
        tab->agent = CloudAgent{};
        tab->token = TextEditingValue{};
        tab->failed = false;
      }, !busy, "cloud-disconnect"));
    } else {
      items.push_back(Text(tab->prompt->text, TextRole::Label).LineLimit(3));
      items.push_back(Text(StatusLabel(status), TextRole::Title).Key("cloud-status"));
      if (!tab->result->id.empty()) items.push_back(Text(tab->result->id, TextRole::Label));
      if (!tab->result->text.empty()) items.push_back(Text(tab->result->text).Key("cloud-output"));
      if (can_check) {
        items.push_back(SecondaryButton(app::strings::cloud_refresh, [=] {
          Dispatch(tasks, tab, CloudAction::Poll);
        }, !busy, "cloud-check"));
        items.push_back(SecondaryButton(app::strings::cloud_stop, [=] {
          Dispatch(tasks, tab, CloudAction::Cancel);
        }, !busy, "cloud-cancel"));
      } else {
        items.push_back(SecondaryButton(app::strings::cloud_reset, [tab] {
          tab->result = CloudResult{};
          tab->prompt = TextEditingValue{};
          tab->failed = false;
        }, !busy, "cloud-new"));
      }
    }
  }
  if (busy) items.push_back(ProgressCircle().With(Frame{.width = 18.0F, .height = 18.0F}));
  if (tab->failed) items.push_back(StatusBanner(BannerTone::Error, app::strings::cloud_error));
  return ScrollView(Column(std::move(items)).With(Padding(14.0F), Spacing(12.0F),
      CrossAlign(CrossAxisAlignment::Stretch))).With(Grow(), ScrollBar()).Key("cloud-panel");
}

} // namespace ariamist
