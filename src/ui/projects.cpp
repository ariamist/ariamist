#include "ui/workspace.h"
#include <app_resources.h>
#include <algorithm>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace {
using Host = std::shared_ptr<AgentAppState>;

[[huxerui::composable]]
View EditName(DialogContext dialog, StringResource title, std::string initial,
              std::function<bool(std::string)> apply) {
  auto name = UseState(TextEditingValue::FromText(initial));
  auto invalid = UseState(false);
  return SettingsPanel({
    Text(title, TextRole::Title),
    TextField(name).OnChanged([name](const TextEditingValue& v) { name = v; }).Key("project-name"),
    invalid ? Text(app::strings::project_invalid) : View{},
  }, Row {
    Chip(app::strings::cancel).OnClick([dialog] { dialog.Dismiss(); }),
    Spacer(),
    Button(app::strings::save).OnClick([=] {
      if (apply(name->text)) dialog.Dismiss();
      else invalid = true;
    }).Key("project-save"),
  });
}

Task<void> PickRoot(Host host, std::shared_ptr<FilePicker> picker, std::string project, std::string relocate) {
  if (!picker || !picker->CanOpenDirectories()) co_return;
  auto selected = co_await picker->OpenDirectoryAsync();
  if (!selected) co_return;
  auto file = selected->AsFile();
  if (file && selected->Type() == FileType::Directory) host->OpenFolder(file->Path(), project, relocate);
  else host->folder_unavailable = true;
}

std::vector<MenuEntry> RootActions(Host host, DialogHandle dialogs, std::string id, ProjectRoot root,
                                    bool primary, bool last, std::function<void()> relocate) {
  std::vector<MenuEntry> actions;
  actions.emplace_back(MenuItem(app::strings::project_alias, [=] {
    dialogs.Show([=](DialogContext d) {
      return EditName(d, app::strings::project_alias, root.alias, [=](std::string alias) {
        auto tree = host->Projects();
        auto p = tree.Find(id);
        if (!p) return false;
        for (auto& item : p->roots) if (item.id == root.id) item.alias = alias;
        if (!tree.Valid()) return false;
        host->SaveProjects(std::move(tree));
        return true;
      });
    });
  }));
  if (!primary) actions.emplace_back(MenuItem(app::strings::project_primary, [=] {
    auto tree = host->Projects();
    if (auto p = tree.Find(id)) {
      auto it = std::ranges::find(p->roots, root.id, &ProjectRoot::id);
      if (it != p->roots.end()) std::rotate(p->roots.begin(), it, it + 1);
      host->SaveProjects(std::move(tree));
    }
  }));
  actions.emplace_back(MenuItem(app::strings::project_relocate, std::move(relocate)));
  if (!primary || last) actions.emplace_back(MenuItem(app::strings::project_detach, [=] {
    dialogs.Show(app::strings::project_detach, root.alias, app::strings::project_detach, app::strings::cancel, [=] {
      auto tree = host->Projects();
      if (tree.Detach(id, root.folder)) host->SaveProjects(std::move(tree));
    });
  }));
  return actions;
}

[[huxerui::composable]]
View Preview(DialogContext dialog) {
  auto host = UseService<AgentAppState>();
  auto path = UseState(TextEditingValue{});
  return SettingsPanel({
    Text(app::strings::rule_preview, TextRole::Title),
    Text(app::strings::rule_hint),
    TextField(path).Label(app::strings::rule_targets).OnChanged([path](const TextEditingValue& v) { path = v; }),
    Text(host->RulePreview(), TextRole::Label),
  }, Row {
    Chip(app::strings::rule_preview).OnClick([=] { host->PreviewRules(path->text); }).With(Enabled{!host->busy}),
    Spacer(),
    Button(app::strings::done).OnClick([=] { dialog.Dismiss(); }),
  });
}
} // namespace

[[huxerui::composable]]
View RuleEditor(DialogContext dialog, std::string id) {
  auto host = UseService<AgentAppState>();
  const auto& tree = host->Projects();
  auto p = tree.Find(id);
  auto rules = UseState(TextEditingValue::FromText(p ? p->rules : tree.rules));
  return SettingsPanel({
    Text(id.empty() ? app::strings::user_rules : app::strings::project_rules, TextRole::Title),
    TextField(rules).LineLimits(TextFieldLineLimits::MultiLine(4, 10))
        .OnChanged([rules](const TextEditingValue& v) { rules = v; }).Key("project-instructions"),
    Text(std::to_string(rules->text.size()) + " / 16384 B"),
  }, Row {
    Chip(app::strings::cancel).OnClick([=] { dialog.Dismiss(); }),
    Spacer(),
    Button(app::strings::save).OnClick([=] {
      auto updated = host->Projects();
      if (id.empty()) updated.rules = rules->text;
      else if (auto node = updated.Find(id)) node->rules = rules->text;
      host->SaveProjects(std::move(updated));
      dialog.Dismiss();
    }).With(Enabled{rules->text.size() <= 16384 && !host->busy}),
  });
}

void MoveChat(DialogHandle dialogs, Host host, std::string chat, std::string project) {
  const auto& tree = host->Projects();
  auto old = tree.Of(chat);
  if (old.project == project) return;
  auto move = [=] {
    auto updated = host->Projects();
    if (updated.Of(chat) != old) return;
    updated.Assign(chat, project, old.anchor);
    host->SaveProjects(std::move(updated));
  };
  auto source = tree.Find(old.project);
  if (!source) { move(); return; }
  std::string details = tree.Path(old.project) + " → " + tree.Path(project);
  for (const auto& root : source->roots) details += "\n" + root.alias;
  dialogs.Show(app::strings::project_disconnect, details, app::strings::project_move, app::strings::cancel, move);
}

