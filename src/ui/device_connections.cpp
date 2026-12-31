#include <app_resources.h>
#include "ui/design.h"
#include "ui/device_connections.h"
#include "ui/pairing_qr.h"
#include "ui/workspace.h"

#if !defined(__EMSCRIPTEN__)
#include <huxerui/local_network.h>
#include <nlohmann/json.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <optional>
#include <string_view>
#endif

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

#if !defined(__EMSCRIPTEN__)
namespace net = huxerui::localnetwork;
namespace kit = huxerui::agentkit;
using namespace std::chrono_literals;

struct DeviceShare {
  bool multiple = false;
  State<bool> switching{false};
  TaskHandle worker;
  std::shared_ptr<net::Connection> peer;
  std::shared_ptr<kit::Conversation> chat;
  void Stop() {
    peer->Close();
    worker.Cancel();
  }
};

namespace {

constexpr std::string_view purpose = "ariamist.chat.v1";
constexpr std::size_t prompt_limit = 8192;
constexpr std::size_t history_limit = 32768;
enum class Stage { Idle, Connecting, Waiting, Confirm, Connected, Failed, Expired };

using Packet = std::vector<std::string>;
struct RemoteChat {
  std::string id;
  std::string title;
  bool operator==(const RemoteChat&) const = default;
};

struct Pairing {
  State<bool> multiple{false};
  State<std::vector<RemoteChat>> chats{std::vector<RemoteChat>{}};
  State<Stage> stage{Stage::Idle};
  State<std::string> invitation{""};
  InvitationQr qr;
  State<std::string> fingerprint{""};
  State<std::optional<bool>> answer{std::nullopt};
  State<std::string> history{""};
  State<bool> busy{false};
  State<bool> unsent{false};
  State<TextEditingValue> draft{TextEditingValue{}};
  Packet outgoing;
  TaskHandle worker;
  TaskHandle expiry;

  void Queue(Packet request) {
    if (busy) return;
    outgoing = std::move(request);
    unsent = false;
    busy = true;
  }

  void Finish(Stage value) {
    chats = std::vector<RemoteChat>{};
    multiple = false;
    expiry.Cancel();
    invitation = std::string{};
    qr.reset();
    stage = value;
    history = std::string{};
    fingerprint = std::string{};
    answer = std::nullopt;
    outgoing.clear();
    draft = TextEditingValue{};
    busy = false;
    unsent = false;
  }
};

bool PrivateAddress(std::string_view host) {
  std::array<unsigned, 4> parts{};
  for (int i = 0; i < 4; ++i) {
    const auto dot = host.find('.');
    if ((dot == host.npos) != (i == 3)) return false;
    auto octet = host.substr(0, dot);
    if (octet.empty() || octet.size() > 3 || (octet.size() > 1 && octet.front() == '0')) return false;
    auto end = octet.data() + octet.size();
    auto parsed = std::from_chars(octet.data(), end, parts[i]);
    if (parsed.ec != std::errc{} || parsed.ptr != end || parts[i] > 255) return false;
    if (i != 3) host.remove_prefix(dot + 1);
  }
  return parts[0] == 10 || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) ||
         (parts[0] == 192 && parts[1] == 168) ||
         parts == std::array<unsigned, 4>{127, 0, 0, 1};
}

struct Invite {
  net::Endpoint endpoint;
  net::PairingCode code;
};

std::optional<Invite> ParseInvitation(std::string_view text) {
  const auto colon = text.find(':');
  auto slash = text.find('/');
  if (text.size() > 512 || colon == text.npos || slash == text.npos || slash <= colon + 1 ||
      !PrivateAddress(text.substr(0, colon))) return {};
  std::uint16_t port = 0;
  const auto end = text.data() + slash;
  auto parsed = std::from_chars(text.data() + colon + 1, end, port);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !port) return {};
  auto code = net::PairingCode::Parse(text.substr(slash + 1));
  if (!code || code->Purpose() != purpose) return {};
  return Invite{{std::string(text.substr(0, colon)), port}, *code};
}

