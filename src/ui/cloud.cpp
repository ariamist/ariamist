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
struct AmiTurn {
  std::string prompt;
  State<CloudResult> result{CloudResult{}};
};

struct AmiChat {
  using Turns = std::vector<std::shared_ptr<AmiTurn>>;
  State<Turns> turns{Turns{}};
  State<TextEditingValue> draft{TextEditingValue{}};
  State<bool> busy{false};
  State<bool> failed{false};

  // A failed send must not discard the context or the pending request for input.
  std::shared_ptr<AmiTurn> Latest() const {
    for (auto it = turns->rbegin(); it != turns->rend(); ++it)
      if ((*it)->result->status != CloudStatus::Error) return *it;
    return {};
  }

  CloudStatus Status() const {
    const auto last = Latest();
    return last ? last->result->status : CloudStatus::Idle;
  }

  bool Active() const {
    const auto status = Status();
    return busy || status == CloudStatus::Working || status == CloudStatus::Waiting ||
           status == CloudStatus::AuthRequired;
  }

  bool CanSend() const {
    return !busy && (!Active() || Status() == CloudStatus::Waiting) &&
           draft->text.find_first_not_of(" \t\n\r") != std::string::npos;
  }
};

struct AmiConnection {
  using Chats = std::vector<std::shared_ptr<AmiChat>>;
  State<TextEditingValue> token{TextEditingValue{}};
  State<Chats> chats{Chats{std::make_shared<AmiChat>()}};
  State<std::size_t> selected{0};
};

struct CloudWorkspace {
  State<TextEditingValue> address{TextEditingValue{}};
  State<bool> connecting{false};
  State<bool> failed{false};
  State<std::string> selected{std::string{}};
  std::map<std::string, AmiConnection> connections;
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
    case CloudStatus::AuthRequired: return app::strings::cloud_auth;
    case CloudStatus::Waiting: return app::strings::cloud_waiting;
    default: return app::strings::cloud_working;
  }
}

void Dispatch(TaskScope tasks, CloudAgent agent, const AmiConnection& connection,
              const std::shared_ptr<AmiChat>& chat, CloudAction action) {
  if (chat->busy) return;
  auto turn = chat->Latest();
  const bool send = action == CloudAction::Send;
  if (send ? !chat->CanSend() : !turn || !chat->Active()) return;
  const auto context = turn ? turn->result->context_id : std::string{};
  const auto task_id = send && chat->Status() == CloudStatus::Waiting ? turn->result->id : std::string{};
  chat->busy = true;
  chat->failed = false;
  if (send) {
    turn = std::make_shared<AmiTurn>();
    turn->prompt = chat->draft->text;
    chat->draft = TextEditingValue{};
    auto turns = chat->turns.Get();
    turns.push_back(turn);
    chat->turns = std::move(turns);
  }
  const auto token = connection.token->text;
  tasks.Launch([=]() -> Task<void> {
    const auto input = send ? turn->prompt : turn->result->id;
    auto result = co_await RequestAgent(agent, token, action, input, context, task_id);
    // Keep the remote ID on transient poll/cancel failures.
    if (result.status == CloudStatus::Error && !send) chat->failed = true;
    else turn->result = std::move(result);
    chat->busy = false;
  });
}

View UserMessage(const std::string& text, Color background) {
  return Row {
    Text(text).With(Frame{.max_width = 600.0F}, Padding(EdgeInsets::Symmetric(14.0F, 10.0F)),
                    Background(background), CornerRadius(18.0F)),
  }.With(MainAlign(MainAxisAlignment::End), Padding(EdgeInsets{.left = 32.0F}));
}

