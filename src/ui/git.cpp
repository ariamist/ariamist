#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#include <algorithm>
#include <utility>

#if ARIAMIST_HAS_GIT
#include <huxerui/git.h>
#endif

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

#if ARIAMIST_HAS_GIT
namespace git = huxerui::git;

namespace {

Task<void> RefreshGit(std::shared_ptr<Workspace> workspace, std::shared_ptr<git::GitService> service,
                      std::string path) {
  GitInfo info;
  info.path = path;
  if (!service || path.empty()) {
    workspace->git_info = std::move(info);
    co_return;
  }
  auto location = co_await service->DiscoverAsync(File(path));
  if (!location.Succeeded()) {
    workspace->git_info = std::move(info);
    co_return;
  }
  auto opened = co_await service->OpenAsync(location.Value());
  if (!opened.Succeeded()) {
    info.error = opened.Error().message;
    workspace->git_info = std::move(info);
    co_return;
  }
  auto& repo = opened.Value();
  auto inspected = co_await repo.InspectAsync();
  if (!inspected.Succeeded()) {
    info.error = inspected.Error().message;
    workspace->git_info = std::move(info);
    co_return;
  }
  info.repo = true;
  const auto& head = inspected.Value().head;
  if (head.kind == git::HeadKind::Detached) {
    info.detached = true;
    if (head.target) info.head = head.target->hex;
    info.branch = info.head.substr(0, std::min<std::size_t>(8, info.head.size()));
  } else {
    info.branch = head.reference;
    constexpr std::string_view prefix = "refs/heads/";
    if (info.branch.starts_with(prefix)) info.branch.erase(0, prefix.size());
    if (info.branch.empty() || info.branch == "HEAD") info.branch = head.target ? head.target->hex.substr(0, 8) : "HEAD";
    if (head.target) info.head = head.target->hex;
  }
  auto status = co_await repo.StatusAsync();
  if (status.Succeeded()) info.changed = status.Value().files.size();
  else info.error = status.Error().message;
  auto branches = co_await repo.ListBranchesAsync();
  if (branches.Succeeded()) {
    for (const auto& branch : branches.Value())
      if (!branch.remote) info.branches.push_back(branch.name);
    std::ranges::sort(info.branches);
  }
  workspace->git_info = std::move(info);
}

Task<void> SwitchGitBranch(std::shared_ptr<Workspace> workspace, std::shared_ptr<git::GitService> service,
                           std::string path, std::string name) {
  if (!service || path.empty()) co_return;
  auto fail = [&](std::string message) {
    auto info = workspace->git_info.Get();
    info.error = std::move(message);
    workspace->git_info = std::move(info);
  };
  auto location = co_await service->DiscoverAsync(File(path));
  if (!location.Succeeded()) {
    fail(location.Error().message);
    co_return;
  }
  auto opened = co_await service->OpenAsync(location.Value());
  if (!opened.Succeeded()) {
    fail(opened.Error().message);
    co_return;
  }
  auto inspected = co_await opened.Value().InspectAsync();
  if (!inspected.Succeeded()) {
    fail(inspected.Error().message);
    co_return;
  }
  auto outcome = co_await opened.Value().SwitchAsync(std::move(name), inspected.Value().head);
  if (!outcome.report.Succeeded()) {
    fail(outcome.report.issue ? outcome.report.issue->message : "Could not switch branch.");
    co_return;
  }
  ++workspace->git_revision;
}

} // namespace
#endif

void InstallGit(ApplicationContext& context) {
#if ARIAMIST_HAS_GIT
  UseService<Workspace>()->git = UseService<git::GitService>();
#else
  (void)context;
#endif
}