// Length-prefixed, flat arrays of UTF-8 strings. Empty packets poll or acknowledge no change.
// A response holds status, visible transcript and optional (id, title) pairs, current chat first.
Task<bool> WritePacket(net::Connection& peer, const Packet& packet) {
  auto data = nlohmann::json(packet).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  Bytes frame(4 + data.size());
  for (int i = 0; i < 4; ++i) frame[i] = std::byte((data.size() >> (8 * (3 - i))) & 255);
  std::memcpy(frame.data() + 4, data.data(), data.size());
  auto result = co_await peer.Output().WriteAsync(std::move(frame));
  co_return result.Succeeded();
}

Task<std::optional<Packet>> ReadPacket(net::Connection& peer, std::size_t limit) {
  std::string buffer;
  std::size_t length = 4;
  for (int part = 0; part < 2; ++part) {
    buffer.clear();
    while (buffer.size() < length) {
      auto chunk = co_await peer.Input().ReadAsync(length - buffer.size());
      if (!chunk.Succeeded() || chunk->empty()) co_return std::nullopt;
      buffer.append(reinterpret_cast<const char*>(chunk->data()), chunk->size());
    }
    if (part == 0) {
      length = 0;
      for (unsigned char ch : buffer) length = length * 256 + ch;
      if (length < 2 || length > 6 * limit + 512) co_return std::nullopt;
    }
  }
  struct InvalidPacket {};
  Packet result;
  try {
    auto parsed = nlohmann::json::parse(buffer, [](int depth, auto, const auto&) {
      if (depth > 1) throw InvalidPacket{};
      return true;
    }, false);
    if (!parsed.is_array() || parsed.size() > 102) co_return std::nullopt;
    for (auto& part : parsed) {
      if (!part.is_string()) co_return std::nullopt;
      auto& value = part.get_ref<std::string&>();
      if (value.size() > limit || value.contains('\0')) co_return std::nullopt;
      limit -= value.size();
      result.push_back(std::move(value));
    }
  } catch (const InvalidPacket&) {
    co_return std::nullopt;
  }
  co_return result;
}

std::string Transcript(const kit::SessionSnapshot& snapshot) {
  std::string result;
  int remaining = 16;
  for (auto it = snapshot.messages.rbegin(); it != snapshot.messages.rend() && remaining > 0; ++it) {
    if (it->author != kit::MessageAuthor::User && it->author != kit::MessageAuthor::Agent) continue;
    std::string line;
    for (const auto& block : it->blocks) {
      if (const auto* text = std::get_if<kit::TextBlock>(&block.body)) {
        if (line.size() >= history_limit) break;
        line.append(text->text, 0, history_limit - line.size());
      }
    }
    if (line.empty()) continue;
    line.insert(0, it->author == kit::MessageAuthor::Agent ? "Ariamist\n" : "› ");
    if (!result.empty() && result.size() + line.size() + 2 > history_limit) break;
    if (line.size() > history_limit) {
      auto end = history_limit - 3;
      while (end && (line[end] & 0xc0) == 0x80) --end;
      line.resize(end);
      line += "…";
    }
    if (!result.empty()) line += "\n\n";
    result.insert(0, line);
    --remaining;
  }
  std::replace(result.begin(), result.end(), '\0', ' ');
  return result;
}

bool CanShare(const AgentAppState& state, const std::shared_ptr<kit::Conversation>& chat) {
#if ARIAMIST_DESKTOP
  if (state.computer.Get()) return false;
#endif
  return chat && state.phase.Get() == Phase::Ready && chat == state.conversation.Get() &&
         state.ApprovalMode() == SessionApproval::Ask;
}

bool Idle(const kit::SessionSnapshot& snapshot) {
  return !snapshot.summary.active_run && !snapshot.summary.queued_inputs && !snapshot.summary.pending_interactions;
}

