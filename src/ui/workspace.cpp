#include <app_resources.h>
#include <algorithm>
#include <cctype>
#include <set>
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
          MenuItem(app::strings::project_move, ChatDestinations(dialog, state, row.id.value)),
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
      snapshot->summary.id != state->active.Get()) return View{};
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
    if (!folder) return View{};
    const auto prefix = folder->id.value + "/";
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
  if (!folder) return ProjectFolders();
  if (folder->path.empty() || !state->CanOpenFolder())
    return Row { ProjectFolders(), Text(app::strings::folder_disconnected, TextRole::Label).With(Grow()) };
  auto affected = folder->path + "\n" + UseString(app::strings::project_affected);
  for (const auto& node : state->Projects().nodes)
    for (const auto& root : node.roots) if (root.folder == folder->id.value) affected += "\n" + state->Projects().Path(node.id);
  auto label = state->Describe(folder->model) + " (" + folder->endpoint + ")";
  const bool can_revoke = folder->granted || folder->other_grant;
  return Row {
    ProjectFolders(),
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
      dialog.Show(app::strings::forget_folder_title, StringVariant::Format(app::strings::forget_folder_message, affected),
                  app::strings::forget_folder, app::strings::cancel, [state, folder] { state->ForgetFolder(*folder); });
    }).With(Enabled{!state->busy}).Key("forget-folder"),
  }.With(Spacing(8.0F), Padding(8.0F), CrossAlign(CrossAxisAlignment::Center),
         Background(UseTheme().colors.surface_container_low));
}

namespace {
struct DragItem {
  std::string id;
  bool chat;
};

struct Branch {
  std::string id, name;
  int depth;
  std::optional<kit::SessionSummary> chat;
  bool more = false, expanded = false;
};

using Pages = std::map<std::string, int>;

std::string Lower(std::string text) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::vector<Branch> Branches(const ProjectTree& tree, const AgentAppState::Rows& rows, bool archive,
                             const Pages& pages, const std::string& query, bool recent, std::string unassigned) {
  std::vector<Branch> result;
  const auto search = Lower(query);
  std::map<std::string, std::vector<const kit::SessionSummary*>> grouped;
  std::set<std::string> hits;
  auto mark = [&](std::string id) {
    while (!id.empty() && hits.insert(id).second) id = tree.Find(id)->parent;
  };
  if (!search.empty())
    for (const auto& n : tree.nodes) if (Lower(tree.Path(n.id)).contains(search)) mark(n.id);
  for (const auto& row : rows) {
    if ((row.lifecycle == kit::SessionLifecycle::Archived) != archive) continue;
    auto id = tree.Of(row.id.value).project;
    if (!search.empty() && !Lower(row.title + " " + tree.Path(id)).contains(search)) continue;
    if (recent) {
      result.push_back({id, id.empty() ? unassigned : tree.Path(id), 0, row});
      if (result.size() == 50) break;
    } else {
      grouped[id].push_back(&row);
      mark(id);
    }
  }
  if (recent) return result;
  auto chats = [&](const std::string& id, int depth) {
    int limit = pages.contains(id) ? pages.at(id) : 50;
    for (auto row : grouped[id]) {
      if (search.empty() && limit-- == 0) {
        result.push_back({id, "", depth, {}, true});
        break;
      }
      result.push_back({id, search.empty() ? "" : tree.Path(id), depth, *row});
    }
  };
  std::vector<std::pair<const ProjectNode*, int>> stack;
  std::map<std::string, std::vector<const ProjectNode*>> children;
  for (const auto& node : tree.nodes) children[node.parent].push_back(&node);
  auto push = [&](const std::string& id, int depth) {
    for (auto p = children[id].rbegin(); p != children[id].rend(); ++p)
      if (search.empty() || hits.contains((*p)->id)) stack.emplace_back(*p, depth);
  };
  push({}, 0);
  while (!stack.empty()) {
    auto [node, depth] = stack.back();
    stack.pop_back();
    const bool expanded = !node->collapsed || !search.empty();
    result.push_back({node->id, node->name, depth, {}, false, expanded});
    if (expanded) {
      if (node->group) push(node->id, depth + 1);
      else chats(node->id, depth + 1);
    }
  }
  if (tree.nodes.empty()) chats({}, 0);
  else if (search.empty() || !grouped[""].empty()) {
    const bool expanded = !tree.collapsed || !search.empty();
    result.push_back({"", unassigned, 0, {}, false, expanded});
    if (expanded) chats({}, 1);
  }
  return result;
}

[[huxerui::composable]]
View BranchRow(Branch branch, State<Pages> pages) {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto id = branch.id;
  auto indent = Padding(EdgeInsets{.left = std::min(branch.depth, 6) * 12.0F});
  if (branch.more) return Chip(app::strings::load_more).OnClick([=] {
    auto updated = pages.Get();
    updated[id] = (updated.contains(id) ? updated[id] : 50) + 50;
    pages = std::move(updated);
    host->LoadDirectory();
  }).With(indent).Key("more-" + id);
  if (branch.chat) {
    auto chat = branch.chat->id.value;
    return Column {
      branch.name.empty() ? View{} : Text(branch.name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Tooltip(branch.name)),
      ChatRow(*branch.chat),
    }.With(CrossAlign(CrossAxisAlignment::Stretch), indent, DragSource(DragItem{chat, true})).Key("row-" + chat);
  }
  auto p = host->Projects().Find(id);
  const auto title = (branch.expanded ? "▾ " : "▸ ") + branch.name;
  auto toggle = [=] {
    auto tree = host->Projects();
    if (id.empty()) tree.collapsed = !tree.collapsed;
    else if (auto node = tree.Find(id)) node->collapsed = !node->collapsed;
    host->SaveProjects(std::move(tree));
    if (!branch.expanded && host->has_more) host->LoadDirectory();
  };
  return Row {
    Chip(title).OnClick(toggle).With(Grow(), Tooltip(id.empty() ? branch.name : host->Projects().Path(id))).Key("toggle-" + id),
    p ? ProjectActions(id) : View{},
  }.With(indent, CrossAlign(CrossAxisAlignment::Center), DragSource(DragItem{id, false}), DropTarget::Accepts<DragItem>())
   .On<DropEvents<DragItem>::Dropped>([=](const DragItem& item, const DropEvent&) {
      auto tree = host->Projects();
      auto dest = tree.Find(id);
      if (item.chat && (!dest || !dest->group)) MoveChat(dialogs, host, item.id, id);
      if (!item.chat && dest && dest->group && tree.Move(item.id, id)) host->SaveProjects(std::move(tree));
    }).Key("branch-" + id);
}
} // namespace

