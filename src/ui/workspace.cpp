#include <app_resources.h>
#include <utility>
#include <algorithm>
#include <cctype>
#include <set>
#include "ui/design.h"
#include "ui/shell.h"
#include "ui/side_chats.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
import ariamist.mcp;
#else
#include "agent/runtime.h"
#include "mcp/catalog.h"
#endif
#if ARIAMIST_HAS_PLUGINS
#include "plugins/plugins.h"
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
  return DialogFrame(DialogSize::Compact, {
    DialogHeader(app::strings::rename_chat),
    TextField(name).Variant(TextFieldVariant::Outlined).Label(app::strings::title)
        .OnChanged([name](const TextEditingValue& value) { name = value; })
        .OnSubmitted([tasks, save] { tasks.Post(save); }).Key("rename-title"),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick(save).With(Enabled{!name->text.empty()}),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

// Keep the action slots mounted so hovering never moves the label or a menu anchor.
struct SidebarRowActions {
  State<bool> hovered;
  State<bool> focused;
  bool touch;

  auto TrackHover() const {
    return [hovered = hovered](const HoverEvent& event) {
      hovered = event.type != HoverEventType::Leave;
    };
  }

  Opacity Visibility() const {
    return Opacity(touch || hovered.Get() || focused.Get() ? 1.0F : 0.0F);
  }

  View Action(View button) const {
    // Mouse-opened menus must not restore keyboard focus to an otherwise hidden action.
    return std::move(button).With(Focusable{}, PreventFocusChange{}, Visibility())
        .On<ViewEvents::FocusChanged>([focused = focused](bool active) { focused = active; });
  }
};

constexpr bool ShowSidebarActionsByDefault([[maybe_unused]] bool compact) {
#if ARIAMIST_DESKTOP
  return false;
#elif defined(__EMSCRIPTEN__)
  return compact;
#else
  return true;
#endif
}

std::vector<MenuEntry> ChatMenuItems(std::shared_ptr<AgentAppState> state, DialogHandle dialog,
                                     const kit::SessionSummary& row, const std::string& title) {
  const bool archived = row.lifecycle == kit::SessionLifecycle::Archived;
  return {
    MenuItem(app::images::ic_edit, app::strings::rename, [dialog, row] {
      dialog.Show([row](DialogContext context) { return RenameDialog(context, row); });
    }),
    MenuItem(archived ? app::images::ic_undo : app::images::ic_archive,
             archived ? app::strings::unarchive : app::strings::archive, [state, row, archived] {
      if (archived) state->Update(row, kit::UnarchiveSession{});
      else state->Update(row, kit::ArchiveSession{});
    }),
    MenuItem(app::images::ic_move, app::strings::project_move, ChatDestinations(dialog, state, row.id.value)),
    MenuSection{},
    MenuItem(app::images::ic_trash, app::strings::delete_action, [dialog, state, row, title] {
      dialog.Show(app::strings::delete_chat, title, app::strings::delete_action, app::strings::cancel,
                  [state, row] { state->Update(row, kit::DeleteSession{}); });
    }),
  };
}

void ShowRowMenu(MenuHandle menu, ViewHandle anchor, std::optional<Point> position, std::vector<MenuEntry> items) {
  if (items.empty()) return;
  if (position) menu.ShowAt(*position, std::move(items));
  else menu.Show(anchor, std::move(items));
}

[[huxerui::composable]]
View ChatRow(kit::SessionSummary row, float indent_left, std::optional<SidebarRowActions> actions = {}) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto dialog = UseDialog();
  const auto placeholder = UseString(app::strings::new_conversation);
  const bool compact = UseCompactWorkspace();
  const float button = compact ? 40.0F : 22.0F;
  const float padding = compact ? 12.0F : 6.0F;
  auto title = row.title_source == kit::SessionTitleSource::Placeholder ? placeholder : row.title;
  if (auto label = state->AgentLabel(row.agent); !label.empty()) title = label + " · " + title;
  if (row.queued_inputs) title = "(" + std::to_string(row.queued_inputs) + ") " + title;
  const bool archived = row.lifecycle == kit::SessionLifecycle::Archived;
  const bool selected = !workspace->show_cloud.Get() && row.id == state->active.Get();
  const auto& theme = UseTheme();
  const auto& colors = theme.colors;
  const bool hovered = !actions || actions->hovered.Get();
  const auto foreground = selected || hovered ? colors.on_surface : colors.on_surface_variant;
  auto label = Text(title, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
      .With(Grow(), Padding(EdgeInsets{.top = padding, .right = 7.0F, .bottom = padding, .left = 7.0F + indent_left}),
            Foreground(foreground), Indication{});
  auto surface = [&](View text, View button_view) {
    View surface = Row {
      std::move(text),
      std::move(button_view),
    }.With(CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets{.right = 2.0F}),
           CornerRadius(theme.shapes.small),
           Background(selected && actions ? Color::Transparent() : RowSurfaceColor(theme, selected, hovered)),
           SurfaceFocusPress(theme, theme.shapes.small));
    if (selected && actions) return std::move(surface).LayoutValue<SelectedRow>(row.id.value);
    return surface;
  };
  if (!actions) return surface(std::move(label), {});
  auto show_menu = [=](std::optional<Point> position) {
    if (state->busy) return;
    ShowRowMenu(menu, anchor, position, ChatMenuItems(state, dialog, row, title));
  };
  auto more = Row {
    Icon(app::images::ic_more, 13.0F, foreground),
  }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
         Frame{.width = button, .height = button}, CornerRadius(button * 0.5F));
  return surface(
      std::move(label)
        .OnClick([state, workspace, row, archived] {
          workspace->ReturnToChat();
          if (archived) {
            state->Update(row, kit::UnarchiveSession{});
          } else {
            state->Open(row.id);
          }
        }).Key("open-" + row.id.value),
      actions->Action(std::move(more).With(anchor, CircleHover(theme))
        .OnClick([show_menu] { show_menu(std::nullopt); }).Key("actions-" + row.id.value)))
      .On<ViewEvents::ContextMenuRequested>(show_menu);
}

Task<void> PickFolderAsync(std::shared_ptr<FilePicker> picker, std::shared_ptr<AgentAppState> state,
                           std::shared_ptr<Workspace> workspace, DialogHandle dialogs,
                           std::optional<std::string> project) {
  const auto session = project ? std::optional{state->active.Get()} : std::nullopt;
  auto selected = co_await picker->OpenDirectoryAsync();
  if (!selected || (session && *session != state->active.Get())) co_return;
  auto file = selected->AsFile();
  if (!file || selected->Type() != FileType::Directory) {
    state->folder_unavailable = true;
    co_return;
  }
  const auto path = file->Path();
  ShowTrustFolderDialog(dialogs, path, [state, workspace, path, project, session](bool trust) {
    if (session && *session != state->active.Get()) return;
    workspace->ReturnToChat();
    state->OpenFolder(path, project.value_or(""), {}, trust, session);
  });
}

} // namespace

void LaunchPickFolder(std::shared_ptr<AgentAppState> host,
                      std::shared_ptr<Workspace> workspace,
                      std::shared_ptr<FilePicker> picker,
                      TaskScope tasks,
                      DialogHandle dialogs,
                      std::optional<std::string> project) {
  if (!picker || !picker->CanOpenDirectories() || host->busy) return;
  tasks.Launch(PickFolderAsync(std::move(picker), std::move(host), std::move(workspace), std::move(dialogs),
                               std::move(project)));
}

namespace {

} // namespace