Task<void> Serve(std::shared_ptr<DeviceShare> share, std::shared_ptr<AgentAppState> state,
                 State<std::shared_ptr<DeviceShare>> active) {
  auto valid = [&] { return active.Get() == share && CanShare(*state, share->chat); };
  Packet previous;
  std::vector<std::string> offered;
  while (valid()) {
    auto request = co_await ReadPacket(*share->peer, prompt_limit + 8);
    if (!request || !valid()) break;
    auto snapshot = share->chat->Snapshot();
    if (!snapshot) break;
    bool rejected = false;
    if (!request->empty()) {
      rejected = true;
      const auto& action = request->front();
      if (!state->busy && Idle(*snapshot)) {
        if (action == "send" && request->size() == 2 && !request->back().empty() &&
            request->back().size() <= prompt_limit && !state->MissingKey() && !state->MissingSelection()) {
          kit::SendInput input{.text = request->back()};
          auto receipt = co_await share->chat->SendAsync(kit::NewCommandId(), std::move(input), state->next.Get());
          rejected = !receipt.Succeeded() || !std::holds_alternative<kit::RunAccepted>(receipt->outcome);
        } else if (share->multiple) {
          const bool create = action == "new" && request->size() == 1;
          const bool open = action == "open" && request->size() == 2 &&
              std::ranges::find(offered, request->back()) != offered.end() &&
              std::ranges::any_of(state->sessions.Get(), [&](const auto& row) {
                return row.id.value == request->back() && row.lifecycle == kit::SessionLifecycle::Open;
              });
          if (create || open) {
            share->switching = true;
            if (create) state->NewChat();
            else state->Open({request->back()});
            while (state->busy && state->phase.Get() == Phase::Ready) co_await Delay(30ms);
            share->switching = false;
            auto next = state->conversation.Get();
            if (next && next != share->chat && !state->error->has_value() &&
                (create || state->active->value == request->back())) {
              share->chat = std::move(next);
              rejected = false;
            }
          }
        }
        if (!valid()) break;
        snapshot = share->chat->Snapshot();
        if (!snapshot) break;
      }
    }
    Packet response{rejected ? "rejected" : Idle(*snapshot) ? "ready" : "busy", Transcript(*snapshot)};
    offered.clear();
    if (share->multiple) {
      auto add = [&](const kit::SessionSummary& row) {
        offered.push_back(row.id.value);
        response.push_back(row.id.value);
        response.push_back(row.title_source == kit::SessionTitleSource::Placeholder ? "" : row.title.substr(0, 240));
      };
      add(snapshot->summary);
      for (const auto& row : state->sessions.Get()) {
        if (offered.size() >= 50) break;
        if (row.id != snapshot->summary.id && row.lifecycle == kit::SessionLifecycle::Open) add(row);
      }
    }
    if (request->empty() && response == previous) {
      if (!co_await WritePacket(*share->peer, {})) break;
    } else {
      if (!co_await WritePacket(*share->peer, response)) break;
      previous = std::move(response);
    }
    co_await Delay(100ms);
  }
  share->peer->Close();
  if (active.Get() == share) active = nullptr;
}

Task<bool> Approve(std::shared_ptr<Pairing> pair, net::PeerId peer, std::chrono::steady_clock::time_point until) {
  pair->fingerprint = peer.ToString().substr(0, 16);
  pair->stage = Stage::Confirm;
  while (!pair->answer->has_value() && std::chrono::steady_clock::now() < until) co_await Delay(80ms);
  co_return pair->answer->value_or(false);
}