[[huxerui::composable]]
View AmiConversation(CloudAgent agent, AmiConnection connection, std::shared_ptr<AmiChat> chat) {
  const auto tasks = UseApplicationTaskScope();
  const auto local = UseTaskScope();
  const auto scroll = UseScrollController();
  const auto focus = UseViewHandle();
  const auto& colors = UseTheme().colors;
  const auto status = chat->Status();
  const bool busy = chat->busy.Get();
  const bool poll = status == CloudStatus::Working && !busy && !chat->failed;
  Lifecycle([focus] { focus.RequestFocus(true); }, chat);
  Lifecycle([=] {
    if (!poll) return std::function<void()>{[] {}};
    auto timer = local.Launch([=]() -> Task<void> {
      co_await Delay(std::chrono::seconds(3));
      if (chat->Status() == CloudStatus::Working && !chat->failed)
        Dispatch(tasks, agent, connection, chat, CloudAction::Poll);
    });
    return std::function<void()>{[timer] { timer.Cancel(); }};
  }, poll, chat);
  const auto& turns = chat->turns.Get();
  const auto latest = chat->Latest();
  Lifecycle([=] {
    auto move = local.Launch([scroll]() -> Task<void> {
      co_await Delay(std::chrono::milliseconds(40));
      if (scroll.IsConnected()) scroll.ScrollTo(scroll.MaxOffset());
    });
    return [move] { move.Cancel(); };
  }, chat, turns.size(), status, latest ? latest->result->text.size() : 0, chat->failed.Get());

  std::vector<View> messages;
  for (const auto& turn : turns) {
    messages.push_back(UserMessage(turn->prompt, colors.surface_container_high));
    const auto& result = turn->result.Get();
    if (result.status == CloudStatus::Error) {
      messages.push_back(StatusBanner(BannerTone::Error, app::strings::cloud_error));
      continue;
    }
    if (!result.text.empty()) messages.push_back(Text(result.text));
    if (result.status == CloudStatus::Failed || result.status == CloudStatus::Canceled ||
        (result.status == CloudStatus::Completed && result.text.empty())) {
      messages.push_back(Text(StatusLabel(result.status), TextRole::Label).With(Foreground(colors.on_surface_variant)));
    }
  }
  if (chat->failed) messages.push_back(StatusBanner(BannerTone::Error, app::strings::cloud_error));
  if (chat->Active()) {
    messages.push_back(Flow {
      status == CloudStatus::Idle || status == CloudStatus::Working
          ? ProgressCircle().With(Frame{.width = 16.0F, .height = 16.0F}) : View{},
      Text(StatusLabel(status), TextRole::Label).With(Foreground(colors.on_surface_variant)),
      status == CloudStatus::Idle ? View{} : SecondaryButton(app::strings::cloud_refresh, [=] {
        Dispatch(tasks, agent, connection, chat, CloudAction::Poll);
      }, !busy, "cloud-check"),
      status == CloudStatus::Idle ? View{} : SecondaryButton(app::strings::cloud_stop, [=] {
        Dispatch(tasks, agent, connection, chat, CloudAction::Cancel);
      }, !busy, "cloud-cancel"),
    }.With(Spacing(8.0F)));
  }
  const auto send = [=] {
    Dispatch(tasks, agent, connection, chat, CloudAction::Send);
    focus.RequestFocus(true);
  };
  const auto draft = chat->draft;
  auto style = UseEnvironment<TextFieldStyle>();
  style.label_placement = TextFieldLabelPlacement::Hidden;
  style.standard.border = Color::Transparent();
  style.standard.hovered_border = Color::Transparent();
  style.standard.focused_border = Color::Transparent();
  style.padding = EdgeInsets::Symmetric(4.0F, 2.0F);
  auto editor = TextField(draft).LineLimits(TextFieldLineLimits::MultiLine(2, 5))
      .Variant(TextFieldVariant::Standard).Placeholder(app::strings::cloud_prompt)
      .OnChanged([draft](const TextEditingValue& value) { draft = value; })
      .On<ViewEvents::KeyIntercept>([=](const KeyEvent& event) {
        if (event.type != KeyEventType::Down || (event.key != Key::Enter && event.key != Key::NumpadEnter) ||
            event.modifiers.control || event.modifiers.alt || event.modifiers.meta) return false;
        if (draft->composition) return true;
        if (event.modifiers.shift) return false;
        if (!event.repeat) send();
        return true;
      }).OnSubmitted(send).With(focus).Key("cloud-prompt");
  return Row {
    Column {
      turns.empty() ? View(Column {
        Text(app::strings::cloud_welcome, TextRole::Title),
        Text(app::strings::cloud_hint, TextRole::Label).With(Foreground(colors.on_surface_variant)),
      }.With(Grow(), Spacing(10.0F), MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center)))
      : ScrollView(SelectionArea(Column(std::move(messages)).With(
            Padding(18.0F), Spacing(18.0F), CrossAlign(CrossAxisAlignment::Stretch))))
          .Controller(scroll).With(Grow(), ScrollBar()).Key("ami-messages"),
      Column {
        ProvideEnvironment(std::move(style), std::move(editor)),
        Row {
          Icon(app::images::ic_agents, 16.0F, colors.on_surface_variant),
          Text(agent.name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
              .With(Foreground(colors.on_surface_variant), Tooltip(agent.endpoint)),
          Text(agent.endpoint, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
              .With(Grow(), Foreground(colors.on_surface_variant), Tooltip(agent.endpoint)),
          Button(app::strings::cloud_run).OnClick(send).With(Enabled{chat->CanSend()}).Key("cloud-send"),
        }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
      }.With(Padding(12.0F), Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch),
             Background(colors.surface_container_low), Border{colors.outline, 1.0F}, CornerRadius(20.0F)),
    }.With(Frame{.max_width = kChatContentWidth}, Grow(), Padding(EdgeInsets{.right = 16.0F, .bottom = 16.0F, .left = 16.0F}),
           CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(Grow(), MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Stretch));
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
    const auto& connection = ami->connections[endpoint];
    const auto token = connection.token;
    const bool active = std::ranges::any_of(connection.chats.Get(), [](const auto& chat) {
      return chat->Active();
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
  const auto new_title = UseString(app::strings::cloud_reset);
  const auto muted = UseTheme().colors.on_surface_variant;
  const auto manage = [workspace] {
    workspace->settings_section = kCloud;
    workspace->show_settings = true;
  };
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  std::vector<View> header{
    ActionIcon(app::images::ic_arrow_left, app::strings::back_to_chats,
               [workspace] { workspace->ReturnToChat(); }, false, true, "ami-back"),
    Text(app::strings::cloud_agent, TextRole::Title).With(Grow()),
  };
  std::vector<View> choices;
  View body;
  if (agents.empty()) {
    body = Column {
      Icon(app::images::ic_agents, 36.0F, muted),
      Text(app::strings::cloud_empty),
      Button(app::strings::cloud_start).OnClick(manage).Key("ami-connect"),
    }.With(Grow(), Padding(16.0F), Spacing(16.0F), MainAlign(MainAxisAlignment::Center),
           CrossAlign(CrossAxisAlignment::Center));
  } else {
    auto current = agents.find(ami->selected.Get());
    if (current == agents.end()) current = agents.begin();
    const CloudAgent agent{current->second, current->first};
    const auto connection = ami->connections[agent.endpoint];
    const auto chats = connection.chats;
    const auto selected = connection.selected;
    const auto chat = chats->at(selected.Get());
    if (agents.size() > 1) {
      for (const auto& [endpoint, name] : agents)
        choices.push_back(CompactPillButton(name, [ami, endpoint] { ami->selected = endpoint; },
            app::images::ic_agents, endpoint == agent.endpoint, true, "cloud-select-" + endpoint).With(Tooltip(endpoint)));
    }
    header.push_back(ActionIcon(app::images::ic_plus, app::strings::cloud_reset, [=] {
      auto list = chats.Get();
      list.push_back(std::make_shared<AmiChat>());
      chats = std::move(list);
      selected = chats->size() - 1;
    }, false, !chat->turns->empty() || !chat->draft->text.empty(), "ami-new"));
    header.push_back(ActionIcon(app::images::ic_history, app::strings::cloud_history, [=] {
      std::vector<CheckPopupEntry> entries;
      for (auto i = chats->size(); i-- > 0;) {
        const auto& item = chats->at(i);
        const auto title = item->turns->empty() ? item->draft->text : item->turns->front()->prompt;
        entries.push_back({.icon = app::images::ic_chat, .label = title.empty() ? new_title : title,
                           .checked = i == selected.Get(), .on_click = [selected, i] { selected = i; },
                           .key = "ami-history-" + std::to_string(i)});
      }
      ShowCheckPopup(popup, anchor, std::move(entries));
    }, false, chats->size() > 1, "ami-history").With(anchor));
    body = AmiConversation(agent, connection, chat);
  }
  header.push_back(ActionIcon(app::images::ic_settings, app::strings::cloud_manage, manage, false, true, "ami-manage"));
  return Column {
    Row(std::move(header)).With(Frame{.height = kHeaderHeight}, Padding(EdgeInsets::Symmetric(12.0F, 0.0F)),
                                Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    choices.empty() ? View{} : Flow(std::move(choices)).With(Padding(10.0F), Spacing(6.0F)),
    std::move(body),
  }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key("ami-page");
}

} // namespace ariamist
