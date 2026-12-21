#include <app_resources.h>
#include <algorithm>
#include <set>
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
  auto field = TextField(extra).Label(local.Get() ? app::strings::mcp_args : app::strings::mcp_token);
  if (local.Get()) field = std::move(field).LineLimits(TextFieldLineLimits::MultiLine(1, 4));
  else field = std::move(field).Secure();
  View feedback;
  if (!idle) feedback = Text(app::strings::testing);
  else if (error.Get() == Code::AlreadyClosed) feedback = Text(app::strings::test_cancelled);
  else if (error.Get()) feedback = Text(Diagnostic(*error.Get(), local.Get()))
      .With(Foreground(UseTheme().colors.error)).Key("mcp-error");
  else if (found.Get()) feedback = Text(StringVariant::Format(app::strings::mcp_found, std::to_string(found.Get()->size())))
      .Key("mcp-success");
  const bool allowed = host->CanGrantMcp();
  const bool available = idle && !host->busy;
  std::vector<View> fields;
  auto servers = host->McpServers();
  if (!servers.empty()) fields.push_back(Text(app::strings::mcp_current, TextRole::Title));
  for (const auto& server : servers) {
    const auto id = server.id;
    auto source = Source(server.address, server.arguments);
    auto status = !server.enabled ? app::strings::mcp_off : server.online ? app::strings::mcp_online : app::strings::mcp_offline;
    const bool current = allowed && host->next->model == server.scope.model &&
                         (!server.address.starts_with('/') || host->CanLaunchMcp());
    fields.push_back(Text(source));
    fields.push_back(Text(UseString(status) + " · " + host->Describe(server.scope.model)));
    fields.push_back(Text(StringVariant::Format(app::strings::mcp_allowed, Names(server.tools))));
    if (server.online && server.published != server.tools)
      fields.push_back(Text(StringVariant::Format(app::strings::mcp_found, std::to_string(server.published.size()))));
    if (server.temporary) fields.push_back(Text(app::strings::mcp_temporary));
    fields.push_back(Row {
      server.enabled ? Chip(server.online ? app::strings::mcp_refresh : app::strings::mcp_reconnect)
          .OnClick([host, id] { host->UpdateMcp(id, McpAction::Refresh); }).With(Enabled{current}) : View{},
      Chip(server.enabled ? app::strings::disable : app::strings::enable)
          .OnClick([host, id, enabled = server.enabled] {
            host->UpdateMcp(id, enabled ? McpAction::Disable : McpAction::Enable);
          }).With(Enabled{server.enabled || current}),
      Chip(app::strings::delete_action).OnClick([=] {
        confirm.Show(app::strings::mcp_forget, source, app::strings::delete_action, app::strings::cancel,
                     [host, id] { host->UpdateMcp(id, McpAction::Forget); });
      }),
    }.With(Spacing(6.0F), Enabled{available}));
  }
  if (auto failure = host->mcp_error.Get())
    fields.push_back(Text(*failure == Code::BudgetExceeded ? app::strings::mcp_limit : app::strings::mcp_change_failed)
        .With(Foreground(UseTheme().colors.error)));
  std::vector<View> probe{
    Text(app::strings::mcp_probe, TextRole::Title),
    host->CanLaunchMcp() ? Row {
      Chip("HTTP", !local).OnChanged([=](bool) { local = false; reset(); }),
      Chip("stdio", local.Get()).OnChanged([=](bool) { local = true; reset(); }).Key("mcp-stdio"),
    }.With(Spacing(6.0F), Enabled{idle}) : View{},
    Text(local ? app::strings::mcp_stdio_note : app::strings::mcp_http_note),
    TextField(address).Label(local ? app::strings::mcp_program : app::strings::mcp_url)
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
  std::ranges::move(probe, std::back_inserter(fields));
  if (found.Get() && !found.Get()->empty()) {
    fields.push_back(Text(allowed ? app::strings::mcp_choose : app::strings::mcp_model));
    for (const auto& name : *found.Get()) {
      fields.push_back(Chip(name, selected->contains(name)).OnChanged([selected, name](bool on) {
        auto tools = selected.Get();
        if (on) tools.insert(name);
        else tools.erase(name);
        selected = std::move(tools);
      }).With(Enabled{allowed && available}));
    }
    if (allowed) {
      const McpScope scope{host->active.Get(), *host->next->model};
      const auto recipient = host->Describe(scope.model);
      fields.push_back(Text(StringVariant::Format(app::strings::mcp_recipient, recipient)));
      auto notice = UseString(local ? app::strings::mcp_grant_stdio : app::strings::mcp_grant_http);
      fields.push_back(Button(app::strings::mcp_grant).OnClick([=] {
        McpGrant grant{scope, read_endpoint(), selected.Get()};
        auto details = Source(grant.endpoint.address, grant.endpoint.arguments) + "\n" + Names(grant.tools) +
                       "\n→ " + recipient + "\n\n" + notice;
        confirm.Show(app::strings::mcp_grant, details, app::strings::mcp_grant, app::strings::cancel,
                     [host, grant, reset, token] {
                       host->AddMcp(grant);
                       token = TextEditingValue{};
                       reset();
                     });
      }).With(Enabled{available && !selected->empty()}).Key("mcp-grant"));
    }
  }
  return SettingsPanel(std::move(fields), Row {
    Spacer(),
    Chip(app::strings::close).OnClick([=] { cancel(); dialog.Dismiss(); }).Key("mcp-close"),
    !idle ? Chip(app::strings::cancel_test).OnClick(cancel).Key("mcp-cancel")
          : Button(error.Get() ? app::strings::retry : app::strings::test_connection).OnClick([=] {
              if (local.Get()) {
                confirm.Show(app::strings::mcp_confirm, program->text + "\n" + args->text,
                             app::strings::mcp_start, app::strings::cancel, test);
              } else test();
            }).With(Enabled{available && !address->text.empty()}).Key("mcp-connect"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace ariamist