Task<void> Host(std::shared_ptr<Pairing> pair, std::string host, std::shared_ptr<AgentAppState> state,
                State<std::shared_ptr<DeviceShare>> active, TaskScope tasks) {
  const auto chat = state->conversation.Get();
  auto identity = co_await net::DeviceIdentity::GenerateAsync();
  if (!identity.Succeeded() || !CanShare(*state, chat)) co_return;
  net::PairingPolicy policy;
  policy.purpose = purpose;
  policy.approve = [pair](auto peer, auto until) { return Approve(pair, peer, until); };
  net::ListenOptions options;
  options.endpoint = {host, 0};
  options.pairing.emplace(net::PairedListenOptions{std::move(identity).Value(), std::move(policy)});
  auto opened = co_await net::ListenAsync(std::move(options));
  if (!opened.Succeeded()) co_return;
  auto listener = std::move(opened).Value();
  auto invite = listener.CreateInvite();
  if (!invite.Succeeded()) co_return;
  pair->invitation = host + ":" + std::to_string(listener.LocalEndpoint().port) + "/" + invite->Code();
  pair->qr = co_await RunWorker(EncodeInvitation, pair->invitation.Get());
  pair->stage = Stage::Waiting;
  pair->expiry = tasks.Launch([pair]() -> Task<void> {
    co_await Delay(5min);
    pair->worker.Cancel();
    pair->Finish(Stage::Expired);
  });
  auto accepted = co_await listener.AcceptAsync();
  listener.Close();
  if (!accepted.Succeeded() || !CanShare(*state, chat) || !PrivateAddress(accepted->Path().remote.host)) co_return;
  auto share = std::make_shared<DeviceShare>();
  share->multiple = pair->multiple.Get();
  share->chat = chat;
  share->peer = std::make_shared<net::Connection>(std::move(accepted).Value());
  active = share;
  share->worker = UseApplicationTaskScope().Launch([share, state, active] { return Serve(share, state, active); });
  pair->Finish(Stage::Idle);
}

Task<void> Join(std::shared_ptr<Pairing> pair, Invite invite) {
  auto identity = co_await net::DeviceIdentity::GenerateAsync();
  if (!identity.Succeeded()) co_return;
  pair->fingerprint = identity->Id().ToString().substr(0, 16);
  net::Target target = invite.endpoint;
  auto connected = co_await net::ConnectAsync(std::move(target), std::move(identity).Value(), invite.code, {},
                                               std::string(purpose));
  if (!connected.Succeeded()) co_return;
  pair->stage = Stage::Connected;
  while (true) {
    const auto request = std::exchange(pair->outgoing, {});
    if (!co_await WritePacket(connected.Value(), request)) co_return;
    auto response = co_await ReadPacket(connected.Value(), history_limit * 2);
    if (!response) co_return;
    if (!response->empty()) {
      if (response->size() < 2 || response->size() % 2) co_return;
      const auto& status = response->front();
      if (status != "ready" && status != "busy" && status != "rejected") co_return;
      pair->history = (*response)[1];
      std::vector<RemoteChat> rows;
      for (std::size_t i = 2; i < response->size(); i += 2) rows.push_back({(*response)[i], (*response)[i + 1]});
      pair->chats = std::move(rows);
      pair->busy = status == "busy" || !pair->outgoing.empty();
      if (!request.empty()) {
        pair->unsent = status == "rejected";
        if (!pair->unsent) pair->draft = TextEditingValue{};
      }
    }
    co_await Delay(650ms);
  }
}

