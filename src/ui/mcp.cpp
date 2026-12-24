#include <app_resources.h>
#include <algorithm>
#include <set>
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
namespace {
using Code = huxerui::agentkit::ErrorCode;
using Pending = State<std::shared_ptr<std::stop_source>>;

StringResource Diagnostic(Code code, bool local) {
  using enum Code;
  switch (code) {
    case PermissionDenied: return app::strings::mcp_auth;
    case InvalidArgument: return local ? app::strings::mcp_stdio_invalid : app::strings::mcp_invalid;
    case DeadlineExceeded: return app::strings::timed_out;
    case NotFound: return app::strings::mcp_start_failed;
    case ProtocolError:
    case BudgetExceeded: return app::strings::mcp_protocol;
    case AlreadyClosed: return app::strings::test_cancelled;
    case RateLimited: return app::strings::rate_limit;
    default: return local ? app::strings::mcp_exit : app::strings::connection_failed;
  }
}

using Discovery = std::optional<std::vector<std::string>>;

std::string Names(const std::set<std::string>& tools) {
  std::string text;
  for (const auto& name : tools) {
    if (!text.empty()) text += ", ";
    text += name;
  }
  return text;
}

std::string Source(std::string address, const std::vector<std::string>& arguments) {
  for (const auto& arg : arguments) address += "\n  " + arg;
  return address;
}

Task<void> TestServer(std::shared_ptr<AgentAppState> host, McpEndpoint server, Pending pending,
                      State<std::optional<Code>> error, State<Discovery> found) {
  auto result = co_await ProbeMcpAsync(std::move(server), [host] { return host->CanLaunchMcp(); },
                                       pending.Get()->get_token());
  if (result.Succeeded()) found = std::move(result).Value();
  else error = result.Error().code;
  pending = nullptr;
}
} // namespace

