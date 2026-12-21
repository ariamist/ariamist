#include <app_resources.h>
#include "ui/workspace.h"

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
View RenameDialog(DialogContext dialog, kit::SessionSummary row) {
  auto state = UseService<AgentAppState>();
  const auto placeholder = UseString(app::strings::new_conversation);
  auto name = UseState(TextEditingValue::FromText(
      row.title_source == kit::SessionTitleSource::Placeholder ? placeholder : row.title));
  auto tasks = UseTaskScope();
  auto save = [dialog, row, name, state] {
    if (name->text.empty()) return;
    state->Update(row, kit::RenameSession{name->text});
    dialog.Dismiss();
  };
  return Column {
    Text(app::strings::rename_chat, TextRole::Title),
    TextField(name).Label(app::strings::title).OnChanged([name](const TextEditingValue& value) { name = value; })
        .OnSubmitted([tasks, save] { tasks.Post(save); }).Key("rename-title"),
    Row {
      Spacer(),
      Chip(app::strings::cancel).OnClick([dialog] { dialog.Dismiss(); }),
      Button(app::strings::save).OnClick(save).With(Enabled{!name->text.empty()}),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  }.With(Padding(20.0F), Spacing(16.0F), Frame{.width = 320.0F}, CrossAlign(CrossAxisAlignment::Stretch),
         Background(UseTheme().colors.surface), CornerRadius(14.0F));
}

[[huxerui::composable]]
View ChatRow(kit::SessionSummary row) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto dialog = UseDialog();
  const auto placeholder = UseString(app::strings::new_conversation);
  auto title = row.title_source == kit::SessionTitleSource::Placeholder ? placeholder : row.title;
  if (auto label = state->AgentLabel(row.agent); !label.empty()) title = label + " · " + title;
  if (row.queued_inputs) title = "(" + std::to_string(row.queued_inputs) + ") " + title;
  const bool archived = row.lifecycle == kit::SessionLifecycle::Archived;
  const bool selected = row.id == state->active.Get();
  const auto& colors = UseTheme().colors;
  return Row {
    Text(title).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Padding(8.0F), Foreground(selected ? colors.on_primary_container : colors.on_surface))
        .OnClick([state, workspace, row, archived] {
          if (archived) {
            state->Update(row, kit::UnarchiveSession{});
          } else {
            state->Open(row.id);
            workspace->compact_list = false;
          }
        }).Key("open-" + row.id.value),
    Chip("…").With(anchor).OnClick([=] {
      menu.Show(anchor, {
          MenuItem(app::strings::rename, [dialog, row] {
            dialog.Show([row](DialogContext context) { return RenameDialog(context, row); });
          }),
          MenuItem(archived ? app::strings::unarchive : app::strings::archive, [state, row, archived] {
            if (archived) state->Update(row, kit::UnarchiveSession{});
            else state->Update(row, kit::ArchiveSession{});
          }),
          MenuSection{},
          MenuItem(app::strings::delete_action, [dialog, state, row, title] {
            dialog.Show(app::strings::delete_chat, title, app::strings::delete_action, app::strings::cancel,
                        [state, row] { state->Update(row, kit::DeleteSession{}); });
          }),
      });
    }).Key("actions-" + row.id.value),
  }.With(CrossAlign(CrossAxisAlignment::Center), Padding(4.0F), CornerRadius(9.0F),
         Background(selected ? colors.primary_container : Color::Transparent()));
}

Task<void> PickFolderAsync(std::shared_ptr<FilePicker> picker, std::shared_ptr<AgentAppState> state,
                           std::shared_ptr<Workspace> workspace, State<bool> picking) {
  auto selected = co_await picker->OpenDirectoryAsync();
  picking = false;
  if (!selected) co_return;
  auto file = selected->AsFile();
  if (!file || selected->Type() != FileType::Directory) {
    state->folder_unavailable = true;
    co_return;
  }
  state->OpenFolder(file->Path());
  workspace->compact_list = false;
}

[[huxerui::composable]]
View ChooseFolder() {
  auto picker = UseService<FilePicker>();
  if (!picker || !picker->CanOpenDirectories()) return View{};
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  auto picking = UseState(false);
  return Chip(app::strings::open_folder).OnClick([=] {
    if (picking || state->busy) return;
    picking = true;
    tasks.Launch(PickFolderAsync(picker, state, workspace, picking));
  }).With(Enabled{!picking && !state->busy}).Key("open-folder");
}

} // namespace