[[huxerui::composable]]
View RemoteSessionPicker(std::shared_ptr<Pairing> pair) {
  const auto& rows = pair->chats.Get();
  if (rows.empty()) return {};
  const bool enabled = !pair->busy && pair->draft->text.empty();
  const auto placeholder = UseString(app::strings::new_conversation);
  return Row {
    Select(rows, 0, [placeholder](const RemoteChat& row) {
      return Text(row.title.empty() ? placeholder : row.title).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
          .Key("device-session/" + row.id);
    }).OnChanged([pair, rows](std::size_t i) {
      if (i && !pair->busy) pair->Queue({"open", rows.at(i).id});
    }).With(Grow(), Enabled{enabled}).Key("device-sessions"),
    ActionIcon(app::images::ic_plus, app::strings::new_chat, [pair] {
      pair->Queue({"new"});
    }, false, enabled, "device-new"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View PeerChat(std::shared_ptr<Pairing> pair) {
  const auto& theme = UseTheme();
  auto scroll = UseScrollController();
  const auto& history = pair->history.Get();
  auto tasks = UseTaskScope();
  Lifecycle([scroll, tasks] {
    auto move = tasks.Launch([scroll]() -> Task<void> {
      co_await Delay(40ms);
      if (scroll.IsConnected()) scroll.ScrollTo(scroll.MaxOffset());
    });
    return [move] { move.Cancel(); };
  }, history);
  auto send = [pair] {
    if (pair->busy || pair->draft->text.empty() || pair->draft->text.size() > prompt_limit) return;
    pair->Queue({"send", pair->draft->text});
  };
  return Column {
    RemoteSessionPicker(pair),
    ScrollView(SelectionArea(Text(history.empty() ? UseString(app::strings::device_empty) : history).Key("device-transcript")))
        .Controller(scroll).With(Frame{.height = std::clamp(UseWindow().ClientSize().height * 0.32F, 128.0F, 340.0F)},
                                 ScrollBar()).Key("device-history"),
    pair->busy ? View(Text(app::strings::device_pending, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant))) : View{},
    pair->unsent ? StatusBanner(BannerTone::Warning, app::strings::device_unsent) : View{},
    TextField(pair->draft).Placeholder(app::strings::device_draft).Variant(TextFieldVariant::Outlined)
        .OnChanged([pair](const TextEditingValue& value) { pair->draft = value; })
        .OnSubmitted(send).With(Enabled{!pair->busy}).Key("device-draft"),
    Button(app::strings::device_send).OnClick(send)
        .With(Enabled{!pair->busy && !pair->draft->text.empty() && pair->draft->text.size() <= prompt_limit})
        .Key("device-send"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View PairDevice(bool host) {
  auto pair = UseState(std::make_shared<Pairing>()).Get();
  auto state = UseService<AgentAppState>();
  auto active = UseService<Workspace>()->sharing;
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  auto value = UseState(TextEditingValue{});
  enum class InputError { None, Manual, Scan };
  auto invalid = UseState(InputError::None);
  auto copied = UseState(false);
#if !ARIAMIST_DESKTOP
  auto scanning = UseState(false);
#endif
  const Stage stage = pair->stage;
#if ARIAMIST_DESKTOP
  constexpr bool can_host = true;
  auto addresses = UseState(std::vector<std::string>{});
  Lifecycle([host, tasks, addresses, value] {
    if (!host) return;
    tasks.Launch([addresses, value]() -> Task<void> {
      auto found = co_await RunWorker(LocalAddresses);
      std::erase_if(found, [](const auto& ip) { return !PrivateAddress(ip); });
      std::ranges::sort(found);
      found.erase(std::unique(found.begin(), found.end()), found.end());
      if (found.size() == 1 && value->text.empty()) value = TextEditingValue::FromText(found.front());
      addresses = std::move(found);
    });
  }, host);
#else
  constexpr bool can_host = false;
#endif
  const bool idle = stage == Stage::Idle || stage == Stage::Failed || stage == Stage::Expired;
  std::vector<View> fields{
    Row {
      Icon(host ? app::images::ic_lock : app::images::ic_exchange, 17.0F, theme.colors.primary),
      Text(host ? app::strings::device_host : app::strings::device_guest, TextRole::Body).With(Grow()),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    Text(host ? app::strings::device_host_hint : app::strings::device_guest_hint, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)),
  };
  if (host && state->conversation.Get()) {
    if (auto snapshot = state->conversation.Get()->Snapshot()) {
      const auto& summary = snapshot->summary;
      const auto title = summary.title_source == kit::SessionTitleSource::Placeholder
          ? UseString(app::strings::new_conversation) : summary.title;
      fields.push_back(Row {
        Icon(app::images::ic_chat, 14.0F, theme.colors.on_surface_variant),
        Text(title, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow(), Tooltip(title)),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    }
  }
  if (host && active.Get()) {
    fields.push_back(DeviceShareBanner());
  } else if (host && (!can_host || !state->conversation.Get() ||
                       state->ApprovalMode() != SessionApproval::Ask)) {
    fields.push_back(StatusBanner(BannerTone::Info, !can_host ? app::strings::device_unavailable :
        !state->conversation.Get() ? app::strings::device_no_chat : app::strings::device_access));
  } else if (idle) {
    if (host) {
      fields.push_back(SettingRow(app::strings::device_multiple, Switch(pair->multiple.Get())
          .OnChanged([pair](bool on) { pair->multiple = on; }).Key("device-multiple")));
    }
    fields.push_back(TextField(value).Label(host ? app::strings::device_address : app::strings::device_code)
        .Variant(TextFieldVariant::Outlined).Secure(!host).OnChanged([value, invalid](const TextEditingValue& next) {
          value = next;
          invalid = InputError::None;
        }).Key(host ? "device-address" : "device-code"));
#if ARIAMIST_DESKTOP
    if (host && addresses->size() > 1) {
      fields.push_back(Flow {
        ForEach(addresses.Get(), [value, invalid](const std::string& ip) {
          return Chip(ip, value->text == ip).OnChanged([ip, value, invalid](bool) {
            value = TextEditingValue::FromText(ip);
            invalid = InputError::None;
          }).Key("device-ip/" + ip);
        }),
      }.With(Spacing(6.0F)));
    }
#endif
    if (invalid.Get() != InputError::None || stage != Stage::Idle) {
      auto message = invalid.Get() == InputError::Scan ? app::strings::device_scan_invalid :
                     invalid.Get() == InputError::Manual ? app::strings::device_invalid :
                     stage == Stage::Expired ? app::strings::device_expired : app::strings::device_failed;
      fields.push_back(StatusBanner(BannerTone::Warning, message, host ? "device-host-error" : "device-guest-error"));
    }
    auto start = [=](std::string input, InputError source) {
      auto invite = host ? std::optional<Invite>{} : ParseInvitation(input);
      if (host ? !PrivateAddress(input) : !invite) {
        invalid = source;
        return;
      }
      invalid = InputError::None;
      if (!host) value = TextEditingValue{};
      copied = false;
      pair->stage = Stage::Connecting;
      pair->worker = tasks.Launch([=]() -> Task<void> {
        if (host) {
          co_await Host(pair, input, state, active, tasks);
          if (pair->stage.Get() == Stage::Idle) co_return;
        } else {
          co_await Join(pair, *invite);
        }
        pair->Finish(Stage::Failed);
      });
    };
#if !ARIAMIST_DESKTOP
    if (!host && scanning) {
      return InvitationScanner([=](std::string input) {
        scanning = false;
        start(std::move(input), InputError::Scan);
      }, [scanning] { scanning = false; }).Key("device-scanner");
    }
#endif
    fields.push_back(Flow {
#if !ARIAMIST_DESKTOP
      !host ? CompactPillButton(app::strings::device_scan, [scanning, invalid] {
        invalid = InputError::None;
        scanning = true;
      }, app::images::ic_scan, true, true, "device-scan") : View{},
#endif
      CompactPillButton(host ? app::strings::device_invite : app::strings::connection_open,
                        [start, value] { start(value->text, InputError::Manual); },
                        host ? app::images::ic_plus : app::images::ic_plug, true, !value->text.empty(),
                        host ? "device-invite" : "device-join"),
    }.With(Spacing(8.0F)));
  } else {
    if (host && pair->multiple) fields.push_back(StatusBanner(BannerTone::Warning, app::strings::device_multiple));
    if (stage == Stage::Waiting) {
      auto details = Column {
        Text(app::strings::device_wait, TextRole::Label),
        SelectionArea(Text(pair->invitation.Get(), TextRole::Label).Key("device-invitation")),
        Row {
          CompactPillButton(copied ? app::strings::device_copied : app::strings::device_copy,
              [pair, copied, clipboard = UseApplication().Clipboard()] {
                copied = clipboard && clipboard->WriteText(pair->invitation.Get());
              }, app::images::ic_copy, false, true, "device-copy"),
        },
      }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
      if (pair->qr) {
        auto qr = qrcode::QRCode(*pair->qr)
            .With(Frame{.width = 200.0F, .height = 200.0F}, Semantics{.label = app::strings::device_qr})
            .Key("device-qr");
        if (UseWindow().ClientSize().width >= 780.0F) {
          fields.push_back(Row {
            std::move(qr), std::move(details).With(Grow()),
          }.With(Spacing(16.0F), CrossAlign(CrossAxisAlignment::Center)));
        } else {
          fields.push_back(Row {std::move(qr)}.With(MainAlign(MainAxisAlignment::Center)));
          fields.push_back(std::move(details));
        }
      } else {
        fields.push_back(StatusBanner(BannerTone::Warning, app::strings::device_qr_failed));
        fields.push_back(std::move(details));
      }
    } else if (stage == Stage::Confirm || stage == Stage::Connecting) {
      if (!pair->fingerprint->empty()) {
        fields.push_back(Text(app::strings::device_compare, TextRole::Label));
        fields.push_back(Text(pair->fingerprint.Get(), TextRole::Title).Key("device-fingerprint"));
      } else {
        fields.push_back(Text(app::strings::device_connecting, TextRole::Label));
      }
    } else if (stage == Stage::Connected) {
      fields.push_back(Badge(app::strings::device_connected, BadgeTone::Success));
      fields.push_back(PeerChat(pair));
    }
    fields.push_back(Flow {
      stage == Stage::Confirm ? View(Button(app::strings::device_accept).OnClick([pair] {
        pair->answer = true;
      }).With(Enabled{!pair->answer->has_value()}).Key("device-allow")) : View{},
      SecondaryButton(stage == Stage::Connected ? app::strings::device_stop :
                      stage == Stage::Confirm ? app::strings::device_decline : app::strings::cancel, [pair] {
        pair->worker.Cancel();
        pair->Finish(Stage::Idle);
      }, true, host ? "device-host-cancel" : "device-guest-cancel"),
    }.With(Spacing(8.0F)));
  }
  return Column(std::move(fields)).With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace

void BindDeviceShare() {
  auto state = UseService<AgentAppState>();
  auto active = UseService<Workspace>()->sharing;
  auto share = active.Get();
  const bool valid = share && state->phase.Get() == Phase::Ready &&
                     (share->switching || CanShare(*state, share->chat));
  Lifecycle([share, active, valid] {
    if (share && !valid) {
      share->Stop();
      active = nullptr;
    }
    return [share] { if (share) share->Stop(); };
  }, share, valid);
}

[[huxerui::composable]]
View DeviceShareBanner() {
  auto active = UseService<Workspace>()->sharing;
  if (!active.Get()) return View{};
  return SettingRow(active.Get()->multiple ? app::strings::device_shared_multiple : app::strings::device_shared,
      SecondaryButton(app::strings::device_stop, [active] {
        if (auto share = active.Get()) share->Stop();
        active = nullptr;
      }, true, "device-stop"));
}

[[huxerui::composable]]
View DeviceConnections() {
  return SettingsList({
    PairDevice(false).Key("device-guest"),
    PairDevice(true).Key("device-host"),
  });
}
#else
void BindDeviceShare() {}
View DeviceShareBanner() { return {}; }
View DeviceConnections() {
  return SettingsList({SectionTitle(app::strings::device_guest), SectionTitle(app::strings::device_host),
                      Text(app::strings::device_unavailable, TextRole::Label)});
}
#endif
} // namespace ariamist
