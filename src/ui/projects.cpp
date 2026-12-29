#include "ui/design.h"
#include "ui/workspace.h"
#include <app_resources.h>
#include <algorithm>
#include <set>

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
  actions.emplace_back(MenuItem(app::images::ic_edit, app::strings::project_alias, [=] {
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
  if (!primary) actions.emplace_back(MenuItem(app::images::ic_star, app::strings::project_primary, [=] {
    auto tree = host->Projects();
    if (auto p = tree.Find(id)) {
      auto it = std::ranges::find(p->roots, root.id, &ProjectRoot::id);
      if (it != p->roots.end()) std::rotate(p->roots.begin(), it, it + 1);
      host->SaveProjects(std::move(tree));
    }
  }));
  actions.emplace_back(MenuItem(app::images::ic_folder_open, app::strings::project_relocate, std::move(relocate)));
  if (!primary || last) actions.emplace_back(MenuItem(app::images::ic_window_close, app::strings::project_detach, [=] {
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

enum class FolderIssue { None, Overlap, Unavailable };

[[huxerui::composable]]
View ProjectFolderPicker(State<ProjectDraft> draft, State<FolderIssue> issue, State<bool> invalid) {
  auto picker = UseService<FilePicker>();
  auto tasks = UseTaskScope();
  auto hovering = UseState(false);
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  auto add = [draft, issue, invalid](const std::vector<FileReference>& entries) {
    auto updated = draft.Get();
    auto warning = FolderIssue::None;
    for (const auto& entry : entries) {
      const auto file = entry.AsFile();
      if (entry.Type() != FileType::Directory || !file) {
        warning = FolderIssue::Unavailable;
        continue;
      }
      const auto path = file->Path();
      if (std::ranges::any_of(updated.folders, [&](const auto& existing) {
            return WorkspaceAccess::PathsOverlap(existing, path);
          })) {
        warning = FolderIssue::Overlap;
        continue;
      }
      updated.SelectFolder(*file);
    }
    if (updated.folders.size() != draft->folders.size()) {
      draft = std::move(updated);
      invalid = false;
    }
    issue = warning;
  };
  const bool can_pick = picker && picker->CanOpenDirectories();
  auto pick = [picker, tasks, add] {
    tasks.Launch([picker, add]() -> Task<void> {
      if (auto selected = co_await picker->OpenDirectoryAsync()) add({*selected});
    });
  };
  const bool active = hovering.Get();
  return Column {
    Row {
      Text(active ? app::strings::project_folder_drop : app::strings::project_pick_folder, TextRole::Body)
          .With(Foreground(active ? colors.primary : colors.on_surface_variant)),
      can_pick ? Icon(app::images::ic_chevron_down, 12.0F, colors.on_surface) : View{},
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center), Enabled{can_pick},
           Padding(EdgeInsets::Symmetric(6.0F, 3.0F)), CornerRadius(theme.shapes.small),
           SurfaceHover(theme, theme.shapes.small))
        .OnClick(pick).Key("project-folder-picker"),
    can_pick ? Row {
      Icon(app::images::ic_folder_plus, 15.0F, colors.on_surface),
      Text(app::strings::project_folder_add, TextRole::Label).With(Foreground(colors.on_surface)),
    }.With(Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(11.0F, 4.0F)), Frame{.min_height = 26.0F},
           Background(colors.surface_container_highest), CornerRadius(16.0F), SurfaceHover(theme, 16.0F))
        .OnClick(pick).Key("project-folder-add") : View{},
  }.With(CrossAlign(CrossAxisAlignment::Center), MainAlign(MainAxisAlignment::Center),
         Spacing(8.0F), Padding(EdgeInsets::Symmetric(12.0F, 16.0F)), Frame{.min_height = 104.0F},
         Background(active ? WithAlpha(colors.primary, 0.08F) : Color::Transparent()),
         Border{active ? colors.primary : colors.outline, 1.0F}, CornerRadius(theme.shapes.large),
         FileDropTarget::Accepts({.entry_type = FileType::Directory}))
      .On<FileDropEvents::Entered>([hovering](const ExternalDropOffer&, const ExternalDropEvent&) { hovering = true; })
      .On<FileDropEvents::Exited>([hovering](const ExternalDropOffer&, const ExternalDropEvent&) { hovering = false; })
      .On<FileDropEvents::Dropped>([hovering, add](const std::vector<FileReference>& entries, const ExternalDropEvent&) {
        hovering = false;
        add(entries);
      })
      .On<FileDropEvents::Failed>([hovering, issue](const IoError&, const ExternalDropEvent&) {
        hovering = false;
        issue = FolderIssue::Unavailable;
      }).Key("project-folder-drop");
}

[[huxerui::composable]]
View ProjectFolderRow(std::string path, bool primary, std::function<void()> remove = {}) {
  const auto& theme = UseTheme();
  return Row {
    Icon(app::images::ic_grip, 14.0F, theme.colors.on_surface_variant)
        .With(Tooltip(app::strings::project_folder_reorder)),
    Icon(app::images::ic_folder, 16.0F, theme.colors.on_surface_variant),
    Column {
      Text(File(path).Name(), TextRole::Body).LineLimit(1).Overflow(TextOverflow::Ellipsis),
      Text(path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
          .With(Foreground(theme.colors.on_surface_variant)),
    }.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch), Tooltip(path)),
    primary ? Badge(app::strings::project_folder_primary, BadgeTone::Neutral) : View{},
    remove ? ActionIcon(app::images::ic_window_close, StringVariant::Format(app::strings::project_folder_remove, path),
                        remove, false, true, "project-folder-remove-" + path, 28.0F) : View{},
  }.With(Spacing(9.0F), Padding(EdgeInsets{.top = 6, .right = 6, .bottom = 6, .left = 12}),
         CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface_container_low),
         CornerRadius(theme.shapes.medium), PointerCursor(PointerCursorKind::Grab));
}

[[huxerui::composable]]
View TrustProjectFolders(DialogContext dialog, std::vector<std::string> additions, State<bool> reviewing,
                         std::function<void(const std::set<std::string>&)> save) {
  auto trusted = UseState(std::set<std::string>{});
  std::vector<View> fields{DialogHeader(app::strings::project_folders_trust, app::strings::project_folders_hint)};
  for (const auto& path : additions) {
    fields.push_back(Checkbox(path, trusted->contains(path))
        .OnChanged([trusted, path](bool checked) {
          trusted.Update([&](auto& selected) {
            if (checked) selected.insert(path);
            else selected.erase(path);
          });
        }).Key("project-trust-" + path));
  }
  return DialogFrame(DialogSize::Wide, std::move(fields), Row {
    Spacer(),
    SecondaryButton(app::strings::project_folders_back, [reviewing] { reviewing = false; }),
    Button(app::strings::save).OnClick([=] {
      const auto selected = trusted.Get();
      dialog.Dismiss();
      save(selected);
    }).Key("project-folders-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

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
View ProjectDialog(DialogContext dialog, std::string parent, std::string id, ProjectDraft initial) {
  auto host = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto draft = UseState(initial);
  auto reviewing = UseState(false);
  auto issue = UseState(FolderIssue::None);
  auto invalid = UseState(false);
  const bool can_attach = host->CanOpenFolder();
  std::vector<std::string> additions;
  for (const auto& path : draft->folders)
    if (std::ranges::find(initial.folders, path) == initial.folders.end()) additions.push_back(path);
  auto save = [host, parent, id, project = draft.Get()](const std::set<std::string>& trusted) {
    std::vector<ProjectFolder> folders;
    for (const auto& path : project.folders) folders.push_back({path, trusted.contains(path)});
    if (id.empty()) host->CreateProject(parent, project.name.text, std::move(folders));
    else host->EditProject(id, project.name.text, std::move(folders));
  };
  if (reviewing.Get()) return TrustProjectFolders(dialog, additions, reviewing, save);
  std::vector<View> fields{
    DialogHeader(id.empty() ? app::strings::new_project : app::strings::edit_project),
    TextField(draft->name).Variant(TextFieldVariant::Outlined)
        .OnChanged([draft, invalid](const TextEditingValue& value) {
          draft.Update([&](ProjectDraft& current) { current.EditName(value); });
          invalid = false;
        }).Key("project-name"),
  };
  if (can_attach) {
    fields.push_back(Text(app::strings::project_source_folder, TextRole::Label));
    fields.push_back(ProjectFolderPicker(draft, issue, invalid));
    if (issue.Get() != FolderIssue::None) {
      fields.push_back(StatusBanner(BannerTone::Warning, issue.Get() == FolderIssue::Overlap
          ? app::strings::project_folder_overlap : app::strings::project_folder_drop_failed));
    }
    for (const auto& path : draft->folders) {
      const bool primary = draft->folders.size() > 1 && path == draft->folders.front();
      auto row = ProjectFolderRow(path, primary, [draft, path, issue] {
        draft.Update([&](ProjectDraft& current) { current.RemoveFolder(path); });
        issue = FolderIssue::None;
      });
      fields.push_back(FolderDropTarget(std::move(row), path, [path] {
        return ProjectFolderRow(path, false);
      }, draft).Key("project-folder-" + path));
    }
  }
  if (invalid.Get()) fields.push_back(StatusBanner(BannerTone::Error, app::strings::project_invalid));
  return DialogFrame(can_attach ? DialogSize::Wide : DialogSize::Compact, std::move(fields), Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick([=] {
      auto check = host->Projects();
      if (id.empty()) {
        invalid = check.Add(parent, draft->name.text, false).empty();
      } else {
        auto node = check.Find(id);
        if (!node || node->group) return;
        node->name = draft->name.text;
        invalid = !check.Valid();
      }
      if (invalid.Get()) return;
      if (!additions.empty() && draft->folders.size() > 1) {
        reviewing = true;
        return;
      }
      dialog.Dismiss();
      if (additions.empty()) {
        save({});
      } else {
        const auto chosen = additions.front();
        ShowTrustFolderDialog(dialogs, chosen, [save, chosen](bool trust) {
          if (trust) save({chosen});
          else save({});
        });
      }
    }).Key("project-save"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

void ShowNewNodeDialog(DialogHandle dialogs, std::shared_ptr<AgentAppState> host,
                       std::string parent, bool group) {
  if (!group) {
    dialogs.Show([parent = std::move(parent)](DialogContext d) {
      return ProjectDialog(d, parent, {}, {});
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

void MoveChat(DialogHandle dialogs, Host host, std::string chat, std::string project,
              std::string relative, bool after) {
  const auto& tree = host->Projects();
  auto old = tree.Of(chat);
  if (old.project == project && relative.empty()) return;
  auto move = [=] {
    auto updated = host->Projects();
    if (updated.Of(chat) != old) return;
    const auto& rows = host->sessions.Get();
    auto source = std::ranges::find_if(rows, [&](const auto& row) { return row.id.value == chat; });
    if (source == rows.end()) return;
    std::vector<std::string> siblings;
    for (const auto& row : rows) {
      if (row.lifecycle == source->lifecycle && updated.Of(row.id.value).project == project)
        siblings.push_back(row.id.value);
    }
    if (updated.PlaceChat(chat, project, std::move(siblings), relative, after))
      host->SaveProjects(std::move(updated));
  };
  auto source = tree.Find(old.project);
  if (!source || old.project == project) { move(); return; }
  std::string details = tree.Path(old.project);
  if (!project.empty()) details += " → " + tree.Path(project);
  for (const auto& root : source->roots) details += "\n" + root.alias;
  dialogs.Show(app::strings::project_disconnect, details, app::strings::project_move, app::strings::cancel, move);
}

std::vector<MenuEntry> ChatDestinations(DialogHandle dialogs, Host host, std::string chat) {
  std::vector<MenuEntry> items;
  items.emplace_back(MenuItem(app::images::ic_chat, app::strings::project_unassigned, [=] { MoveChat(dialogs, host, chat, {}); }));
  const auto& tree = host->Projects();
  for (const auto& p : tree.nodes) if (!p.group)
    items.emplace_back(MenuItem(app::images::ic_project, tree.Path(p.id), [=, id = p.id] { MoveChat(dialogs, host, chat, id); }));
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
        items.emplace_back(MenuItem(group ? app::images::ic_folder_plus : app::images::ic_project_plus, title, [=] {
          ShowNewNodeDialog(dialogs, host, id, group);
        }));
      }
    } else {
      items.emplace_back(MenuItem(app::images::ic_side_chat, app::strings::new_chat, [=] {
        workspace->ReturnToChat();
        host->NewProjectChat(id);
      }));
      items.emplace_back(MenuItem(app::images::ic_edit, app::strings::edit_project, [=] {
        const auto node = host->Projects().Find(id);
        if (!node) return;
        ProjectDraft initial{.name = TextEditingValue::FromText(node->name), .use_folder_name = false};
        for (const auto& root : node->roots) initial.folders.push_back(host->ProjectFolderPath(root));
        dialogs.Show([id, initial](DialogContext d) {
          return ProjectDialog(d, {}, id, initial);
        });
      }));
      if (host->CanOpenFolder()) {
        items.emplace_back(MenuItem(app::images::ic_folder_plus, app::strings::project_add, [=] {
          tasks.Launch(PickRoot(host, dialogs, picker, id, {}));
        }));
        for (const auto& root : p->roots) {
          bool primary = root.id == p->roots.front().id;
          auto actions = RootActions(host, dialogs, id, root, primary, p->roots.size() == 1, [=] {
            tasks.Launch(PickRoot(host, dialogs, picker, id, root.folder));
          });
          items.emplace_back(MenuItem(primary ? app::images::ic_star : app::images::ic_folder,
                                      root.alias, std::move(actions)));
        }
      }
      items.emplace_back(MenuItem(app::images::ic_file_text, app::strings::project_rules, [=] { dialogs.Show(RuleEditor, id); }));
    }
    if (p) {
      if (p->group) items.emplace_back(MenuItem(app::images::ic_edit, app::strings::rename, [=, name = p->name] {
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
      destinations.emplace_back(MenuItem(app::images::ic_arrow_up, app::strings::project_top, [=] { move({}); }));
      for (const auto& target : tree.nodes) if (target.group && target.id != id)
        destinations.emplace_back(MenuItem(app::images::ic_group, tree.Path(target.id), [=, key = target.id] { move(key); }));
      items.emplace_back(MenuItem(app::images::ic_move, app::strings::project_move, std::move(destinations)));
      for (int direction : {-1, 1})
        items.emplace_back(MenuItem(direction < 0 ? app::images::ic_arrow_up : app::images::ic_arrow_down,
                                    direction < 0 ? app::strings::project_up : app::strings::project_down, [=] {
          auto updated = host->Projects();
          if (updated.Shift(id, direction)) host->SaveProjects(std::move(updated));
        }));
      items.emplace_back(MenuItem(app::images::ic_trash, app::strings::project_remove, [=, group = p->group] {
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
        .icon = app::images::ic_folder, .label = root.alias,
        .checked = current,
        .on_click = [=] {
          auto updated = host->Projects();
          if (updated.Of(chat).project == member.project) updated.chats.at(chat).current = root.folder;
          host->SaveProjects(std::move(updated));
        },
    });
  }
  entries.push_back({.kind = CheckPopupEntry::Kind::Section});
  entries.push_back({.icon = app::images::ic_file_text, .label = app::strings::rule_preview, .on_click = [=] { dialogs.Show(Preview); }});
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