[[huxerui::composable]]
View ToolFeedback() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.active_run || snapshot->tools.empty() || snapshot->runs.empty() ||
      !snapshot->summary.workspace || snapshot->summary.id != state->active.Get()) return View{};
  const auto& tool = snapshot->tools.back();
  if (tool.run != snapshot->runs.back().id) return View{};
  const bool conflict = tool.state == kit::ToolCallState::Conflict;
  const bool undo = tool.state == kit::ToolCallState::Succeeded && tool.effects.size() == 1 &&
                    tool.effects.front().undo.has_value();
  if (!conflict && !undo) return View{};
  auto folder = state->Folder();
  auto draft = workspace->drafts[state->active->value].text;
  auto prompt = UseString(app::strings::request_preview);
  if (undo) {
    const auto prefix = snapshot->summary.workspace->value + "/";
    const auto& target = tool.effects.front().resource.value;
    if (!target.starts_with(prefix)) return View{};
    prompt = UseString(app::strings::request_revert) + " " + target.substr(prefix.size()) + " · call_id " + tool.id.value;
  }
  return Row {
    Text(undo ? app::strings::change_applied : app::strings::change_conflict, TextRole::Label).With(Grow()),
    Chip(undo ? app::strings::draft_revert : app::strings::draft_preview).OnClick([draft, prompt] {
      if (draft->text.empty()) draft = TextEditingValue::FromText(prompt);
    }).With(Enabled{folder && folder->granted && draft->text.empty()}).Key("draft-review"),
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View FolderBar() {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto folder = state->Folder();
  if (!folder) return View{};
  if (folder->path.empty() || !state->CanOpenFolder())
    return Text(app::strings::folder_disconnected, TextRole::Label).With(Padding(8.0F));
  auto label = state->Describe(folder->model) + " (" + folder->endpoint + ")";
  const bool can_revoke = folder->granted || folder->other_grant;
  return Row {
    Text(folder->path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Tooltip(folder->path)).Key("folder-path"),
    folder->granted ? EditHistory() : View{},
    Chip(folder->other_grant ? app::strings::revoke_other_folder
                             : folder->granted ? app::strings::revoke_folder : app::strings::allow_folder, can_revoke)
        .OnChanged([=](bool enabled) {
          if (!enabled) state->SetFolderRead(*folder, false);
          else dialog.Show(app::strings::allow_folder_title,
              StringVariant::Format(app::strings::allow_folder_message, label, folder->path),
              app::strings::allow_folder, app::strings::cancel,
              [state, folder] { state->SetFolderRead(*folder, true); });
        }).With(Enabled{!state->busy && (can_revoke || folder->supported)},
                Tooltip(folder->supported ? app::strings::allow_folder_title : app::strings::select_tool_model))
        .Key("folder-read"),
    Chip(app::strings::forget_folder).OnClick([=] {
      dialog.Show(app::strings::forget_folder_title, StringVariant::Format(app::strings::forget_folder_message, folder->path),
                  app::strings::forget_folder, app::strings::cancel, [state, folder] { state->ForgetFolder(*folder); });
    }).With(Enabled{!state->busy}).Key("forget-folder"),
  }.With(Spacing(8.0F), Padding(8.0F), CrossAlign(CrossAxisAlignment::Center),
         Background(UseTheme().colors.surface_container_low));
}

[[huxerui::composable]]
View Sidebar() {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto archive = UseState(false);
  AgentAppState::Rows visible;
  for (const auto& row : state->sessions.Get()) {
    if ((row.lifecycle == kit::SessionLifecycle::Archived) == archive.Get()) visible.push_back(row);
  }
  return Column {
    Row {
      Chip(app::strings::chats, !archive).OnChanged([archive](bool) { archive = false; }),
      Chip(app::strings::archived, archive.Get()).OnChanged([archive](bool) { archive = true; }),
    }.With(Spacing(6.0F)),
    Divider(),
    VirtualList(visible, [](const kit::SessionSummary& row) { return ChatRow(row).Key("row-" + row.id.value); })
        .With(Grow(), ScrollBar(), Spacing(4.0F)),
    state->has_more ? Chip(app::strings::load_more).OnClick([state] { state->LoadMore(); }) : View{},
    Divider(),
    !state->Models().empty() ? Chip(app::strings::presets).OnClick([dialog] { dialog.Show(PresetsDialog); }).Key("agents") : View{},
    state->CanOpenFolder() ? ChooseFolder() : View{},
    Chip(app::strings::settings).OnClick([dialog] { dialog.Show(SettingsDialog); }),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Spacing(10.0F), Padding(12.0F),
         Background(UseTheme().colors.surface_container_low));
}

} // namespace ariamist