[[huxerui::composable]]
View ChatContextBar() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  auto folder = state->Folder();
  const auto dialogs = UseDialog();
  const auto picker = UseService<FilePicker>();
  const auto path = folder ? folder->path : std::string{};
  const auto revision = workspace->git_revision.Get();
  const auto settings = state->settings_revision.Get();

  Lifecycle([workspace, tasks, path] {
#if ARIAMIST_HAS_GIT
    if (!workspace->git || path.empty()) {
      workspace->git_info = GitInfo{.path = path};
      return std::function<void()>{[] {}};
    }
    auto service = workspace->git;
    auto worker = tasks.Launch([workspace, service = std::move(service), path]() {
      return RefreshGit(std::move(workspace), std::move(service), std::move(path));
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
#else
    workspace->git_info = GitInfo{.path = path};
    return std::function<void()>{[] {}};
#endif
  }, path, revision, settings);

  std::vector<View> chips;
  const auto folders = state->Folders();
  const auto session = state->active->value;
  const auto current_id = folder ? folder->id.value : std::string{};
  if (folders.empty() && !state->UsingPreset() && state->CanOpenFolder() && picker && picker->CanOpenDirectories()) {
    const auto project = state->Projects().Of(session).project;
    chips.push_back(CompactPillButton(app::strings::attach_workspace, [=] {
      LaunchPickFolder(state, workspace, picker, tasks, dialogs, project);
    }, app::images::ic_folder_plus, false, !state->busy, "attach-workspace")
        .With(Tooltip(project.empty() ? app::strings::attach_workspace_chat : app::strings::attach_workspace_project)));
  }
  if (folder && !folder->granted && !folder->path.empty()) {
    if (folder->supported) {
      chips.push_back(CompactPillButton(app::strings::allow_folder, [=] {
        auto label = state->Describe(folder->model) + " (" + folder->endpoint + ")";
        dialogs.Show(app::strings::allow_folder_title,
            StringVariant::Format(app::strings::allow_folder_message, label, folder->path),
            app::strings::allow_folder, app::strings::cancel,
            [state, folder] { state->SetFolderRead(*folder, true); });
      }, app::images::ic_unlock, false, !state->busy, "authorize-workspace"));
    } else {
      chips.push_back(Text(app::strings::select_tool_model, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
    }
  }
  for (const auto& entry : folders) {
    const bool current = entry.id == current_id;
    const bool granted = entry.granted;
    auto switch_root = [state, session, id = entry.id] {
      auto tree = state->Projects();
      const auto member = tree.Of(session);
      if (member.project.empty() || member.current == id) return;
      auto node = tree.Find(member.project);
      if (!node || std::ranges::none_of(node->roots, [&](const auto& root) { return root.folder == id; })) return;
      tree.chats.at(session).current = id;
      state->SaveProjects(std::move(tree));
    };
    chips.push_back(Row {
      Icon(granted ? app::images::ic_folder : app::images::ic_lock, 12.0F,
           granted ? theme.colors.primary : theme.colors.on_surface_variant),
      Text(entry.path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
          .With(Frame{.max_width = 190.0F}, Foreground(current ? theme.colors.on_surface : theme.colors.on_surface_variant)),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(6.0F, 3.0F)),
           Background(current ? theme.colors.surface_container_high : theme.colors.surface_container),
           Border{current ? theme.colors.outline : Color::Transparent(), 1.0F},
           CornerRadius(theme.shapes.small), Tooltip(entry.path),
           SurfaceHover(theme, theme.shapes.small))
        .OnClick(std::move(switch_root)).Key("folder-chip-" + entry.id));
  }

#if ARIAMIST_HAS_GIT
  const auto info = workspace->git_info.Get();
  if (info.repo && !path.empty()) {
    auto branches = info.branches;
    auto open_menu = [=, workspace = workspace, path = path] {
      std::vector<CheckPopupEntry> items;
      items.push_back({.icon = app::images::ic_refresh, .label = app::strings::git_refresh,
                       .on_click = [workspace] { ++workspace->git_revision; }});
      if (!branches.empty()) {
        items.push_back({.kind = CheckPopupEntry::Kind::Section});
        for (const auto& branch : branches) {
          items.push_back({
              .icon = app::images::ic_git, .label = StringVariant(branch),
              .checked = branch == info.branch && !info.detached,
              .on_click = [workspace, path, branch, tasks] {
                if (workspace->git) tasks.Launch(SwitchGitBranch(workspace, workspace->git, path, branch));
              },
          });
        }
      }
      ShowCheckPopup(popup, anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
    };
    StringVariant label = info.detached ? StringVariant(app::strings::git_detached) : StringVariant(info.branch);
    View chip = Row {
      Icon(app::images::ic_git, 12.0F, theme.colors.on_surface_variant),
      Text(label, TextRole::Label).LineLimit(1).With(Foreground(theme.colors.on_surface)),
      info.changed > 0 ? Badge(StringVariant::Format(app::strings::git_changes, static_cast<int>(info.changed)),
                                BadgeTone::Warning) : View{},
      Icon(app::images::ic_chevron_down, 9.0F, theme.colors.on_surface_variant),
    }.With(anchor, Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(6.0F, 3.0F)),
           Background(theme.colors.surface_container),
           Border{theme.colors.outline, 1.0F},
           CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small))
        .OnClick(std::move(open_menu)).Key("git-branch-chip");
    chips.push_back(std::move(chip));
    if (!info.error.empty())
      chips.push_back(Text(StringVariant(info.error), TextRole::Label)
          .LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Frame{.max_width = 220.0F}, Foreground(theme.colors.error)));
  }
#endif

  if (state->CanGrantMcp() && (!folder || !folder->granted)) {
    chips.push_back(CompactPillButton(app::strings::mcp_servers, [dialogs] { dialogs.Show(McpDialog); },
                                      app::images::ic_plug, false, !state->busy, "connect-chat-tools")
        .With(Tooltip(app::strings::connect_chat_tools)));
  }
  if (chips.empty()) return View{};
  return ScrollView {
    Row(std::move(chips)).With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
  }.ScrollAxis(Axis::Horizontal);
}

[[huxerui::composable]]
View PermissionButton() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  auto folder = state->Folder();
  auto chat = state->conversation.Get();
  const auto session = state->active->value;
  auto& draft = workspace->drafts[session];
  const bool granted = folder && folder->granted;
  const auto mode = state->ApprovalMode();
  const auto icon = mode == SessionApproval::Ask ? app::images::ic_lock : app::images::ic_unlock;
  const auto tint = mode == SessionApproval::AllowAll ? theme.colors.error
                  : mode == SessionApproval::AllowEdits ? theme.colors.primary
                  : theme.colors.on_surface_variant;
  const auto tip = mode == SessionApproval::AllowAll ? app::strings::approval_all
                 : mode == SessionApproval::AllowEdits ? app::strings::approval_edits
                 : app::strings::approval_ask;

  return Row {
    Icon(icon, kComposerIconSize, tint),
  }.With(anchor, MainAlign(MainAxisAlignment::Center),
         CrossAlign(CrossAxisAlignment::Center), kComposerActionFrame,
         CornerRadius(kComposerActionRadius), CircleHover(theme), Enabled{!state->busy},
         Tooltip(tip))
      .OnClick([=] {
        auto choice = [state, mode](ImageResource icon, StringResource label, SessionApproval value) {
          return MenuItem(icon, label, [state, value] { state->SetApprovalMode(value); }).Checked(mode == value);
        };
        std::vector<MenuEntry> items{
          choice(app::images::ic_lock, app::strings::approval_ask, SessionApproval::Ask),
          choice(app::images::ic_edit, app::strings::approval_edits, SessionApproval::AllowEdits),
          choice(app::images::ic_unlock, app::strings::approval_all, SessionApproval::AllowAll),
          MenuSection{},
          MenuItem(app::images::ic_file_text, app::strings::permission_rules, [dialogs] { dialogs.Show(RulePreviewDialog); }),
        };
        if (granted && chat) {
          items.emplace_back(MenuItem(app::images::ic_history, app::strings::permission_history, [dialogs, chat, route = draft.review] {
            dialogs.Show([=](DialogContext d) { return VersionListDialog(d, chat, route); });
          }));
        }
        menu.Show(anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::End}});
      }).Key("permissions-button");
}

} // namespace ariamist