[[huxerui::composable]]
std::optional<View> ToolFeedback() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.active_run || snapshot->tools.empty() || snapshot->runs.empty() ||
      snapshot->summary.id != state->active.Get()) return {};
  const auto& tool = snapshot->tools.back();
  if (tool.run != snapshot->runs.back().id) return {};
  const bool conflict = tool.state == kit::ToolCallState::Conflict;
  const bool undo = tool.state == kit::ToolCallState::Succeeded && tool.effects.size() == 1 &&
                    tool.effects.front().undo.has_value();
  if (!conflict && !undo) return {};
  auto folder = state->Folder();
  auto draft = workspace->drafts[state->active->value].text;
  auto prompt = UseString(app::strings::request_preview);
  if (undo) {
    if (!folder) return {};
    const auto prefix = folder->id.value + "/";
    const auto& target = tool.effects.front().resource.value;
    if (!target.starts_with(prefix)) return {};
    prompt = UseString(app::strings::request_revert) + " " + target.substr(prefix.size()) + " · call_id " + tool.id.value;
  }
  return StatusBannerView(undo ? BannerTone::Success : BannerTone::Warning, Row {
    Text(undo ? app::strings::change_applied : app::strings::change_conflict, TextRole::Label).With(Grow()),
    CompactPillButton(undo ? app::strings::draft_revert : app::strings::draft_preview, [draft, prompt] {
      if (draft->text.empty()) draft = TextEditingValue::FromText(prompt);
    }, std::nullopt, false, folder && folder->granted && draft->text.empty(), "draft-review"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

StringResource ToolModelHint(const AgentAppState& state) {
  if (state.MissingSelection()) return app::strings::choose_model;
  if (state.MissingKey()) return app::strings::provider_key_needed;
  return app::strings::select_tool_model;
}

[[huxerui::composable]]
View FolderReadButton() {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto folder = state->Folder();
  if (!folder) return View{};
  auto label = state->Describe(folder->model) + " (" + folder->endpoint + ")";
  const bool can_revoke = folder->granted || folder->other_grant;
  return CompactPillButton(
      folder->other_grant ? app::strings::revoke_other_folder
                          : folder->granted ? app::strings::revoke_folder : app::strings::allow_folder,
      [=] {
        if (can_revoke) state->SetFolderRead(*folder, false);
        else dialog.Show(app::strings::allow_folder_title,
            StringVariant::Format(app::strings::allow_folder_message, label, folder->path),
            app::strings::allow_folder, app::strings::cancel,
            [state, folder] { state->SetFolderRead(*folder, true); });
      },
      folder->granted ? app::images::ic_unlock : app::images::ic_lock,
      can_revoke,
      !state->busy && (can_revoke || folder->supported),
      "folder-read")
      .With(Tooltip(folder->supported ? app::strings::allow_folder_title : ToolModelHint(*state)));
}

[[huxerui::composable]]
View FolderBar() {
  auto state = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto folder = state->Folder();
  const auto& theme = UseTheme();
  if (!folder) {
    const auto project_id = state->Projects().Of(state->active->value).project;
    auto node = project_id.empty() ? nullptr : state->Projects().Find(project_id);
    if (!node || node->roots.empty()) return View{};
    return Column {
      Row {
        ProjectFolders(),
        Spacer(),
      }.With(Padding(EdgeInsets::Symmetric(10.0F, 5.0F)), Spacing(8.0F),
             CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface)),
      Divider(),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  }
  if (folder->path.empty() || !state->CanOpenFolder()) {
    return Column {
      Row {
        ProjectFolders(),
        Icon(app::images::ic_warning, 13.0F, Color::Rgb(217, 119, 6)),
        Text(app::strings::folder_disconnected, TextRole::Label)
            .With(Grow(), Foreground(theme.colors.on_surface_variant)),
      }.With(Spacing(8.0F), Padding(EdgeInsets::Symmetric(10.0F, 5.0F)),
             CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface)),
      Divider(),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  }
  auto affected = folder->path + "\n" + UseString(app::strings::project_affected);
  for (const auto& node : state->Projects().nodes)
    for (const auto& root : node.roots) if (root.folder == folder->id.value) affected += "\n" + state->Projects().Path(node.id);
  return Column {
    Row {
      ProjectFolders(),
      Icon(app::images::ic_folder, 13.0F, theme.colors.on_surface_variant),
      Text(folder->path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Foreground(theme.colors.on_surface_variant), Tooltip(folder->path)).Key("folder-path"),
      folder->granted ? EditHistory() : View{},
      FolderReadButton(),
      ActionIcon(app::images::ic_trash, app::strings::forget_folder, [=] {
        dialog.Show(app::strings::forget_folder_title, StringVariant::Format(app::strings::forget_folder_message, affected),
                    app::strings::forget_folder, app::strings::cancel, [state, folder] { state->ForgetFolder(*folder); });
      }, false, !state->busy, "forget-folder", 26.0F),
    }.With(Spacing(6.0F), Padding(EdgeInsets::Symmetric(10.0F, 5.0F)),
           CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface)),
    Divider(),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

namespace {
enum class DropRow { Chat, ChatList, Project, Group, Projects, Folder };

struct DragItem {
  std::string id;
  DropRow kind;
  State<bool> over_target;
};

enum class Placement { None, Before, After, Inside };

// Paint a non-layout insertion line so hovering never shifts the drop target.
struct DropMark {
  class Extension;
  std::shared_ptr<Size> size;
  Placement edge;
  Color color;
};

class DropMark::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const DropMark& mark) : mark_(mark) {}
  void Update(ViewNode&, const DropMark& mark) {
    if (mark_.edge != mark.edge || mark_.color != mark.color) InvalidatePaint();
    mark_ = mark;
  }
  PaintInvalidation PrepareGeometry(ViewNode& node, TextMeasurer&) override {
    *mark_.size = node.LayoutSize();
    return PaintInvalidation::None;
  }
  void PaintAboveContent(const ViewNode& node, PaintContext& paint) const override {
    if (mark_.edge == Placement::None) return;
    const auto size = node.LayoutSize();
    if (mark_.edge == Placement::Inside) {
      paint.DrawRect({0, 0, size.width, size.height}, WithAlpha(mark_.color, 0.16F), CornerRadii{6.0F});
    } else {
      const float y = mark_.edge == Placement::Before ? 0.0F : size.height - 2;
      paint.DrawRect({2, y, std::max(0.0F, size.width - 4), 2}, mark_.color);
    }
  }
private:
  DropMark mark_;
};

[[huxerui::composable]]
View DragDropRow(View content, DropRow kind, std::string id, std::function<View()> preview,
                 std::function<bool(const DragItem&)> accepts, std::function<void(const DragItem&, Placement)> drop) {
  auto size = UseState(std::make_shared<Size>()).Get();
  auto mark = UseState(Placement::None);
  auto row = content;
  if (preview) {
    auto dragging = UseState(false);
    auto over_target = UseState(false);
    DragGesture gesture;
    if (UseCompactWorkspace()) gesture.minimum_press_duration = std::chrono::milliseconds(350);
    const auto& theme = UseTheme();
    const auto preview_key = kind == DropRow::Chat ? "chat-drag-preview" :
                             kind == DropRow::Folder ? "folder-drag-preview" : "project-drag-preview";
    auto replica = [size, preview, preview_key, over_target, background = theme.colors.background, radius = theme.shapes.small] {
      // A vertical drag can cover the entire insertion line.
      return Column {preview()}.With(CrossAlign(CrossAxisAlignment::Stretch),
          Frame{.width = size->width, .height = size->height}, Background(background), CornerRadius(radius),
          Opacity(over_target.Get() ? 0.74F : 1.0F))
          .Key(preview_key);
    };
    row = std::move(row).With(DragSource(DragItem{id, kind, over_target}, replica, gesture),
                              Opacity(dragging.Get() ? 0.32F : 1.0F))
        .On<DragSourceEvents::Started>([dragging](const DragEvent&) { dragging = true; })
        .On<DragSourceEvents::Ended>([dragging](const DragDropResult&) { dragging = false; })
        .On<DragSourceEvents::Canceled>([dragging](const DragEvent&) { dragging = false; });
  }
  const auto placement = [size, kind](const DragItem& item, const DropEvent& event) {
    if (kind == DropRow::Projects || (item.kind == DropRow::Chat && kind != DropRow::Chat)) return Placement::Inside;
    const auto y = event.position.y;
    const auto height = size->height;
    if (kind == DropRow::Group && y >= height * 0.3F && y < height * 0.7F) return Placement::Inside;
    return y < height * 0.5F ? Placement::Before : Placement::After;
  };
  const auto highlight = [mark, placement](const DragItem& item, const DropEvent& event) {
    const auto next = placement(item, event);
    if (mark.Get() != next) mark = next;
  };
  return std::move(row).With(
      DropMark{size, mark.Get(), UseTheme().colors.primary},
      DropTarget::Accepts<DragItem>(accepts)
  ).On<DropEvents<DragItem>::Entered>([highlight](const DragItem& item, const DropEvent& event) {
      item.over_target = true;
      highlight(item, event);
    })
   .On<DropEvents<DragItem>::Moved>(highlight)
   .On<DropEvents<DragItem>::Exited>([mark](const DragItem& item, const DropEvent&) {
      item.over_target = false;
      mark = Placement::None;
    })
   .On<DropEvents<DragItem>::Dropped>([=](const DragItem& item, const DropEvent& event) {
      item.over_target = false;
      mark = Placement::None;
      drop(item, placement(item, event));
    });
}

[[huxerui::composable]]
View SidebarDropTarget(View content, DropRow kind, std::string id,
                       std::function<View()> preview = {}, std::string chat_project = {}) {
  const auto host = UseService<AgentAppState>();
  const auto dialogs = UseDialog();
  auto accepts = [host, kind, id](const DragItem& item) {
    if (host->busy || item.kind == DropRow::Folder) return false;
    const auto& tree = host->Projects();
    if (item.kind == DropRow::Chat) {
      if (kind == DropRow::Chat) return item.id != id;
      return (kind == DropRow::Project || kind == DropRow::ChatList) && tree.Of(item.id).project != id;
    }
    if (kind == DropRow::Projects) return tree.CanMove(item.id, {});
    if (kind != DropRow::Group && kind != DropRow::Project) return false;
    auto target = tree.Find(id);
    return target && item.id != id && tree.CanMove(item.id, target->parent);
  };
  auto drop = [=](const DragItem& item, Placement where) {
    if (item.kind == DropRow::Chat) {
      if (kind == DropRow::Chat) MoveChat(dialogs, host, item.id, chat_project, id, where == Placement::After);
      else MoveChat(dialogs, host, item.id, id);
      return;
    }
    auto tree = host->Projects();
    if (where == Placement::Inside) {
      if (!tree.Move(item.id, id)) return;
      if (auto group = tree.Find(id)) group->collapsed = false;
    } else if (!tree.PlaceNode(item.id, id, where == Placement::After)) {
      return;
    }
    host->SaveProjects(std::move(tree));
  };
  return DragDropRow(content, kind, id, preview, accepts, drop);
}

struct Branch {
  enum class Kind { Node, Chat, More, SectionProjects, SectionChats, EmptyHint };
  Kind kind = Kind::Node;
  std::string id, name;
  int depth = 0;
  std::size_t count = 0;
  std::optional<kit::SessionSummary> chat;
  bool expanded = false;
};

using Pages = std::map<std::string, int>;

std::string Lower(std::string text) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

struct SectionLabels {
  std::string projects;
  std::string chats;
  std::string projects_empty;
  std::string project_empty;
  std::string unassigned;
};

std::vector<Branch> Branches(const ProjectTree& tree, const AgentAppState::Rows& rows, bool archive,
                             const Pages& pages, const std::string& query, SidebarSort sort,
                             bool projects_collapsed, const SectionLabels& labels) {
  std::vector<Branch> result;
  const auto search = Lower(query);
  const bool flat = sort != SidebarSort::Tree;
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
    if (flat) {
      result.push_back({Branch::Kind::Chat, id, id.empty() ? labels.unassigned : tree.Path(id), 0, 0, row});
      if (result.size() == 50 && sort == SidebarSort::Recent) break;
    } else {
      grouped[id].push_back(&row);
      mark(id);
    }
  }
  if (flat) {
    if (sort == SidebarSort::Title) {
      std::sort(result.begin(), result.end(), [](const Branch& a, const Branch& b) {
        return Lower(a.chat ? a.chat->title : "") < Lower(b.chat ? b.chat->title : "");
      });
      if (result.size() > 50) result.resize(50);
    }
    return result;
  }

  for (auto& [id, group] : grouped) {
    if (!tree.chat_order.contains(id)) continue;
    std::map<std::string, const kit::SessionSummary*> by_id;
    std::vector<std::string> order;
    for (auto row : group) {
      by_id.emplace(row->id.value, row);
      order.push_back(row->id.value);
    }
    tree.OrderChats(id, order);
    for (std::size_t i = 0; i < order.size(); ++i) group[i] = by_id.at(order[i]);
  }

  std::map<std::string, std::vector<const ProjectNode*>> children;
  for (const auto& node : tree.nodes) children[node.parent].push_back(&node);

  // Precompute recursive chat counts for project/group badges so collapsed rows stay informative.
  std::map<std::string, std::size_t> counts;
  auto count_node = [&](auto&& self, const ProjectNode& node) -> std::size_t {
    std::size_t total = grouped[node.id].size();
    if (node.group) {
      for (const auto* child : children[node.id]) total += self(self, *child);
    }
    counts[node.id] = total;
    return total;
  };
  std::size_t total_project_chats = 0;
  for (const auto* root : children[""]) total_project_chats += count_node(count_node, *root);

  auto push_chats = [&](const std::string& id, int depth) {
    int limit = pages.contains(id) ? pages.at(id) : 50;
    for (auto row : grouped[id]) {
      if (search.empty() && limit-- == 0) {
        result.push_back({Branch::Kind::More, id, "", depth});
        break;
      }
      result.push_back({Branch::Kind::Chat, id, search.empty() ? "" : tree.Path(id), depth, 0, *row});
    }
  };

  // Top-level Section 1: 项目 (Projects & Project Groups)
  const bool show_projects_section = search.empty() || !hits.empty();
  if (show_projects_section) {
    const bool projects_expanded = !projects_collapsed || !search.empty();
    const std::size_t project_badge = total_project_chats > 0 ? total_project_chats : 0;
    result.push_back({Branch::Kind::SectionProjects, "", labels.projects, 0, project_badge, {}, projects_expanded});
    if (projects_expanded) {
      if (tree.nodes.empty()) {
        if (search.empty()) {
          result.push_back({Branch::Kind::EmptyHint, "__projects_empty__", labels.projects_empty, 0});
        }
      } else {
        std::vector<std::pair<const ProjectNode*, int>> stack;
        auto push = [&](const std::string& id, int depth) {
          for (auto p = children[id].rbegin(); p != children[id].rend(); ++p)
            if (search.empty() || hits.contains((*p)->id)) stack.emplace_back(*p, depth);
        };
        push({}, 0);
        while (!stack.empty()) {
          auto [node, depth] = stack.back();
          stack.pop_back();
          const bool expanded = !node->collapsed || !search.empty();
          result.push_back({Branch::Kind::Node, node->id, node->name, depth, counts[node->id], {}, expanded});
          if (expanded) {
            if (node->group) {
              push(node->id, depth + 1);
            } else if (grouped[node->id].empty() && search.empty()) {
              result.push_back({Branch::Kind::EmptyHint, "__empty_" + node->id, labels.project_empty, depth + 1});
            } else {
              push_chats(node->id, depth + 1);
            }
          }
        }
      }
    }
  }

  // Top-level Section 2: 会话 (Standalone / Unassigned Conversations)
  const auto& standalone = grouped[""];
  const bool show_chats_section = search.empty() || !standalone.empty();
  if (show_chats_section) {
    const bool chats_expanded = !tree.collapsed || !search.empty();
    result.push_back({Branch::Kind::SectionChats, "", labels.chats, 0, standalone.size(), {}, chats_expanded});
    if (chats_expanded) {
      push_chats({}, 0);
    }
  }
  return result;
}

[[huxerui::composable]]
View CountBadge(std::size_t count) {
  const auto& theme = UseTheme();
  return Text(std::to_string(count), TextRole::Label)
      .With(Padding(EdgeInsets::Symmetric(5.0F, 1.0F)),
            Foreground(theme.colors.on_surface_variant),
            Background(theme.colors.surface_container_high),
            CornerRadius(8.0F));
}

[[huxerui::composable]]
View FilterButton(std::string key = "sidebar-filter") {
  auto workspace = UseService<Workspace>();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  const bool archive = workspace->sidebar_archive.Get();
  const auto sort = workspace->sidebar_sort.Get();
  const bool filtered = archive || sort != SidebarSort::Tree;
  return ActionIcon(app::images::ic_filter, app::strings::sidebar_filter, [workspace, popup, anchor, archive, sort] {
    ShowCheckPopup(popup, anchor, {
        {.icon = app::images::ic_chat, .label = app::strings::chats, .checked = !archive,
         .on_click = [workspace] { workspace->sidebar_archive = false; }},
        {.icon = app::images::ic_archive, .label = app::strings::archived, .checked = archive,
         .on_click = [workspace] { workspace->sidebar_archive = true; }},
        {.kind = CheckPopupEntry::Kind::Section},
        {.icon = app::images::ic_group, .label = app::strings::sidebar_sort_tree, .checked = sort == SidebarSort::Tree,
         .on_click = [workspace] { workspace->sidebar_sort = SidebarSort::Tree; }},
        {.icon = app::images::ic_clock, .label = app::strings::sidebar_sort_recent, .checked = sort == SidebarSort::Recent,
         .on_click = [workspace] { workspace->sidebar_sort = SidebarSort::Recent; }},
        {.icon = app::images::ic_list, .label = app::strings::sidebar_sort_title, .checked = sort == SidebarSort::Title,
         .on_click = [workspace] { workspace->sidebar_sort = SidebarSort::Title; }},
    });
  }, filtered, true, std::move(key), UseCompactWorkspace() ? 40.0F : 22.0F).With(anchor);
}

[[huxerui::composable]]
View BranchRow(Branch branch, State<Pages> pages) {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto tasks = UseTaskScope();
  auto picker = UseService<FilePicker>();
  const auto& theme = UseTheme();
  const bool compact = UseCompactWorkspace();
  const SidebarRowActions actions{UseState(false), UseState(false), ShowSidebarActionsByDefault(compact)};
  const float button = compact ? 40.0F : 22.0F;
  const float padding = compact ? 11.0F : 5.0F;
  auto id = branch.id;
  const float indent_left = std::min(branch.depth, 6) * 12.0F;
  auto indent = Padding(EdgeInsets{.left = indent_left});

  if (branch.kind == Branch::Kind::More) {
    return Row {
      SecondaryButton(app::strings::load_more, [=] {
        auto updated = pages.Get();
        updated[id] = (updated.contains(id) ? updated[id] : 50) + 50;
        pages = std::move(updated);
        host->LoadDirectory();
      }).With(Grow()),
    }.With(indent, Padding(EdgeInsets::Symmetric(2.0F, 2.0F))).Key("more-" + id);
  }

  if (branch.kind == Branch::Kind::EmptyHint) {
    View hint = Text(branch.name, TextRole::Label)
        .LineLimit(1).Overflow(TextOverflow::Ellipsis)
        .With(indent, Padding(EdgeInsets::Symmetric(8.0F, 4.0F)),
              Foreground(theme.colors.on_surface_variant))
        .Key("hint-" + id);
    if (id.starts_with("__empty_")) return SidebarDropTarget(std::move(hint), DropRow::ChatList, id.substr(8));
    return hint;
  }

  if (branch.kind == Branch::Kind::SectionProjects) {
    auto show_menu = [=](std::optional<Point> position) {
      if (host->busy) return;
      std::vector<MenuEntry> items;
      items.emplace_back(MenuItem(app::images::ic_project_plus, app::strings::new_project, [=] {
        ShowNewNodeDialog(dialogs, host, "", false);
      }));
      items.emplace_back(MenuItem(app::images::ic_folder_plus, app::strings::new_group, [=] {
        ShowNewNodeDialog(dialogs, host, "", true);
      }));
      if (host->CanOpenFolder()) {
        items.emplace_back(MenuSection{});
        items.emplace_back(MenuItem(app::images::ic_folder_open, app::strings::open_folder, [=] {
          LaunchPickFolder(host, workspace, picker, tasks, dialogs);
        }));
      }
      items.emplace_back(MenuSection{});
      items.emplace_back(MenuItem(app::images::ic_compact, app::strings::project_fold, [=] {
        auto updated = host->Projects();
        for (auto& node : updated.nodes) node.collapsed = true;
        updated.collapsed = true;
        workspace->projects_section_collapsed = true;
        host->SaveProjects(std::move(updated));
      }));
      ShowRowMenu(menu, anchor, position, std::move(items));
    };
    View row = Row {
      Row {
        Text(branch.name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
            .With(Foreground(actions.hovered.Get() ? theme.colors.on_surface : theme.colors.on_surface_variant)),
        branch.count > 0 ? CountBadge(branch.count) : View{},
        Icon(branch.expanded ? app::images::ic_chevron_down : app::images::ic_chevron_right, 11.0F,
             theme.colors.on_surface_variant)
            .With(actions.Visibility()),
        Spacer(),
      }.With(Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(5.0F, padding)), Grow(), Indication{})
          .OnClick([workspace] {
            workspace->projects_section_collapsed = !workspace->projects_section_collapsed.Get();
          }).Key("toggle-section-projects"),
      actions.Action(Row {
        Icon(app::images::ic_plus, 12.0F, theme.colors.on_surface_variant),
      }.With(anchor, MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
             Frame{.width = button, .height = button}, CornerRadius(button * 0.5F), CircleHover(theme),
             Enabled{!host->busy},
             Semantics{
                 .role = SemanticRole::Button,
                 .label = app::strings::sidebar_new_project_or_group,
                 .identifier = "sidebar-new-project",
                 .descendants = SemanticDescendantPolicy::Exclude,
             },
             Tooltip(app::strings::sidebar_new_project_or_group))
          .OnClick([show_menu] { show_menu(std::nullopt); }).Key("sidebar-new-project")),
      actions.Action(FilterButton()),
    }.With(CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets{.right = 2.0F}),
           CornerRadius(theme.shapes.small),
           Background(RowSurfaceColor(theme, false, actions.hovered.Get())),
           SurfaceFocusPress(theme, theme.shapes.small))
     .On<ViewEvents::ContextMenuRequested>(show_menu)
     .On<ViewEvents::Hover>(actions.TrackHover()).Key("section-projects");
    return Column {SidebarDropTarget(std::move(row), DropRow::Projects, {})}
        .With(CrossAlign(CrossAxisAlignment::Stretch), Padding(EdgeInsets{.top = 4.0F}));
  }

  if (branch.kind == Branch::Kind::SectionChats) {
    auto new_chat = [host, workspace] {
      workspace->ReturnToChat();
      host->NewChat();
    };
    View row = Row {
      Row {
        Text(branch.name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
            .With(Foreground(actions.hovered.Get() ? theme.colors.on_surface : theme.colors.on_surface_variant)),
        branch.count > 0 ? CountBadge(branch.count) : View{},
        Icon(branch.expanded ? app::images::ic_chevron_down : app::images::ic_chevron_right, 11.0F,
             theme.colors.on_surface_variant)
            .With(actions.Visibility()),
        Spacer(),
      }.With(Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(5.0F, padding)), Grow(), Indication{},
             Tooltip(app::strings::project_unassigned))
          .OnClick([=] {
            auto tree = host->Projects();
            tree.collapsed = !tree.collapsed;
            host->SaveProjects(std::move(tree));
            if (!branch.expanded && host->has_more) host->LoadDirectory();
          }).Key("toggle-"),
      actions.Action(ActionIcon(app::images::ic_plus, app::strings::new_chat, new_chat,
                                false, !host->busy, "sidebar-new-standalone-chat", button)),
    }.With(CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets{.right = 2.0F}),
           CornerRadius(theme.shapes.small),
           Background(RowSurfaceColor(theme, false, actions.hovered.Get())),
           SurfaceFocusPress(theme, theme.shapes.small))
     .On<ViewEvents::ContextMenuRequested>([host, menu, new_chat](Point point) {
       if (!host->busy) menu.ShowAt(point, {MenuItem(app::images::ic_side_chat, app::strings::new_chat, new_chat)});
     })
     .On<ViewEvents::Hover>(actions.TrackHover()).Key("branch-");
    return Column {SidebarDropTarget(std::move(row), DropRow::ChatList, {})}
        .With(CrossAlign(CrossAxisAlignment::Stretch), Padding(EdgeInsets{.top = 6.0F}));
  }

  if (branch.kind == Branch::Kind::Chat && branch.chat) {
    auto chat = branch.chat->id.value;
    View row = Column {
      branch.name.empty() ? View{} : Text(branch.name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Padding(EdgeInsets{.top = 2.0F, .left = 7.0F + indent_left}),
                Foreground(theme.colors.on_surface_variant), Tooltip(branch.name)),
      ChatRow(*branch.chat, indent_left, actions),
    }.With(CrossAlign(CrossAxisAlignment::Stretch))
        .On<ViewEvents::Hover>(actions.TrackHover()).Key("row-" + chat);
    if (workspace->sidebar_sort.Get() != SidebarSort::Tree) return row;
    return SidebarDropTarget(std::move(row), DropRow::Chat, chat, [session = *branch.chat, indent_left] {
      return ChatRow(session, indent_left);
    }, id);
  }

  auto p = host->Projects().Find(id);
  const bool is_group = p && p->group;
  const auto node_icon = is_group
      ? app::images::ic_group
      : (branch.expanded ? app::images::ic_folder_open : app::images::ic_folder);
  auto toggle = [=] {
    auto tree = host->Projects();
    if (auto node = tree.Find(id)) node->collapsed = !node->collapsed;
    host->SaveProjects(std::move(tree));
    if (!branch.expanded && host->has_more) host->LoadDirectory();
  };
  auto label = [node_icon, name = branch.name, count = branch.count, indent_left, padding](View chevron) {
    const auto& colors = UseTheme().colors;
    return Row {
      Icon(node_icon, 13.0F, colors.on_surface_variant),
      Text(name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Foreground(colors.on_surface)),
      count > 0 ? CountBadge(count) : View{},
      std::move(chevron),
      Spacer(),
    }.With(Spacing(5.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets{.top = padding, .right = 4.0F, .bottom = padding, .left = 5.0F + indent_left}));
  };
  auto chevron = is_group
      ? Icon(branch.expanded ? app::images::ic_chevron_down : app::images::ic_chevron_right, 11.0F,
             theme.colors.on_surface_variant).With(actions.Visibility())
      : View{};
  auto show_menu = [=](std::optional<Point> position) {
    if (host->busy) return;
    ShowRowMenu(menu, anchor, position, ProjectMenuItems(host, workspace, id, dialogs, tasks, picker));
  };
  auto more = Row {
    Icon(app::images::ic_more, 14.0F, theme.colors.on_surface_variant),
  }.With(anchor, MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
         Frame{.width = button, .height = button},
         CornerRadius(button * 0.5F), CircleHover(theme),
         Enabled{!host->busy},
         Semantics{
             .role = SemanticRole::Button,
             .label = app::strings::project_menu,
             .identifier = "project-menu-" + id,
             .descendants = SemanticDescendantPolicy::Exclude,
         },
         Tooltip(app::strings::project_menu))
      .OnClick([show_menu] { show_menu(std::nullopt); }).Key("project-actions-" + id);
  View row = Row {
    label(std::move(chevron)).With(Grow(), Indication{}, Tooltip(host->Projects().Path(id)))
        .OnClick(toggle).Key("toggle-" + id),
    (p && !is_group) ? actions.Action(ActionIcon(app::images::ic_plus, app::strings::new_chat, [host, workspace, id] {
      workspace->ReturnToChat();
      host->NewProjectChat(id);
    }, false, !host->busy, "project-new-chat-" + id, button)) : View{},
    p ? actions.Action(std::move(more)) : View{},
  }.With(CrossAlign(CrossAxisAlignment::Center),
         Padding(EdgeInsets{.right = 2.0F}),
         CornerRadius(theme.shapes.small),
         Background(RowSurfaceColor(theme, false, actions.hovered.Get())),
         SurfaceFocusPress(theme, theme.shapes.small))
   .On<ViewEvents::ContextMenuRequested>(show_menu)
   .On<ViewEvents::Hover>(actions.TrackHover()).Key("branch-" + id);
  return SidebarDropTarget(std::move(row), is_group ? DropRow::Group : DropRow::Project, id, [label] {
    const auto& theme = UseTheme();
    return label({}).With(Background(RowSurfaceColor(theme, false, true)), CornerRadius(theme.shapes.small));
  });
}

