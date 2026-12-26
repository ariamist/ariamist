#include "ui/design.h"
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
  return DialogFrame(DialogSize::Compact, {
    DialogHeader(title),
    TextField(name).Variant(TextFieldVariant::Outlined)
        .OnChanged([name](const TextEditingValue& v) { name = v; }).Key("project-name"),
    invalid ? StatusBanner(BannerTone::Error, app::strings::project_invalid) : View{},
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([=] {
      if (apply(name->text)) dialog.Dismiss();
      else invalid = true;
    }).Key("project-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

Task<void> PickRoot(Host host, DialogHandle dialogs, std::shared_ptr<FilePicker> picker,
              std::string project, std::string relocate) {
  if (!picker || !picker->CanOpenDirectories()) co_return;
  auto selected = co_await picker->OpenDirectoryAsync();
  if (!selected) co_return;
  auto file = selected->AsFile();
  if (file && selected->Type() == FileType::Directory) {
    const auto path = file->Path();
    ShowTrustFolderDialog(dialogs, path, [host, path, project, relocate](bool trust) {
      host->OpenFolder(path, project, relocate, trust);
    });
  } else {
    host->folder_unavailable = true;
  }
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
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(app::strings::rule_preview, app::strings::rule_hint),
    TextField(path).Variant(TextFieldVariant::Outlined).Label(app::strings::rule_targets)
        .OnChanged([path](const TextEditingValue& v) { path = v; }),
    SectionCard({
      Text(host->RulePreview(), TextRole::Label),
    }),
  }, Row {
    SecondaryButton(app::strings::rule_preview, [=] { host->PreviewRules(path->text); }, !host->busy),
    Spacer(),
    Button(app::strings::done).OnClick([=] { dialog.Dismiss(); }),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}
} // namespace

[[huxerui::composable]]
View RulePreviewDialog(DialogContext dialog) {
  return Preview(dialog);
}

namespace {

[[huxerui::composable]]
View TrustFolderDialog(DialogContext d, std::string path, std::function<void(bool trusted)> on_decide) {
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(app::strings::trust_folder_title),
    Text(StringVariant::Format(app::strings::trust_folder_message, path), TextRole::Body)
        .With(Foreground(UseTheme().colors.on_surface_variant)),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::trust_folder_deny, [d, on_decide] {
      d.Dismiss();
      if (on_decide) on_decide(false);
    }),
    Button(app::strings::trust_folder_allow).OnClick([d, on_decide] {
      d.Dismiss();
      if (on_decide) on_decide(true);
    }).Key("trust-folder-allow"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

} // namespace

void ShowTrustFolderDialog(DialogHandle dialogs,
                           std::string path,
                           std::function<void(bool trusted)> on_decide) {
  dialogs.Show([path = std::move(path), on_decide = std::move(on_decide)](DialogContext d) {
    return TrustFolderDialog(d, path, on_decide);
  });
}

[[huxerui::composable]]
View NewProjectDialog(DialogContext dialog, std::string parent) {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto picker = UseService<FilePicker>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  auto draft = UseState(ProjectDraft{});
  auto invalid = UseState(false);
  const bool can_pick = host->CanOpenFolder() && picker && picker->CanOpenDirectories();
  std::vector<View> fields{
    DialogHeader(app::strings::new_project),
    TextField(draft->name).Variant(TextFieldVariant::Outlined)
        .OnChanged([draft, invalid](const TextEditingValue& value) {
          draft.Update([&](ProjectDraft& current) { current.EditName(value); });
          invalid = false;
        }).Key("project-name"),
  };
  if (can_pick) {
    fields.push_back(Row {
      Icon(app::images::ic_folder, 14.0F, theme.colors.on_surface_variant),
      Text(draft->folder_path.empty() ? StringVariant(app::strings::project_pick_folder)
                                      : StringVariant(draft->folder_path), TextRole::Label)
          .LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
          .With(Grow(), Foreground(draft->folder_path.empty() ? theme.colors.on_surface_variant : theme.colors.on_surface)),
      SecondaryButton(app::strings::project_add, [picker, tasks, draft, invalid] {
        tasks.Launch([picker, draft, invalid]() -> Task<void> {
          auto selected = co_await picker->OpenDirectoryAsync();
          if (!selected || selected->Type() != FileType::Directory) co_return;
          if (auto file = selected->AsFile()) {
            draft.Update([&](ProjectDraft& current) { current.SelectFolder(*file); });
            invalid = false;
          }
        });
      }),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
  }
  if (invalid.Get()) fields.push_back(StatusBanner(BannerTone::Error, app::strings::project_invalid));
  return DialogFrame(DialogSize::Compact, std::move(fields), Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([=] {
      auto check = host->Projects();
      const auto project_name = draft->name.text;
      if (check.Add(parent, project_name, false).empty()) {
        invalid = true;
        return;
      }
      const auto chosen = draft->folder_path;
      dialog.Dismiss();
      if (chosen.empty()) {
        host->CreateProject(parent, project_name);
      } else {
        ShowTrustFolderDialog(dialogs, chosen, [host, parent, project_name, chosen](bool trust) {
          host->CreateProject(parent, project_name, chosen, trust);
        });
      }
    }).Key("project-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

void ShowNewNodeDialog(DialogHandle dialogs, std::shared_ptr<AgentAppState> host,
                       std::string parent, bool group) {
  if (!group) {
    dialogs.Show([parent = std::move(parent)](DialogContext d) {
      return NewProjectDialog(d, parent);
    });
    return;
  }
  dialogs.Show([=](DialogContext d) {
    return EditName(d, app::strings::new_group, "", [=](std::string name) {
      auto updated = host->Projects();
      if (updated.Add(parent, name, true).empty()) return false;
      host->SaveProjects(std::move(updated));
      return true;
    });
  });
}

[[huxerui::composable]]
View RuleEditor(DialogContext dialog, std::string id) {
  auto host = UseService<AgentAppState>();
  const auto& tree = host->Projects();
  auto p = tree.Find(id);
  auto rules = UseState(TextEditingValue::FromText(p ? p->rules : tree.rules));
  const auto& theme = UseTheme();
  return DialogFrame(DialogSize::Wide, {
    DialogHeader(id.empty() ? app::strings::user_rules : app::strings::project_rules),
    TextField(rules).Variant(TextFieldVariant::Outlined).LineLimits(TextFieldLineLimits::MultiLine(5, 12))
        .OnChanged([rules](const TextEditingValue& v) { rules = v; }).Key("project-instructions"),
    Row {
      Spacer(),
      Badge(std::to_string(rules->text.size()) + " / 16384 B",
            rules->text.size() > 16384 ? BadgeTone::Danger : BadgeTone::Neutral),
    },
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [=] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([=] {
      auto updated = host->Projects();
      if (id.empty()) updated.rules = rules->text;
      else if (auto node = updated.Find(id)) node->rules = rules->text;
      host->SaveProjects(std::move(updated));
      dialog.Dismiss();
    }).With(Enabled{rules->text.size() <= 16384 && !host->busy}),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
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
  const auto& theme = UseTheme();
  const float btn_size = UseCompactWorkspace() ? 40.0F : 22.0F;
  return Row {
    Icon(app::images::ic_more, 14.0F, theme.colors.on_surface_variant),
  }.With(anchor, MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
         Frame{.width = btn_size, .height = btn_size},
         CornerRadius(btn_size * 0.5F), CircleHover(theme),
         Enabled{!host->busy},
         Semantics{
             .role = SemanticRole::Button,
             .label = app::strings::project_menu,
             .identifier = "project-menu-" + id,
             .descendants = SemanticDescendantPolicy::Exclude,
         },
         Tooltip(app::strings::project_menu))
      .OnClick([=] {
    const auto& tree = host->Projects();
    const auto p = tree.Find(id);
    std::vector<MenuEntry> items;
    if (p->group) {
      for (bool group : {true, false}) {
        auto title = group ? app::strings::new_group : app::strings::new_project;
        items.emplace_back(MenuItem(title, [=] {
          ShowNewNodeDialog(dialogs, host, id, group);
        }));
      }
    } else {
      items.emplace_back(MenuItem(app::strings::new_chat, [=] {
        workspace->show_settings = false;
        workspace->compact_pane = CompactPane::Chat;
        host->NewProjectChat(id);
      }));
      if (host->CanOpenFolder()) {
        items.emplace_back(MenuItem(app::strings::project_add, [=] { tasks.Launch(PickRoot(host, dialogs, picker, id, {})); }));
        for (const auto& root : p->roots) {
          bool primary = root.id == p->roots.front().id;
          auto actions = RootActions(host, dialogs, id, root, primary, p->roots.size() == 1, [=] {
            tasks.Launch(PickRoot(host, dialogs, picker, id, root.folder));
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
    }
    menu.Show(anchor, std::move(items));
  }).Key("project-actions-" + id);
}

[[huxerui::composable]]
View ProjectFolders() {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  const auto& tree = host->Projects();
  auto chat = host->active->value;
  auto member = tree.Of(chat);
  auto project = tree.Find(member.project);
  if (!project || project->roots.empty()) return View{};
  auto label = UseString(app::strings::project_choose);
  std::vector<CheckPopupEntry> entries;
  for (const auto& root : project->roots) {
    const bool current = root.folder == member.current;
    if (current) label = root.alias;
    entries.push_back({
        .label = root.alias,
        .checked = current,
        .on_click = [=] {
          auto updated = host->Projects();
          if (updated.Of(chat).project == member.project) updated.chats.at(chat).current = root.folder;
          host->SaveProjects(std::move(updated));
        },
    });
  }
  entries.push_back({.kind = CheckPopupEntry::Kind::Section});
  entries.push_back({.label = app::strings::rule_preview, .on_click = [=] { dialogs.Show(Preview); }});
  const auto& theme = UseTheme();
  return Row {
    Icon(app::images::ic_folder, 13.0F, theme.colors.on_surface_variant),
    Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(Foreground(theme.colors.on_surface)),
    Icon(app::images::ic_chevron_down, 11.0F, theme.colors.on_surface_variant),
  }.With(anchor, Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
         Padding(EdgeInsets::Symmetric(7.0F, 4.0F)), Frame{.min_height = 24.0F},
         Background(theme.colors.surface_container),
         Border{theme.colors.outline, 1.0F},
         CornerRadius(theme.shapes.small), Enabled{!host->busy})
      .OnClick([=] { ShowCheckPopup(popup, anchor, entries); })
      .Key("select-folder");
}

} // namespace ariamist
