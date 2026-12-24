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
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  auto folder = state->Folder();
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
           Border{.color = current ? theme.colors.outline : Color::Transparent(), .width = 1.0F},
           CornerRadius(theme.shapes.small), Tooltip(entry.path),
           SurfaceHover(theme, theme.shapes.small))
        .OnClick(std::move(switch_root)).Key("folder-chip-" + entry.id));
  }

#if ARIAMIST_HAS_GIT
  const auto info = workspace->git_info.Get();
  if (info.repo && !path.empty()) {
    auto branches = info.branches;
    auto open_menu = [=, workspace = workspace, path = path] {
      std::vector<MenuEntry> items;
      items.emplace_back(MenuItem(app::strings::git_refresh, [workspace] { ++workspace->git_revision; }));
      if (!branches.empty()) {
        items.emplace_back(MenuSection{});
        for (const auto& branch : branches) {
          items.emplace_back(MenuItem(StringVariant(branch), [workspace, path, branch, tasks] {
            if (workspace->git) tasks.Launch(SwitchGitBranch(workspace, workspace->git, path, branch));
          }).Checked(branch == info.branch && !info.detached));
        }
      }
      menu.Show(anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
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
           Border{.color = theme.colors.outline, .width = 1.0F},
           CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small))
        .OnClick(std::move(open_menu)).Key("git-branch-chip");
    chips.push_back(std::move(chip));
    if (!info.error.empty())
      chips.push_back(Text(StringVariant(info.error), TextRole::Label)
          .LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Frame{.max_width = 220.0F}, Foreground(theme.colors.error)));
  }
#endif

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
  const bool can_revoke = folder && (folder->granted || folder->other_grant);
  const bool can_allow = folder && folder->supported;
  auto label = folder ? state->Describe(folder->model) + " (" + folder->endpoint + ")" : std::string{};
  auto affected = folder ? folder->path + "\n" + UseString(app::strings::project_affected) : std::string{};
  if (folder) {
    for (const auto& node : state->Projects().nodes)
      for (const auto& root : node.roots)
        if (root.folder == folder->id.value) affected += "\n" + state->Projects().Path(node.id);
  }

  return Row {
    Icon(granted ? app::images::ic_unlock : app::images::ic_lock, 14.0F,
         granted ? theme.colors.primary : theme.colors.on_surface_variant),
    Icon(app::images::ic_chevron_down, 9.0F, theme.colors.on_surface_variant),
  }.With(anchor, Spacing(1.0F), MainAlign(MainAxisAlignment::Center),
         CrossAlign(CrossAxisAlignment::Center), Frame{.width = 30.0F, .height = 30.0F},
         CornerRadius(15.0F), CircleHover(theme), Enabled{!state->busy},
         Tooltip(app::strings::permissions))
      .OnClick([=] {
        std::vector<MenuEntry> items;
        if (folder && !folder->path.empty() && state->CanOpenFolder()) {
          items.emplace_back(MenuItem(
              folder->other_grant ? app::strings::revoke_other_folder
                                  : folder->granted ? app::strings::revoke_folder : app::strings::allow_folder,
              [=] {
                if (state->busy) return;
                if (can_revoke) state->SetFolderRead(*folder, false);
                else if (can_allow) {
                  dialogs.Show(app::strings::allow_folder_title,
                      StringVariant::Format(app::strings::allow_folder_message, label, folder->path),
                      app::strings::allow_folder, app::strings::cancel,
                      [state, folder] { state->SetFolderRead(*folder, true); });
                }
              }).Enabled(!state->busy && (can_revoke || can_allow)));
          items.emplace_back(MenuItem(app::strings::permission_rules, [dialogs] {
            dialogs.Show(RulePreviewDialog);
          }));
          if (granted && chat) {
            items.emplace_back(MenuItem(app::strings::permission_history, [dialogs, chat, route = draft.review] {
              dialogs.Show([=](DialogContext d) { return VersionListDialog(d, chat, route); });
            }));
          }
          items.emplace_back(MenuSection{});
          items.emplace_back(MenuItem(app::strings::permission_forget, [=] {
            dialogs.Show(app::strings::forget_folder_title,
                StringVariant::Format(app::strings::forget_folder_message, affected),
                app::strings::forget_folder, app::strings::cancel,
                [state, folder] { state->ForgetFolder(*folder); });
          }).Enabled(!state->busy));
        } else {
          items.emplace_back(MenuItem(app::strings::permission_rules, [dialogs] {
            dialogs.Show(RulePreviewDialog);
          }));
        }
        menu.Show(anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::End}});
      }).Key("permissions-button");
}

} // namespace ariamist