[[huxerui::composable]]
View Sidebar() {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto archive = UseState(false);
  auto recent = UseState(false);
  auto query = UseState(TextEditingValue{});
  auto pages = UseState(Pages{});
  const auto& tree = state->Projects();
  const bool projects = !tree.nodes.empty();
  auto visible = Branches(tree, state->sessions.Get(), archive.Get(), pages.Get(), query->text,
                          recent.Get(), UseString(app::strings::project_unassigned));
  return Column {
    Row {
      Chip(app::strings::chats, !archive && !recent).OnChanged([=](bool) { archive = false; recent = false; }),
      Chip(app::strings::archived, archive.Get()).OnChanged([=](bool) { archive = true; recent = false; }),
      Spacer(),
      ProjectActions(""),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center)),
    Row {
      TextField(query).Label(app::strings::project_search).OnChanged([=](const TextEditingValue& value) {
        query = value;
        if (!value.text.empty() && state->has_more) state->LoadDirectory();
      }).With(Grow()).Key("project-search"),
      projects ? Chip(app::strings::project_recent, recent.Get()).OnChanged([=](bool value) {
        recent = value;
        archive = false;
      }) : View{},
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    VirtualList(visible, [pages](const Branch& branch) { return BranchRow(branch, pages); })
        .With(Grow(), ScrollBar(), Spacing(4.0F)),
    state->has_more ? Chip(app::strings::load_more).OnClick([state, projects, pages] {
      if (projects) state->LoadDirectory();
      else {
        auto updated = pages.Get();
        updated[""] = static_cast<int>(state->sessions->size()) + 50;
        pages = std::move(updated);
        state->LoadMore();
      }
    }) : View{},
    Divider(),
    !state->Models().empty() ? Chip(app::strings::presets).OnClick([dialog] { dialog.Show(PresetsDialog); }).Key("agents") : View{},
    state->CanOpenFolder() ? ChooseFolder() : View{},
    Chip(app::strings::settings).OnClick([dialog] { dialog.Show(SettingsDialog); }),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Spacing(10.0F), Padding(12.0F),
         Background(UseTheme().colors.surface_container_low));
}

} // namespace ariamist