// Paint on the list itself so the fade never intercepts a click or a scroll.
struct SidebarFade {
  class Extension;
  ScrollController scroll;
  Color surface;
};

class SidebarFade::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const SidebarFade& value) : value_(value) {}

  void Update(ViewNode&, const SidebarFade& value) {
    if (value_.surface != value.surface) InvalidatePaint();
    value_ = value;
  }

  PaintInvalidation PrepareGeometry(ViewNode& node, TextMeasurer&) override {
    const auto metrics = value_.scroll.Metrics();
    const auto height = std::min({20.0F, node.Bounds().height, metrics.maximum_offset - metrics.offset});
    if (height == height_) return PaintInvalidation::None;
    height_ = height;
    return PaintInvalidation::Foreground;
  }

  void PaintAboveContent(const ViewNode& node, PaintContext& paint) const override {
    if (height_ <= 0.0F) return;
    const auto bounds = node.Bounds();
    const auto color = value_.surface;
    paint.DrawRect({0.0F, bounds.height - height_, bounds.width, height_}, LinearGradient{
        .start = {0.0F, 0.0F}, .end = {0.0F, 1.0F},
        .stops = {{0.0F, WithAlpha(color, 0.0F)}, {0.5F, WithAlpha(color, 0.32F)}, {1.0F, color}}});
  }

