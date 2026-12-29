#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>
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

// Only the public endpoint and display name go into preferences. Drafts and
// credentials stay with their endpoint, including while another service is selected.
struct AmiConnection {
  State<TextEditingValue> token{TextEditingValue{}};
  State<TextEditingValue> draft{TextEditingValue{}};
};

struct AmiTask {
  std::string key;
  CloudAgent agent;
  std::string prompt;
  State<CloudResult> result{CloudResult{}};
  State<bool> busy{false};
  State<bool> failed{false};

  bool Active() const {
    return busy || result->status == CloudStatus::Working || result->status == CloudStatus::Waiting;
  }
};

struct CloudWorkspace {
  State<TextEditingValue> address{TextEditingValue{}};
  State<bool> connecting{false};
  State<bool> failed{false};
  State<std::string> selected{std::string{}};
  std::map<std::string, AmiConnection> connections;
  std::uint64_t next_task = 1;
  using Tasks = std::vector<std::shared_ptr<AmiTask>>;
  State<Tasks> tasks{Tasks{}};
};

namespace {
using Agents = std::map<std::string, std::string>;

Agents LoadAgents(const AgentAppState& state) {
  const auto saved = nlohmann::json::parse(state.Preference("cloud_agents"), nullptr, false);
  Agents agents;
  if (saved.is_object()) {
    for (const auto& [endpoint, name] : saved.items()) {
      if (name.is_string() && !CheckedOrigin(endpoint).empty())
        agents.emplace(endpoint, name.get<std::string>());
    }
  }
  return agents;
}

std::shared_ptr<CloudWorkspace> Ami(Workspace& workspace) {
  if (!workspace.cloud) workspace.cloud = std::make_shared<CloudWorkspace>();
  return workspace.cloud;
}

StringResource StatusLabel(CloudStatus status) {
  switch (status) {
    case CloudStatus::Completed: return app::strings::cloud_done;
    case CloudStatus::Failed:
    case CloudStatus::Error: return app::strings::cloud_failed;
    case CloudStatus::Canceled: return app::strings::cloud_stopped;
    case CloudStatus::Waiting: return app::strings::cloud_waiting;
    default: return app::strings::cloud_working;
  }
}

void Dispatch(TaskScope tasks, const std::shared_ptr<CloudWorkspace>& ami,
              const std::shared_ptr<AmiTask>& job, CloudAction action) {
  if (job->busy) return;
  job->busy = true;
  job->failed = false;
  const auto token = ami->connections.at(job->agent.endpoint).token->text;
  tasks.Launch([job, action, token]() -> Task<void> {
    const auto input = action == CloudAction::Send ? job->prompt : job->result->id;
    auto result = co_await RequestAgent(job->agent, token, action, input);
    job->failed = result.status == CloudStatus::Error;
    // Keep the remote ID on transient poll/cancel failures.
    if (!job->failed || action == CloudAction::Send) job->result = std::move(result);
    job->busy = false;
  });
}

[[huxerui::composable]]
View TaskCard(std::shared_ptr<CloudWorkspace> ami, std::shared_ptr<AmiTask> job) {
  auto tasks = UseApplicationTaskScope();
  auto local = UseTaskScope();
  const bool busy = job->busy.Get();
  const auto status = job->result->status;
  const bool poll = status == CloudStatus::Working && !busy && !job->failed;
  Lifecycle([=] {
    if (!poll) return std::function<void()>{[] {}};
    auto timer = local.Launch([=]() -> Task<void> {
      co_await Delay(std::chrono::seconds(3));
      if (job->result->status == CloudStatus::Working && !job->failed)
        Dispatch(tasks, ami, job, CloudAction::Poll);
    });
    return std::function<void()>{[timer] { timer.Cancel(); }};
  }, poll, job->key);
  const auto muted = UseTheme().colors.on_surface_variant;
  std::vector<View> items{
    Row {
      Text(job->agent.name, TextRole::Label).LineLimit(1).With(Grow(), Tooltip(job->agent.endpoint)),
      busy ? ProgressCircle().With(Frame{.width = 16.0F, .height = 16.0F}) : View{},
      Badge(StatusLabel(status), status == CloudStatus::Completed ? BadgeTone::Success :
            job->failed || status == CloudStatus::Failed ? BadgeTone::Danger : BadgeTone::Neutral),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    Text(job->prompt).LineLimit(4),
  };
  if (!job->result->id.empty()) items.push_back(Text(job->result->id, TextRole::Label).With(Foreground(muted)));
  if (!job->result->text.empty()) items.push_back(Text(job->result->text).Key("cloud-output-" + job->key));
  if (job->failed) items.push_back(StatusBanner(BannerTone::Error, app::strings::cloud_error));
  if (status == CloudStatus::Working || status == CloudStatus::Waiting) {
    items.push_back(Flow {
      SecondaryButton(app::strings::cloud_refresh, [=] {
        Dispatch(tasks, ami, job, CloudAction::Poll);
      }, !busy, "cloud-check-" + job->key),
      SecondaryButton(app::strings::cloud_stop, [=] {
        Dispatch(tasks, ami, job, CloudAction::Cancel);
      }, !busy, "cloud-cancel-" + job->key),
    }.With(Spacing(6.0F)));
  } else if (!busy) {
    items.push_back(Row {
      Spacer(),
      SecondaryButton(app::strings::cloud_dismiss, [=] {
        auto list = ami->tasks.Get();
        std::erase(list, job);
        ami->tasks = std::move(list);
      }, true, "cloud-dismiss-" + job->key),
    });
  }
  return SectionCard(std::move(items), 14.0F).Key("ami-task-" + job->key);
}
} // namespace

[[huxerui::composable]]
View CloudSettings() {
  const auto ami = Ami(*UseService<Workspace>());
  const auto state = UseService<AgentAppState>();
  const auto tasks = UseApplicationTaskScope();
  const auto muted = UseTheme().colors.on_surface_variant;
  const bool valid = !CheckedOrigin(ami->address->text).empty();
  const bool available = !ami->connecting && !state->busy;
  std::vector<View> items{
    Text(app::strings::cloud_memory, TextRole::Label).With(Foreground(muted)),
    TextField(ami->address).Variant(TextFieldVariant::Outlined).Label(app::strings::cloud_url)
        .Placeholder("https://agent.example.com").OnChanged([ami](const TextEditingValue& value) {
          ami->address = value;
          ami->failed = false;
        }).With(Enabled{!ami->connecting}).Key("cloud-url"),
  };
  if (!valid && !ami->address->text.empty())
    items.push_back(Text(app::strings::cloud_invalid, TextRole::Label));
  if (ami->failed) items.push_back(StatusBanner(BannerTone::Error, app::strings::cloud_error));
  items.push_back(Row {
    ami->connecting ? ProgressCircle().With(Frame{.width = 18.0F, .height = 18.0F}) : View{},
    Spacer(),
    Button(app::strings::cloud_connect).OnClick([=] {
      ami->connecting = true;
      ami->failed = false;
      tasks.Launch([ami, state]() -> Task<void> {
        auto agent = co_await DiscoverAgent(ami->address->text);
        ami->failed = agent.endpoint.empty() || state->busy;
        if (!ami->failed) {
          auto agents = LoadAgents(*state);
          agents[agent.endpoint] = agent.name;
          state->SetPreference("cloud_agents", nlohmann::json(agents).dump());
          ami->selected = agent.endpoint;
          ami->address = TextEditingValue{};
        }
        ami->connecting = false;
      });
    }).With(Enabled{available && valid}).Key("cloud-connect"),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
  for (const auto& [endpoint, name] : LoadAgents(*state)) {
    const auto token = ami->connections[endpoint].token;
    const bool active = std::ranges::any_of(ami->tasks.Get(), [&](const auto& job) {
      return job->agent.endpoint == endpoint && job->Active();
    });
    items.push_back(SectionCard({
      Row {
        Text(name, TextRole::Title).LineLimit(2).With(Grow()),
        ActionIcon(app::images::ic_trash, app::strings::cloud_remove, [ami, state, endpoint] {
          auto agents = LoadAgents(*state);
          agents.erase(endpoint);
          state->SetPreference("cloud_agents", nlohmann::json(agents).dump());
          ami->connections.erase(endpoint);
          if (ami->selected.Get() == endpoint) ami->selected = std::string{};
        }, false, available && !active, "cloud-remove-" + endpoint),
      }.With(CrossAlign(CrossAxisAlignment::Center)),
      Text(endpoint, TextRole::Label).With(Foreground(muted)),
      TextField(token).Secure(true).Label(app::strings::cloud_token).Variant(TextFieldVariant::Outlined)
          .OnChanged([token](const TextEditingValue& value) { token = value; }).Key("cloud-token-" + endpoint),
      active ? Text(app::strings::cloud_in_use, TextRole::Label).With(Foreground(muted)) : View{},
    }, 14.0F).Key("cloud-agent-" + endpoint));
  }
  return Column(std::move(items)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View CloudPage() {
  const auto workspace = UseService<Workspace>();
  const auto ami = Ami(*workspace);
  const auto agents = LoadAgents(*UseService<AgentAppState>());
  const auto tasks = UseApplicationTaskScope();
  const auto muted = UseTheme().colors.on_surface_variant;
  const auto manage = [workspace] {
    workspace->settings_section = kCloud;
    workspace->show_settings = true;
  };
  std::vector<View> items;
  if (agents.empty()) {
    items.push_back(Text(app::strings::cloud_empty));
  } else {
    auto current = agents.find(ami->selected.Get());
    if (current == agents.end()) current = agents.begin();
    const CloudAgent agent{current->second, current->first};
    std::vector<View> choices;
    for (const auto& [endpoint, name] : agents) {
      choices.push_back(CompactPillButton(name, [ami, endpoint] { ami->selected = endpoint; },
          app::images::ic_agents, endpoint == agent.endpoint, true, "cloud-select-" + endpoint));
    }
    items.push_back(Flow(std::move(choices)).With(Spacing(6.0F)));
    items.push_back(Text(agent.endpoint, TextRole::Label).With(Foreground(muted)));
    const auto draft = ami->connections[agent.endpoint].draft;
    items.push_back(TextField(draft).LineLimits(TextFieldLineLimits::MultiLine(3, 8))
        .Variant(TextFieldVariant::Outlined).Label(app::strings::cloud_prompt)
        .OnChanged([draft](const TextEditingValue& value) { draft = value; }).Key("cloud-prompt"));
    items.push_back(Text(app::strings::cloud_hint, TextRole::Label).With(Foreground(muted)));
    items.push_back(Row {
      Spacer(),
      Button(app::strings::cloud_run).OnClick([=] {
        if (draft->text.find_first_not_of(" \t\n\r") == std::string::npos) return;
        auto job = std::make_shared<AmiTask>();
        job->agent = agent;
        job->key = std::to_string(ami->next_task++);
        job->prompt = draft->text;
        draft = TextEditingValue{};
        auto list = ami->tasks.Get();
        list.insert(list.begin(), job);
        ami->tasks = std::move(list);
        Dispatch(tasks, ami, job, CloudAction::Send);
      }).With(Enabled{draft->text.find_first_not_of(" \t\n\r") != std::string::npos}).Key("cloud-send"),
    });
  }
  if (!ami->tasks->empty()) items.push_back(SectionTitle(app::strings::cloud_tasks));
  for (const auto& job : ami->tasks.Get()) items.push_back(TaskCard(ami, job));
  return Column {
    Row {
      ActionIcon(app::images::ic_arrow_left, app::strings::back_to_chats,
                 [workspace] { workspace->ReturnToChat(); }, false, true, "ami-back"),
      Text(app::strings::cloud_agent, TextRole::Title).With(Grow()),
      CompactPillButton(app::strings::cloud_manage, manage, app::images::ic_settings, false, true, "ami-manage"),
    }.With(Frame{.height = kHeaderHeight}, Padding(EdgeInsets::Symmetric(12.0F, 0.0F)),
           Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    ScrollView {
      Row {
        Column(std::move(items)).With(Frame{.max_width = 720.0F}, Grow(), Padding(20.0F),
                                      Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch)),
      }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Start)),
    }.With(Grow(), ScrollBar()),
  }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key("ami-page");
}

} // namespace ariamist