[[huxerui::composable]]
View McpDialog(DialogContext dialog) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto confirm = UseDialog();
  auto local = UseState(false);
  auto url = UseState(TextEditingValue{});
  auto token = UseState(TextEditingValue{});
  auto program = UseState(TextEditingValue{});
  auto args = UseState(TextEditingValue{});
  auto pending = UseState(std::shared_ptr<std::stop_source>{});
  auto error = UseState(std::optional<Code>{});
  auto found = UseState(Discovery{});
  auto selected = UseState(std::set<std::string>{});
  auto reset = [error, found, selected] {
    error = std::nullopt;
    found = std::nullopt;
    selected = std::set<std::string>{};
  };
  auto cancel = [pending] {
    if (auto stop = pending.Get()) stop->request_stop();
  };
  Lifecycle([cancel] { return cancel; });
  auto read_endpoint = [=] {
    McpEndpoint endpoint;
    if (local.Get()) {
      endpoint.kind = McpEndpoint::Kind::Stdio;
      endpoint.address = program->text;
      std::string_view lines = args->text;
      while (!lines.empty()) {
        auto line = lines.substr(0, lines.find('\n'));
        lines.remove_prefix(std::min(lines.size(), line.size() + 1));
        if (line.ends_with('\r')) line.remove_suffix(1);
        endpoint.arguments.emplace_back(line);
      }
    } else {
      endpoint.address = url->text;
      endpoint.bearer = token->text;
    }
    return endpoint;
  };
  auto test = [=] {
    if (pending.Get() || (local.Get() && !host->CanLaunchMcp())) return;
    reset();
    pending = std::make_shared<std::stop_source>();
    tasks.Launch(TestServer(host, read_endpoint(), pending, error, found));
  };
  const bool idle = !pending.Get();
  auto address = local.Get() ? program : url;
  auto extra = local.Get() ? args : token;
  auto field = TextField(extra).Variant(TextFieldVariant::Outlined)
      .Label(local.Get() ? app::strings::mcp_args : app::strings::mcp_token);
  if (local.Get()) field = std::move(field).LineLimits(TextFieldLineLimits::MultiLine(1, 4));
  else field = std::move(field).Secure();
  View feedback;
  if (!idle) {
    feedback = StatusBannerView(BannerTone::Info, Row {
      ProgressCircle().With(Frame{.width = 12.0F, .height = 12.0F}),
      Text(app::strings::testing, TextRole::Label),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
  } else if (error.Get() == Code::AlreadyClosed) {
    feedback = StatusBanner(BannerTone::Info, app::strings::test_cancelled);
  } else if (error.Get()) {
    feedback = StatusBanner(BannerTone::Error, Diagnostic(*error.Get(), local.Get()), "mcp-error");
  } else if (found.Get()) {
    feedback = StatusBanner(BannerTone::Success,
        StringVariant::Format(app::strings::mcp_found, std::to_string(found.Get()->size())), "mcp-success");
  }
  const auto& theme = UseTheme();
  const bool allowed = host->CanGrantMcp();
  const bool available = idle && !host->busy;
  std::vector<View> fields;
  auto servers = host->McpServers();
  if (!servers.empty()) fields.push_back(SectionTitle(app::strings::mcp_current));
  for (const auto& server : servers) {
    const auto id = server.id;
    auto source = Source(server.address, server.arguments);
    auto status = !server.enabled ? app::strings::mcp_off : server.online ? app::strings::mcp_online : app::strings::mcp_offline;
    const auto tone = !server.enabled ? BadgeTone::Neutral : server.online ? BadgeTone::Success : BadgeTone::Warning;
    const bool current = allowed && host->next->model == server.scope.model &&
                         (!server.address.starts_with('/') || host->CanLaunchMcp());
    std::vector<View> card{
      Row {
        Text(source, TextRole::Label).LineLimit(2).Overflow(TextOverflow::Ellipsis).With(Grow()),
        Badge(status, tone),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
      Text(host->Describe(server.scope.model), TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      Text(StringVariant::Format(app::strings::mcp_allowed, Names(server.tools)), TextRole::Label)
          .With(Foreground(theme.colors.on_surface_variant)),
    };
    if (server.online && server.published != server.tools)
      card.push_back(Text(StringVariant::Format(app::strings::mcp_found, std::to_string(server.published.size())),
                          TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
    if (server.temporary) card.push_back(Badge(app::strings::mcp_temporary, BadgeTone::Warning));
    card.push_back(Row {
      server.enabled ? SecondaryButton(server.online ? app::strings::mcp_refresh : app::strings::mcp_reconnect,
          [host, id] { host->UpdateMcp(id, McpAction::Refresh); }, current && available) : View{},
      SecondaryButton(server.enabled ? app::strings::disable : app::strings::enable,
          [host, id, enabled = server.enabled] {
            host->UpdateMcp(id, enabled ? McpAction::Disable : McpAction::Enable);
          }, (server.enabled || current) && available),
      Spacer(),
      ActionIcon(app::images::ic_trash, app::strings::delete_action, [=] {
        confirm.Show(app::strings::mcp_forget, source, app::strings::delete_action, app::strings::cancel,
                     [host, id] { host->UpdateMcp(id, McpAction::Forget); });
      }, false, available, {}, 26.0F),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    fields.push_back(SectionCard(std::move(card), 10.0F, 6.0F));
  }
  if (auto failure = host->mcp_error.Get())
    fields.push_back(StatusBanner(BannerTone::Error,
        *failure == Code::BudgetExceeded ? app::strings::mcp_limit : app::strings::mcp_change_failed));
  std::vector<View> probe_card{
    host->CanLaunchMcp() ? SegmentBar({
        {"HTTP", !local, [=] { local = false; reset(); }},
        {"stdio", local.Get(), [=] { local = true; reset(); }, "mcp-stdio"},
    }, idle) : View{},
    Text(local ? app::strings::mcp_stdio_note : app::strings::mcp_http_note, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)),
    TextField(address).Variant(TextFieldVariant::Outlined)
        .Label(local ? app::strings::mcp_program : app::strings::mcp_url)
        .OnChanged([=](const TextEditingValue& value) {
          if (address->text != value.text) {
            if (!local && !token->text.empty()) token = TextEditingValue{};
            reset();
          }
          address = value;
        })
        .With(Enabled{idle}).Key(local ? "mcp-program" : "mcp-url"),
    std::move(field).OnChanged([=](const TextEditingValue& value) {
          if (extra->text != value.text) reset();
          extra = value;
        })
        .With(Enabled{idle}).Key(local ? "mcp-arguments" : "mcp-token"),
    std::move(feedback),
  };
  fields.push_back(SectionTitle(app::strings::mcp_probe));
  fields.push_back(SectionCard(std::move(probe_card), 10.0F, 8.0F));
  if (found.Get() && !found.Get()->empty()) {
    std::vector<View> tool_chips;
    for (const auto& name : *found.Get()) {
      tool_chips.push_back(Chip(name, selected->contains(name)).OnChanged([selected, name](bool on) {
        auto tools = selected.Get();
        if (on) tools.insert(name);
        else tools.erase(name);
        selected = std::move(tools);
      }).With(Enabled{allowed && available}));
    }
    std::vector<View> grant_card{
      Text(allowed ? app::strings::mcp_choose : app::strings::mcp_model, TextRole::Label)
          .With(Foreground(theme.colors.on_surface_variant)),
      Flow(std::move(tool_chips)).With(Spacing(6.0F)),
    };
    if (allowed) {
      const McpScope scope{host->active.Get(), *host->next->model};
      const auto recipient = host->Describe(scope.model);
      grant_card.push_back(Text(StringVariant::Format(app::strings::mcp_recipient, recipient), TextRole::Label)
          .With(Foreground(theme.colors.on_surface_variant)));
      auto notice = UseString(local ? app::strings::mcp_grant_stdio : app::strings::mcp_grant_http);
      grant_card.push_back(Row {
        Spacer(),
        Button(app::strings::mcp_grant).OnClick([=] {
          McpGrant grant{scope, read_endpoint(), selected.Get()};
          auto details = Source(grant.endpoint.address, grant.endpoint.arguments) + "\n" + Names(grant.tools) +
                         "\n→ " + recipient + "\n\n" + notice;
          confirm.Show(app::strings::mcp_grant, details, app::strings::mcp_grant, app::strings::cancel,
                       [host, grant, reset, token] {
                         host->AddMcp(grant);
                         token = TextEditingValue{};
                         reset();
                       });
        }).With(Enabled{available && !selected->empty()}).Key("mcp-grant"),
      });
    }
    fields.push_back(SectionCard(std::move(grant_card), 10.0F, 8.0F));
  }
  fields.insert(fields.begin(), DialogHeader(app::strings::mcp_servers));
  return DialogFrame(DialogSize::Wide, std::move(fields), Row {
    Spacer(),
    SecondaryButton(app::strings::close, [=] { cancel(); dialog.Dismiss(); }, true, "mcp-close"),
    !idle ? SecondaryButton(app::strings::cancel_test, cancel, true, "mcp-cancel")
          : Button(error.Get() ? app::strings::retry : app::strings::test_connection).OnClick([=] {
              if (local.Get()) {
                confirm.Show(app::strings::mcp_confirm, program->text + "\n" + args->text,
                             app::strings::mcp_start, app::strings::cancel, test);
              } else test();
            }).With(Enabled{available && !address->text.empty()}).Key("mcp-connect"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace ariamist