private:
  SidebarFade value_;
  float height_ = 0.0F;
};

[[huxerui::composable]]
View SidebarList() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto scroll = UseScrollController();
  auto pages = UseState(Pages{});
  const auto& theme = UseTheme();
  const auto& tree = state->Projects();
  const bool projects = !tree.nodes.empty();
  const bool archive = workspace->sidebar_archive.Get();
  const auto sort = workspace->sidebar_sort.Get();
  const SectionLabels labels{
      .projects = UseString(app::strings::sidebar_projects),
      .chats = UseString(app::strings::sidebar_chats),
      .projects_empty = UseString(app::strings::sidebar_projects_empty),
      .project_empty = UseString(app::strings::project_empty),
      .unassigned = UseString(app::strings::project_unassigned),
  };
  auto visible = Branches(tree, state->sessions.Get(), archive, pages.Get(), {},
                          sort, workspace->projects_section_collapsed.Get(), labels);
  const SidebarRowActions filter_actions{UseState(false), UseState(false), ShowSidebarActionsByDefault(UseCompactWorkspace())};
  View filter_header;
  if (sort != SidebarSort::Tree) {
    const auto mode_label = sort == SidebarSort::Recent ? app::strings::sidebar_sort_recent : app::strings::sidebar_sort_title;
    filter_header = Column {
      Row {
        Text(mode_label, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
        archive ? Badge(app::strings::archived, BadgeTone::Neutral) : View{},
        Spacer(),
        filter_actions.Action(FilterButton()),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(4.0F, 2.0F)))
          .On<ViewEvents::Hover>(filter_actions.TrackHover()),
      Divider(),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch));
  }
  return Column {
    std::move(filter_header),
    WithSlidingSelection(
        VirtualList(visible, [pages](const Branch& branch) { return BranchRow(branch, pages); })
            .Controller(scroll)
            .With(Grow(), SidebarFade{scroll, theme.colors.surface_container_low}, ScrollBar(), Spacing(2.0F)),
        theme),
    state->has_more ? SecondaryButton(app::strings::load_more, [state, projects, pages] {
      if (projects) state->LoadDirectory();
      else {
        auto updated = pages.Get();
        updated[""] = static_cast<int>(state->sessions->size()) + 50;
        pages = std::move(updated);
        state->LoadMore();
      }
    }) : View{},
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Spacing(8.0F));
}

