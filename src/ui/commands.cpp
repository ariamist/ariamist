#include <app_resources.h>
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>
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

enum class CommandAction { NewChat, Compact, Goal, Settings };

struct SlashCommand {
  const char* name;
  StringResource description;
  CommandAction action;
  bool takes_args = false;
};

const std::vector<SlashCommand>& Commands() {
  static const std::vector<SlashCommand> commands{
      {"new", app::strings::command_new, CommandAction::NewChat},
      {"compact", app::strings::command_compact, CommandAction::Compact},
      {"goal", app::strings::command_goal, CommandAction::Goal, true},
      {"settings", app::strings::command_settings, CommandAction::Settings},
  };
  return commands;
}

std::string Lower(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  for (const char c : text) result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return result;
}

std::string Trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
  return std::string(text);
}

void SetError(const std::shared_ptr<Workspace>& workspace, std::string draft, StringResource message) {
  workspace->command_error = CommandError{std::move(draft), StringVariant(message)};
}

void FillCommand(const std::shared_ptr<Workspace>& workspace, const std::string& session,
                 const SlashCommand& command) {
  workspace->drafts[session].text = TextEditingValue::FromText("/" + std::string(command.name) + " ");
  workspace->command_error = CommandError{};
  if (workspace->composer_focus) workspace->composer_focus->RequestFocus(true);
}

bool ConversationIdle(const std::shared_ptr<AgentAppState>& state) {
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  return snapshot && !snapshot->summary.active_run && snapshot->summary.queued_inputs == 0;
}

void RunCommand(const std::shared_ptr<AgentAppState>& state, const std::shared_ptr<Workspace>& workspace,
                const std::string& session, const SlashCommand& command, const std::string& args) {
  if (command.takes_args && args.empty()) {
    FillCommand(workspace, session, command);
    return;
  }
  auto clear_draft = [&] {
    workspace->drafts[session].text = TextEditingValue{};
    workspace->command_error = CommandError{};
  };
  switch (command.action) {
    case CommandAction::NewChat:
      if (state->busy) {
        SetError(workspace, "/" + std::string(command.name), app::strings::command_busy);
        return;
      }
      clear_draft();
      workspace->show_settings = false;
      state->NewChat();
      break;
    case CommandAction::Settings:
      clear_draft();
      workspace->compact_list = false;
      workspace->show_settings = true;
      break;
    case CommandAction::Compact:
      if (state->busy || !ConversationIdle(state)) {
        SetError(workspace, "/" + std::string(command.name), app::strings::command_busy);
        return;
      }
      if (state->MissingSelection() || state->MissingKey()) {
        SetError(workspace, "/" + std::string(command.name), app::strings::command_no_model);
        return;
      }
      clear_draft();
      state->CompactContext();
      break;
    case CommandAction::Goal:
      if (state->busy || !ConversationIdle(state)) {
        SetError(workspace, "/goal " + args, app::strings::command_busy);
        return;
      }
      if (state->MissingSelection() || state->MissingKey()) {
        SetError(workspace, "/goal " + args, app::strings::command_no_model);
        return;
      }
      clear_draft();
      state->StartGoal(args);
      break;
  }
}

} // namespace

bool SubmitComposerCommand(std::shared_ptr<AgentAppState> state, std::shared_ptr<Workspace> workspace,
                           const std::string& session, const TextEditingValue& value) {
  const auto& raw = value.text;
  if (raw.empty() || raw.front() != '/') return false;
  const auto separator = raw.find_first_of(" \t\r\n");
  const auto token = Lower(raw.substr(1, separator == std::string::npos ? std::string::npos : separator - 1));
  const auto args = separator == std::string::npos ? std::string{} : Trim(raw.substr(separator + 1));
  const SlashCommand* selected = nullptr;
  for (const auto& command : Commands())
    if (token == command.name) {
      selected = &command;
      break;
    }
  if (!selected && !token.empty()) {
    const SlashCommand* unique = nullptr;
    std::size_t count = 0;
    for (const auto& command : Commands())
      if (std::string_view(command.name).starts_with(token)) {
        unique = &command;
        ++count;
      }
    if (count == 1) selected = unique;
  }
  if (!selected) {
    SetError(workspace, raw, app::strings::command_unknown);
    return true;
  }
  RunCommand(std::move(state), std::move(workspace), session, *selected, args);
  return true;
}

namespace {

[[huxerui::composable]]
View CommandSuggestionMenu() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  const auto session = state->active->value;
  const auto text = workspace->drafts[session].text.Get().text;
  if (text.empty() || text.front() != '/') return View{};
  if (text.find_first_of(" \t\r\n") != std::string::npos) return View{};
  const auto query = Lower(std::string_view(text).substr(1));
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  std::vector<const SlashCommand*> commands;
  std::vector<std::string> descriptions;
  commands.reserve(Commands().size());
  descriptions.reserve(Commands().size());
  for (const auto& command : Commands()) {
    descriptions.push_back(UseString(command.description));
    if (query.empty() || std::string_view(command.name).starts_with(query)) commands.push_back(&command);
  }
  std::vector<View> rows;
  if (commands.empty()) {
    rows.push_back(Text(UseString(app::strings::command_unknown), TextRole::Label)
        .With(Padding(EdgeInsets::Symmetric(10.0F, 6.0F)), Foreground(colors.on_surface_variant)));
  } else {
    for (const auto* command : commands) {
      const auto index = static_cast<std::size_t>(command - Commands().data());
      rows.push_back(Row {
        Text("/" + std::string(command->name), TextRole::Label)
            .With(Frame{.min_width = 86.0F}, Foreground(colors.on_surface)),
        Text(descriptions[index], TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
            .With(Grow(), Foreground(colors.on_surface_variant)),
      }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(10.0F, 6.0F)),
             Background(theme.colors.surface_container),
             Border{.color = theme.colors.outline, .width = 1.0F},
             CornerRadius(theme.shapes.small),
             SurfaceHover(theme, theme.shapes.small))
        .OnClick([state, workspace, session, command] {
          if (command->takes_args) {
            FillCommand(workspace, session, *command);
            return;
          }
          RunCommand(state, workspace, session, *command, {});
        }).Key("slash-command-" + std::string(command->name)));
    }
  }
  return Column(std::move(rows)).With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch))
      .Key("slash-command-menu");
}

} // namespace

[[huxerui::composable]]
View ComposerHeader() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  const auto& theme = UseTheme();
  const auto session = state->active->value;
  const auto text = workspace->drafts[session].text.Get().text;
  const auto error = workspace->command_error.Get();
  const auto error_text = UseString(error.message);
  std::vector<View> parts;
  if (!error_text.empty() && error.draft == text) {
    parts.push_back(Row {
      Icon(app::images::ic_warning, 12.0F, theme.colors.error),
      Text(error_text, TextRole::Label).With(Grow(), Foreground(theme.colors.error)),
    }.With(Spacing(6.0F), Padding(EdgeInsets::Symmetric(10.0F, 4.0F)),
           CrossAlign(CrossAxisAlignment::Center),
           Background(theme.colors.surface_container),
           Border{.color = theme.colors.outline, .width = 1.0F},
           CornerRadius(theme.shapes.small)).Key("slash-command-error"));
  }
  if (auto menu = CommandSuggestionMenu()) parts.push_back(std::move(menu));
  if (auto context = ChatContextBar()) parts.push_back(std::move(context));
  if (parts.empty()) return View{};
  if (parts.size() == 1) return parts.front();
  return Column(std::move(parts)).With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace ariamist