std::vector<MenuEntry> ChatDestinations(DialogHandle dialogs, Host host, std::string chat) {
  std::vector<MenuEntry> items;
  items.emplace_back(MenuItem(app::strings::project_unassigned, [=] { MoveChat(dialogs, host, chat, {}); }));
  const auto& tree = host->Projects();
  for (const auto& p : tree.nodes) if (!p.group)
    items.emplace_back(MenuItem(tree.Path(p.id), [=, id = p.id] { MoveChat(dialogs, host, chat, id); }));
  return items;
}

[[huxerui::composable]]
View ProjectActions(std::string id) {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto tasks = UseTaskScope();
  auto picker = UseService<FilePicker>();
  return Chip(id.empty() ? "+" : "…").With(anchor, Enabled{!host->busy}, Tooltip(app::strings::project_menu))
      .OnClick([=] {
    const auto& tree = host->Projects();
    const auto p = tree.Find(id);
    std::vector<MenuEntry> items;
    if (!p || p->group) {
      for (bool group : {true, false}) {
        auto title = group ? app::strings::new_group : app::strings::new_project;
        items.emplace_back(MenuItem(title, [=] {
          dialogs.Show([=](DialogContext d) {
            return EditName(d, title, "", [=](std::string name) {
              auto updated = host->Projects();
              if (updated.Add(id, name, group).empty()) return false;
              host->SaveProjects(std::move(updated));
              return true;
            });
          });
        }));
      }
    } else {
      items.emplace_back(MenuItem(app::strings::new_chat, [=] {
        workspace->compact_list = false;
        host->NewProjectChat(id);
      }));
      if (host->CanOpenFolder()) {
        items.emplace_back(MenuItem(app::strings::project_add, [=] { tasks.Launch(PickRoot(host, picker, id, {})); }));
        for (const auto& root : p->roots) {
          bool primary = root.id == p->roots.front().id;
          auto actions = RootActions(host, dialogs, id, root, primary, p->roots.size() == 1, [=] {
            tasks.Launch(PickRoot(host, picker, id, root.folder));
          });
          items.emplace_back(MenuItem((primary ? "★ " : "") + root.alias, std::move(actions)));
        }
      }
      items.emplace_back(MenuItem(app::strings::project_rules, [=] { dialogs.Show(RuleEditor, id); }));
    }
    if (p) {
      items.emplace_back(MenuItem(app::strings::rename, [=, name = p->name] {
        dialogs.Show([=](DialogContext d) {
          return EditName(d, app::strings::rename, name, [=](std::string value) {
            auto updated = host->Projects();
            if (auto node = updated.Find(id)) node->name = value;
            if (!updated.Valid()) return false;
            host->SaveProjects(std::move(updated));
            return true;
          });
        });
      }));
      auto move = [=](std::string parent) {
        auto updated = host->Projects();
        if (updated.Move(id, parent)) host->SaveProjects(std::move(updated));
      };
      std::vector<MenuEntry> destinations;
      destinations.emplace_back(MenuItem(app::strings::project_top, [=] { move({}); }));
      for (const auto& target : tree.nodes) if (target.group && target.id != id)
        destinations.emplace_back(MenuItem(tree.Path(target.id), [=, key = target.id] { move(key); }));
      items.emplace_back(MenuItem(app::strings::project_move, std::move(destinations)));
      for (int direction : {-1, 1})
        items.emplace_back(MenuItem(direction < 0 ? app::strings::project_up : app::strings::project_down, [=] {
          auto updated = host->Projects();
          if (updated.Shift(id, direction)) host->SaveProjects(std::move(updated));
        }));
      items.emplace_back(MenuItem(app::strings::project_remove, [=, group = p->group] {
        const auto& current = host->Projects();
        auto details = current.Path(id);
        for (const auto& child : current.nodes) if (child.parent == id) details += "\n" + child.name;
        if (auto node = current.Find(id); node && !group) {
          details += " · " + std::to_string(std::ranges::count_if(current.chats, [&](const auto& pair) {
            return pair.second.project == id;
          }));
          for (const auto& root : node->roots) details += "\n" + root.alias;
        }
        dialogs.Show(group ? app::strings::group_confirm : app::strings::project_confirm, details,
                     app::strings::project_remove, app::strings::cancel, [=] {
          auto updated = host->Projects();
          updated.Remove(id);
          host->SaveProjects(std::move(updated));
        });
      }));
    } else {
      items.emplace_back(MenuItem(app::strings::project_fold, [=] {
        auto updated = host->Projects();
        for (auto& node : updated.nodes) node.collapsed = true;
        updated.collapsed = true;
        host->SaveProjects(std::move(updated));
      }));
    }
    menu.Show(anchor, std::move(items));
  }).Key("project-actions-" + id);
}

[[huxerui::composable]]
View ProjectFolders() {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  const auto& tree = host->Projects();
  auto chat = host->active->value;
  auto member = tree.Of(chat);
  auto project = tree.Find(member.project);
  if (!project || project->roots.empty()) return View{};
  auto label = UseString(app::strings::project_choose);
  std::vector<MenuEntry> entries;
  for (const auto& root : project->roots) {
    const bool current = root.folder == member.current;
    if (current) label = root.alias;
    entries.emplace_back(MenuItem(root.alias, [=] {
      auto updated = host->Projects();
      if (updated.Of(chat).project == member.project) updated.chats.at(chat).current = root.folder;
      host->SaveProjects(std::move(updated));
    }).Checked(current));
  }
  entries.emplace_back(MenuItem(app::strings::rule_preview, [=] { dialogs.Show(Preview); }));
  return Chip(label + " ▾").With(anchor, Enabled{!host->busy}).OnClick([=] { menu.Show(anchor, entries); })
      .Key("select-folder");
}

} // namespace ariamist