[[huxerui::composable]]
View SearchField(State<TextEditingValue> query, std::function<void()> first_action, bool compact) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto field = TextField(query).Variant(TextFieldVariant::Outlined)
      .Placeholder(compact ? app::strings::search_dialog_title : app::strings::project_search)
      .LeadingIcon(app::images::ic_search)
      .OnChanged([query, state](const TextEditingValue& value) {
        query = value;
        if (!value.text.empty() && state->has_more) state->LoadDirectory();
      })
      .OnSubmitted([tasks, first_action] {
        if (first_action) tasks.Post(first_action);
      });
  if (!compact) return std::move(field).Key("project-search");
  field = std::move(field).Label(app::strings::search_dialog_title);
  if (!query->text.empty()) {
    field = std::move(field).TrailingIcon(app::images::ic_window_close, app::strings::clear_search)
        .OnTrailingIconClick([query] { query = TextEditingValue{}; });
  }
  auto style = UseEnvironment<TextFieldStyle>();
  style.label_placement = TextFieldLabelPlacement::Hidden;
  style.outlined.minimum_height = 40.0F;
  style.outlined.corner_radii = CornerRadii(20.0F);
  style.outlined.background = UseTheme().colors.surface;
  style.outlined.border = UseTheme().colors.outline;
  return Row {
    ProvideEnvironment(std::move(style), std::move(field).With(Grow()).Key("project-search")),
  }.With(CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View SessionSearch(std::optional<DialogContext> dialog) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  const auto& theme = UseTheme();
  const auto placeholder = UseString(app::strings::new_conversation);
  auto query = UseState(TextEditingValue{});
  auto input_focus = UseViewHandle();
  auto menu = UseMenu();
  auto dialogs = UseDialog();
  const bool modal = dialog.has_value();
  Lifecycle([input_focus, modal] {
    if (modal) input_focus.RequestFocus(true);
  }, modal);
  const auto needle = Lower(query->text);
  const auto& tree = state->Projects();
  const bool show_results = dialog || !needle.empty();
  const float result_padding = dialog ? 7.0F : 14.0F;
  std::vector<View> results;
  std::function<void()> first_action;

  // Match text inside the currently open conversation first when searching.
  if (!needle.empty()) {
    if (auto current = state->conversation.Get()) {
      if (auto snapshot = current->Snapshot()) {
        for (const auto& message : snapshot->messages) {
          for (const auto& block : message.blocks) {
            const auto* text = std::get_if<kit::TextBlock>(&block.body);
            if (!text || !Lower(text->text).contains(needle)) continue;
            const auto snippet = text->text.size() > 96 ? text->text.substr(0, 96) + "…" : text->text;
            auto open_current = [dialog, workspace] {
              if (dialog) dialog->Dismiss();
              workspace->LeaveProvider([workspace] {
                workspace->ReturnToChat();
              });
            };
            if (!first_action) first_action = open_current;
            results.push_back(Row {
              Icon(app::images::ic_file_text, 13.0F, theme.colors.on_surface_variant),
              Text(snippet, TextRole::Label).LineLimit(2).Overflow(TextOverflow::Ellipsis)
                  .With(Grow(), Foreground(theme.colors.on_surface)),
            }.With(Spacing(8.0F), Padding(EdgeInsets::Symmetric(10.0F, result_padding)),
                   CrossAlign(CrossAxisAlignment::Center),
                   CornerRadius(theme.shapes.small),
                   SurfaceHover(theme, theme.shapes.small))
                .OnClick(open_current).Key("search-content-" + message.ref.message.value));
            if (results.size() >= 3) break;
          }
          if (results.size() >= 3) break;
        }
      }
    }
  }

  std::size_t shown = 0;
  if (show_results) {
    for (const auto& row : state->sessions.Get()) {
      const auto title = row.title_source == kit::SessionTitleSource::Placeholder ? placeholder : row.title;
      const auto project_id = tree.Of(row.id.value).project;
      const auto path = project_id.empty() ? std::string{} : tree.Path(project_id);
      if (!needle.empty() && !Lower(title + " " + path).contains(needle)) continue;
      const bool archived = row.lifecycle == kit::SessionLifecycle::Archived;
      auto open = [dialog, state, workspace, row, archived] {
        if (dialog) dialog->Dismiss();
        workspace->LeaveProvider([workspace, state, row, archived] {
          workspace->ReturnToChat();
          if (archived) state->Update(row, kit::UnarchiveSession{});
          else state->Open(row.id);
        });
      };
      if (!first_action) first_action = open;
      results.push_back(Row {
        Column {
          Text(title, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
              .With(Foreground(theme.colors.on_surface)),
          !path.empty() ? Text(path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::StartEllipsis)
              .With(Foreground(theme.colors.on_surface_variant)) : View{},
        }.With(Grow(), Spacing(2.0F), CrossAlign(CrossAxisAlignment::Start)),
        archived ? Badge(app::strings::archived, BadgeTone::Neutral) : View{},
      }.With(Spacing(8.0F), Padding(EdgeInsets::Symmetric(10.0F, result_padding)),
             CrossAlign(CrossAxisAlignment::Center),
             CornerRadius(theme.shapes.small),
             SurfaceHover(theme, theme.shapes.small))
          .OnClick(open)
          .On<ViewEvents::ContextMenuRequested>([menu, dialogs, state, row, title](Point point) {
            if (!state->busy) menu.ShowAt(point, ChatMenuItems(state, dialogs, row, title));
          }).Key("open-" + row.id.value));
      if (++shown >= 30) break;
    }
  }

  if (show_results && results.empty()) {
    results.push_back(Text(app::strings::search_empty, TextRole::Label)
        .With(Padding(EdgeInsets::Symmetric(8.0F, 12.0F)), Foreground(theme.colors.on_surface_variant)));
  }

  if (!dialog) {
    View list = needle.empty() ? SidebarList() : ScrollView {
      Column(std::move(results)).With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(ScrollBar());
    return Column {
      CompactHeader(SearchField(query, first_action, true)),
      std::move(list).With(Grow(), Padding(EdgeInsets::Symmetric(8.0F, 0.0F))),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  }
  return DialogFrame(DialogSize::Wide, {
    DialogHeader(app::strings::search_dialog_title),
    SearchField(query, first_action, false).With(input_focus),
    ScrollView {
      Column(std::move(results)).With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(Frame{.max_height = 320.0F}, ScrollBar()),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::close, [dialog] { dialog->Dismiss(); }),
  });
}

} // namespace

View FolderDropTarget(View content, std::string path, std::function<View()> preview, State<ProjectDraft> draft) {
  return DragDropRow(std::move(content), DropRow::Folder, path, std::move(preview),
      [path](const DragItem& item) { return item.kind == DropRow::Folder && item.id != path; },
      [path, draft](const DragItem& item, Placement where) {
        draft.Update([&](ProjectDraft& current) {
          current.PlaceFolder(item.id, path, where == Placement::After);
        });
      });
}

[[huxerui::composable]]
View Sidebar() {
  auto workspace = UseService<Workspace>();
  const bool compact = UseCompactWorkspace();
  return Column {
    compact ? SessionSearch(std::nullopt).With(Grow()) : SidebarList().With(Grow(), Padding(8.0F)),
    Row {
      NavRow(app::images::ic_agents, app::strings::cloud_agent, [workspace] {
        workspace->compact_pane = CompactPane::Chat;
        workspace->show_cloud = true;
      }, true, "sidebar-ami", workspace->show_cloud.Get() ? RowSelection::Static : RowSelection::None).With(Grow()),
    }.With(Padding(EdgeInsets::Symmetric(8.0F, 0.0F))),
    Row {
      NavRow(app::images::ic_settings, app::strings::settings, [workspace] {
        workspace->compact_pane = CompactPane::Chat;
        workspace->show_settings = true;
      }, true, "sidebar-settings").With(Grow()),
    }.With(Padding(EdgeInsets{.top = compact ? 8.0F : 0.0F, .right = 8.0F, .bottom = 8.0F, .left = 8.0F})),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View SearchDialog(DialogContext dialog) {
  return SessionSearch(dialog);
}

[[huxerui::composable]]
View ComposerAddMenu() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto picker = UseService<FilePicker>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  auto tasks = UseTaskScope();
  auto img_failed = UseState(false);
  const auto& theme = UseTheme();
  const auto session_id = state->active->value;
  auto& draft = workspace->drafts[session_id];
  auto folder = state->Folder();
  auto chat = state->conversation.Get();
  const auto project_id = state->Projects().Of(session_id).project;
  auto node = project_id.empty() ? nullptr : state->Projects().Find(project_id);
  const bool has_roots = node && !node->roots.empty();
  const bool can_skill = !state->UsingPreset() && (state->PersonalSkillDirectory() || (folder && folder->granted));
  const bool can_image = state->CanUseImages() && picker;
  const bool can_folder = state->CanOpenFolder();
  const bool can_history = folder && folder->granted && chat;
  const bool can_rules = folder || has_roots;
  const bool can_collab = state->Collaborative();
  const auto skill_label = draft.skills->empty()
      ? UseString(app::strings::skill_choose)
      : SkillLabel(draft.skills->front());

  return Row {
    Row {
      Icon(app::images::ic_plus, kComposerIconSize, theme.colors.on_surface_variant),
    }.With(
        anchor,
        MainAlign(MainAxisAlignment::Center),
        CrossAlign(CrossAxisAlignment::Center),
        kComposerActionFrame,
        Background(Color::Transparent()),
        CornerRadius(kComposerActionRadius),
        CircleHover(theme),
        Enabled{!state->ComposerBusy()},
        Tooltip(app::strings::composer_add)
    ).OnClick([=, route = draft.review] {
      std::vector<MenuEntry> items;
      if (can_image) {
        items.emplace_back(MenuItem(app::images::ic_image, app::strings::add_image, [=] {
          LaunchPickImages(state, workspace, picker, tasks, img_failed);
        }));
      }
      if (can_skill) {
        items.emplace_back(MenuItem(app::images::ic_skill, skill_label, [=] {
          LaunchSkillsMenu(state, workspace, tasks, popup, anchor);
        }));
      }
#if ARIAMIST_HAS_PLUGINS
      if (workspace->plugins) {
        for (const auto& prompt : workspace->plugins->Prompts()) {
          items.emplace_back(MenuItem(app::images::ic_plugin, StringVariant(prompt.name),
              [plugins = workspace->plugins, draft_text = draft.text, id = prompt.plugin_id] {
                auto text = plugins->Prompt(id);
                if (!text.empty()) draft_text = TextEditingValue::FromText(std::move(text));
              }));
        }
      }
#endif
      if (can_folder) {
        items.emplace_back(MenuItem(app::images::ic_folder_plus, app::strings::project_add, [=] {
          LaunchPickFolder(state, workspace, picker, tasks, dialogs, project_id);
        }));
      }
      if (!items.empty()) items.emplace_back(MenuSection{});
      if (can_history) {
        items.emplace_back(MenuItem(app::images::ic_history, app::strings::review_history, [=] {
          dialogs.Show([=](DialogContext d) { return VersionListDialog(d, chat, route); });
        }));
      }
      if (can_rules) {
        items.emplace_back(MenuItem(app::images::ic_file_text, app::strings::rule_preview, [dialogs] {
          dialogs.Show(RulePreviewDialog);
        }));
      }
      if (can_collab) {
        items.emplace_back(MenuItem(app::images::ic_exchange, app::strings::exchange, [dialogs] {
          dialogs.Show(CollaborationDialog);
        }));
      }
      if (chat) {
        items.emplace_back(MenuItem(app::images::ic_agents, app::strings::agent_activity, [=] {
          dialogs.Show([=](DialogContext d) { return AgentActivityDialog(d, chat); });
        }));
      }
      items.emplace_back(MenuItem(app::images::ic_plug, app::strings::mcp_servers, [dialogs] {
        dialogs.Show(McpDialog);
      }));
      menu.Show(anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
    }).Key("composer-add"),
    img_failed.Get() ? Text(app::strings::image_failed, TextRole::Label)
        .With(Foreground(theme.colors.error)) : View{},
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
}

namespace {

[[huxerui::composable]]
View SideChatPanel(std::uint64_t id) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  auto epoch = UseState(0);
  auto& entry = UseService<SideChats>()->entries[{state->active->value, id}];
  const auto chat = entry.chat;
  const auto side_options = entry.options;
  const auto draft = entry.draft;
  auto failed = UseState(false);
  const auto model = state->next->model;
  const auto restart_needed = state->side_chat_needs_restart.Get();

  const auto approval_title = UseString(app::strings::side_chat_send_main);
  Lifecycle([state, tasks, chat, failed, draft, restart_needed, side_options, model, approval_title] {
    if (!restart_needed && model && chat.Get() && side_options->model == model)
      return std::function<void()>{[] {}};
    chat = nullptr;
    failed = false;
    // A revision change (including reasoning effort) must not discard unsent text.
    if (!model || !side_options->model || side_options->model->id != model->id) draft = TextEditingValue{};
    if (restart_needed || state->phase.Get() != Phase::Ready || !state->next->model) {
      return std::function<void()>{[] {}};
    }
    side_options = kit::UserRunOptions{.model = state->next->model};
    auto worker = tasks.Launch([state, chat, failed, approval_title]() -> Task<void> {
      auto created = co_await state->CreateSideChatAsync(approval_title);
      if (created.Succeeded()) chat = std::move(created).Value();
      else failed = true;
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, epoch.Get(), model, restart_needed);

  View body;
  if (restart_needed) {
    body = Column {
      StatusBanner(BannerTone::Info, app::strings::restart_selection),
    }.With(Padding(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
  } else if (failed.Get()) {
    body = Column {
      StatusBanner(BannerTone::Warning, app::strings::side_chat_failed),
      Row {
        SecondaryButton(app::strings::retry, [epoch] { epoch = epoch.Get() + 1; }),
        Spacer(),
      },
    }.With(Padding(12.0F), Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch));
  } else if (auto current = chat.Get()) {
    kit::AgentChatOptions options{.composer = {.draft = draft}};
    options.composer.run_controls = kit::AgentChatRunControls{
        .next = side_options,
        .describe = [state](const kit::RunStartBinding& binding) { return state->Describe(binding.model, false); },
    };
    EnableQueueReordering(*options.composer.run_controls, current);
    options.selection = kit::AgentChatTextSelection::Binding{std::shared_ptr<const kit::AgentChatTextSelection>{}};
    body = Column {
      ProvideEnvironment(
          kit::AgentChatLayoutStyle{
              .content_width = kChatContentWidth,
              .chat_bubbles = false,
              .show_run_activity = false,
              .default_queue = state->Preference("send_mode") == "queue",
              .show_context_usage = state->Preference("show_context_usage") != "off",
          },
          kit::AgentChat(std::move(current), std::move(options))
              .With(Grow(1.0F))
              .Key("side-panel-" + std::to_string(epoch.Get()))
      ),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  } else {
    body = Column {
      Row {
        ProgressCircle().With(Frame{.width = 14.0F, .height = 14.0F}),
        Text(app::strings::starting, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(16.0F));
  }

  return Column {
    std::move(body).With(Grow(1.0F)),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace

namespace {

[[huxerui::composable]]
View ContextPanel() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto picker = UseService<FilePicker>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  const auto session_id = state->active->value;
  auto& draft = workspace->drafts[session_id];
  auto folder = state->Folder();
  auto chat = state->conversation.Get();
  const auto project_id = state->Projects().Of(session_id).project;

  std::vector<View> workspace_card{
    SectionTitle(app::strings::inspector_workspace),
  };
  if (folder && !folder->path.empty() && state->CanOpenFolder()) {
    const bool can_revoke = folder->granted || folder->other_grant;
    auto label = state->Describe(folder->model) + " (" + folder->endpoint + ")";
    workspace_card.push_back(Row {
      ProjectFolders(),
      Spacer(),
      Badge(folder->granted ? app::strings::inspector_granted : app::strings::inspector_locked,
            folder->granted ? BadgeTone::Success : BadgeTone::Neutral),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    workspace_card.push_back(Text(folder->path, TextRole::Label)
        .LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
        .With(Foreground(theme.colors.on_surface_variant), Tooltip(folder->path)));
    workspace_card.push_back(Flow {
      CompactPillButton(
          folder->other_grant ? app::strings::revoke_other_folder
                              : folder->granted ? app::strings::revoke_folder : app::strings::allow_folder,
          [=] {
            if (can_revoke) state->SetFolderRead(*folder, false);
            else dialogs.Show(app::strings::allow_folder_title,
                StringVariant::Format(app::strings::allow_folder_message, label, folder->path),
                app::strings::allow_folder, app::strings::cancel,
                [state, folder] { state->SetFolderRead(*folder, true); });
          },
          folder->granted ? app::images::ic_unlock : app::images::ic_lock,
          can_revoke,
          !state->busy && (can_revoke || folder->supported)),
      folder->granted && chat ? CompactPillButton(app::strings::review_history, [dialogs, chat, route = draft.review] {
        dialogs.Show([=](DialogContext d) { return VersionListDialog(d, chat, route); });
      }, app::images::ic_history) : View{},
      CompactPillButton(app::strings::rule_preview, [dialogs] {
        dialogs.Show(RulePreviewDialog);
      }, app::images::ic_file_text),
    }.With(Spacing(6.0F)));
  } else {
    workspace_card.push_back(Text(app::strings::inspector_empty_folder, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)));
    if (state->CanOpenFolder()) {
      workspace_card.push_back(SecondaryButton(app::strings::project_add, [=] {
        LaunchPickFolder(state, workspace, picker, tasks, dialogs, project_id);
      }, !state->busy));
    }
  }

  std::vector<View> tools_card{
    SectionTitle(app::strings::inspector_tools),
  };
  if (!draft.skills->empty()) {
    tools_card.push_back(Row {
      Icon(app::images::ic_skill, 13.0F, theme.colors.primary),
      Text(SkillLabel(draft.skills->front()),
           TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
  }
  auto servers = state->McpServers();
  if (servers.empty()) {
    tools_card.push_back(Text(app::strings::inspector_no_mcp, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)));
  } else {
    for (const auto& server : servers) {
      auto status = !server.enabled ? app::strings::mcp_off : server.online ? app::strings::mcp_online : app::strings::mcp_offline;
      const auto tone = !server.enabled ? BadgeTone::Neutral : server.online ? BadgeTone::Success : BadgeTone::Warning;
      tools_card.push_back(Row {
        Text(server.address, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
        Badge(status, tone),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
    }
  }
  tools_card.push_back(NavRow(app::images::ic_plug, app::strings::mcp_servers,
      [dialogs] { dialogs.Show(McpDialog); }));
  if (chat) {
    tools_card.push_back(NavRow(app::images::ic_agents, app::strings::agent_activity,
        [dialogs, chat] { dialogs.Show([chat](DialogContext d) { return AgentActivityDialog(d, chat); }); }));
  }
  if (state->Collaborative()) {
    tools_card.push_back(NavRow(app::images::ic_exchange, app::strings::exchange,
        [dialogs] { dialogs.Show(CollaborationDialog); }));
  }

  return ScrollView {
    Column {
      SectionCard(std::move(workspace_card), 10.0F, 8.0F),
      SectionCard(std::move(tools_card), 10.0F, 8.0F),
    }.With(Padding(10.0F), Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(ScrollBar());
}

void AddRightTab(const std::shared_ptr<Workspace>& workspace, const std::shared_ptr<ToolPane>& pane, RightTabKind kind) {
  const auto id = workspace->next_right_tab_id++;
  auto tabs = pane->tabs.Get();
  tabs.push_back({id, kind});
  pane->tabs = std::move(tabs);
  pane->active = id;
}

void CloseRightTab(const std::shared_ptr<ToolPane>& pane, std::uint64_t id) {
  auto tabs = pane->tabs.Get();
  auto it = std::ranges::find_if(tabs, [&](const auto& tab) { return tab.id == id; });
  if (it == tabs.end()) return;
  const auto index = static_cast<std::size_t>(it - tabs.begin());
  tabs.erase(it);
  pane->tabs = tabs;
  if (pane->active.Get() != id) return;
  pane->active = tabs.empty() ? 0 : tabs[std::min(index, tabs.size() - 1)].id;
}

} // namespace

static auto RightTabInfo(RightTabKind kind) {
  switch (kind) {
    case RightTabKind::SideChat: return std::pair{app::images::ic_side_chat, app::strings::side_chat_tab};
    case RightTabKind::Context: return std::pair{app::images::ic_info, app::strings::context_tab};
    case RightTabKind::Terminal: return std::pair{app::images::ic_terminal, app::strings::terminal_tab};
    case RightTabKind::Browser: return std::pair{app::images::ic_globe, app::strings::browser_tab};
    case RightTabKind::Changes: return std::pair{app::images::ic_git, app::strings::changes_tab};
    case RightTabKind::Files: return std::pair{app::images::ic_folder, app::strings::files_tab};
  }
  std::unreachable();
}

[[huxerui::composable]]
View RightSidebarHeader() {
  auto workspace = UseService<Workspace>();
  const bool compact = UseCompactWorkspace();
  const float close_size = compact ? 34.0F : 22.0F;
  const float height = compact ? kCompactHeaderHeight : kHeaderHeight;
  constexpr float tab_radius = 9.0F;
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  auto pane = workspace->Pane(*UseService<AgentAppState>());
  const auto tabs = pane->tabs.Get();
  const auto active_id = pane->active.Get();
  auto side = UseService<SideChats>();

  auto new_tabs = [workspace, pane] {
    const auto item = [workspace, pane](RightTabKind kind) {
      const auto [icon, label] = RightTabInfo(kind);
      return MenuItem(icon, label, [workspace, pane, kind] { AddRightTab(workspace, pane, kind); });
    };
    return std::vector<MenuEntry>{
        item(RightTabKind::SideChat),
        item(RightTabKind::Context),
        item(RightTabKind::Terminal),
        item(RightTabKind::Browser),
#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
        item(RightTabKind::Changes),
#endif
        item(RightTabKind::Files),
    };
  };
  std::vector<View> tab_items;
  tab_items.reserve(tabs.size());
  for (const auto& tab : tabs) {
    const bool active = tab.id == active_id;
    const auto [icon, label] = RightTabInfo(tab.kind);
    const auto foreground = active ? theme.colors.on_surface : theme.colors.on_surface_variant;
    auto close = [pane, side, id = tab.id] {
      side->entries.erase({pane->session, id});
      CloseRightTab(pane, id);
    };
    tab_items.push_back(Row {
      Icon(icon, 15.0F, foreground),
      Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Frame{.max_width = 168.0F}, Foreground(foreground)),
      Row {
        Icon(app::images::ic_window_close, 14.0F, theme.colors.on_surface_variant),
      }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
             Frame{.width = close_size, .height = close_size}, CornerRadius(close_size * 0.5F),
             CircleHover(theme), Tooltip(app::strings::close))
          .OnClick(close)
          .Key("right-tab-close-" + std::to_string(tab.id)),
    }.With(Frame{.height = height - 12.0F}, Padding(EdgeInsets{.right = 4.0F, .left = 10.0F}),
           CrossAlign(CrossAxisAlignment::Center), Spacing(6.0F),
           Background(active ? theme.colors.surface_container_high : Color::Transparent()),
           CornerRadius(tab_radius), SurfaceHover(theme, tab_radius))
        .OnClick([pane, id = tab.id] { pane->active = id; })
        .On<ViewEvents::ContextMenuRequested>([menu, close, new_tabs](Point point) {
          menu.ShowAt(point, {
            MenuItem(app::images::ic_plus, app::strings::right_tab_add, new_tabs()),
            MenuItem(app::images::ic_window_close, app::strings::close, close),
          });
        }).Key("right-tab-" + std::to_string(tab.id)));
  }

  return Row {
    ScrollView {
      Row(std::move(tab_items)).With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center)),
    }.ScrollAxis(Axis::Horizontal).With(Grow(), Padding(EdgeInsets::Symmetric(0.0F, 6.0F))),
    ActionIcon(app::images::ic_plus, app::strings::right_tab_add, [new_tabs, menu, anchor] {
      menu.Show(anchor, new_tabs());
    }, false, true, "right-tab-add", compact ? 40.0F : 24.0F).With(anchor),
  }.With(Frame{.height = height},
         Padding(compact ? EdgeInsets{} : EdgeInsets{.right = 12.0F, .left = 10.0F}),
         Spacing(6.0F),
         CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View RightSidebarBody() {
  auto workspace = UseService<Workspace>();
  auto pane = workspace->Pane(*UseService<AgentAppState>());
  const auto tabs = pane->tabs.Get();
  const auto active_id = pane->active.Get();

  std::vector<View> pages;
  pages.reserve(tabs.size());
  std::size_t selected = 0;
  for (std::size_t i = 0; i < tabs.size(); ++i) {
    const auto tab = tabs[i];
    if (tab.id == active_id) selected = i;
    View page;
    switch (tab.kind) {
      case RightTabKind::SideChat: page = SideChatPanel(tab.id); break;
      case RightTabKind::Context: page = ContextPanel(); break;
      case RightTabKind::Terminal: page = TerminalPanel(tab.target); break;
      case RightTabKind::Browser: page = BrowserPanel(tab.id, tab.target.empty() ? "about:blank" : tab.target); break;
      case RightTabKind::Files: {
        if (!tab.target.empty()) {
          const auto folder = UseService<AgentAppState>()->Folder();
          if (!folder || !folder->granted || folder->session.value != tab.session || folder->path != tab.root) {
            page = Text(app::strings::files_need_grant, TextRole::Label).With(Padding(12.0F));
            break;
          }
        }
        page = FilesPanel(tab.target);
        break;
      }
      case RightTabKind::Changes:
#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
        if (tab.id == active_id) {
          auto state = UseService<AgentAppState>();
          auto folder = state->Folder();
          auto chat = state->conversation.Get();
          auto snapshot = chat ? chat->Snapshot() : nullptr;
          const auto completed = snapshot ? snapshot->runs.size() -
              (snapshot->summary.active_run && !snapshot->runs.empty() ? 1 : 0) : 0;
          if (folder && folder->granted) {
            page = Column {
              ChangesPanel(folder->path, completed).Key(folder->session.value + ":" + folder->path),
            }.With(CrossAlign(CrossAxisAlignment::Stretch));
          } else {
            page = Text(app::strings::files_need_grant, TextRole::Label).With(Padding(12.0F));
          }
        }
#endif
        break;
    }
    if (!page) page = View(Spacer());
    pages.push_back(std::move(page).With(Grow(1.0F)).Key("right-tab-page-" + std::to_string(tab.id)));
  }
  if (!pages.empty() && selected >= pages.size()) selected = pages.size() - 1;
  if (pages.empty()) return View(Spacer());
  return IndexedPages(std::move(pages), selected).With(Grow(1.0F));
}

[[huxerui::composable]]
View RightSidebar() {
  const auto& theme = UseTheme();
  return Column {
    CompactHeader(RightSidebarHeader()),
    Divider().Key("right-header-divider"),
    RightSidebarBody().With(Grow(1.0F)),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface));
}

namespace {

std::string PlainMessageText(const kit::Message& message) {
  std::string out;
  for (const auto& block : message.blocks) {
    if (const auto* text = std::get_if<kit::TextBlock>(&block.body)) {
      if (!out.empty() && !text->text.empty()) out += "\n";
      out += text->text;
    }
  }
  return out;
}

[[huxerui::composable]]
View RewindConfirmDialog(DialogContext dialog, kit::Message message, std::size_t edit_count) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto revert_files = UseState(false);
  const auto& theme = UseTheme();
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(app::strings::rewind_title),
    Text(app::strings::rewind_message, TextRole::Body)
        .With(Foreground(theme.colors.on_surface_variant)),
    Checkbox(StringVariant::Format(app::strings::rewind_revert_files, static_cast<int>(edit_count)),
             revert_files.Get())
        .OnChanged([revert_files](bool checked) { revert_files = checked; })
        .With(Enabled{edit_count > 0})
        .Key("rewind-revert-checkbox"),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::rewind_confirm).OnClick([dialog, state, workspace, message, revert_files] {
      const bool should_revert = revert_files.Get();
      dialog.Dismiss();
      state->RewindTo(message, should_revert, [state, workspace](std::string text) {
        workspace->drafts[state->active->value].text = TextEditingValue::FromText(std::move(text));
        if (workspace->composer_focus) workspace->composer_focus->RequestFocus(true);
      });
    }).Key("rewind-confirm"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

} // namespace

[[huxerui::composable]]
View MessageHoverActions(kit::Message message, std::shared_ptr<kit::Conversation>) {
  auto state = UseService<AgentAppState>();
  auto dialogs = UseDialog();
  auto tasks = UseTaskScope();
  auto copied = UseState(false);
  const auto is_user = message.author == kit::MessageAuthor::User;
  const auto text = PlainMessageText(message);
  const auto app = UseApplication();
  auto copy_btn = ActionIcon(
      copied.Get() ? app::images::ic_check : app::images::ic_copy,
      copied.Get() ? app::strings::msg_copied : app::strings::msg_copy,
      [clipboard = app.Clipboard(), copied, tasks, text] {
        if (!text.empty() && clipboard && clipboard->WriteText(text)) {
          copied = true;
          tasks.Launch([copied]() -> Task<void> {
            co_await Delay(std::chrono::milliseconds(1500));
            copied = false;
          });
        }
      },
      copied.Get(), !text.empty(), "msg-copy-" + message.ref.message.value, 24.0F);
  View second = is_user
      ? ActionIcon(app::images::ic_undo, app::strings::msg_rewind,
            [dialogs, state, message] {
              const auto edits = state->RevertibleEditsFrom(message);
              dialogs.Show([message, count = edits.size()](DialogContext d) {
                return RewindConfirmDialog(d, message, count);
              });
            },
            false, !state->busy, "msg-rewind-" + message.ref.message.value, 24.0F)
      : ActionIcon(app::images::ic_fork, app::strings::msg_fork,
            [state, ref = message.ref, seq = message.sequence] {
              state->ForkFrom(ref, seq);
            },
            false, !state->busy, "msg-fork-" + message.ref.message.value, 24.0F);
  return Row {
    std::move(copy_btn),
    std::move(second),
  }.With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Center));
}

} // namespace ariamist
