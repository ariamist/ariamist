#include "ui/design.h"
#include "ui/shell.h"
#include "ui/side_chats.h"
#include "ui/workspace.h"

#include <app_resources.h>
#if ARIAMIST_ALPHA_VIDEO
#include <huxerui/alphavideo.h>
#endif
#include <huxerui/huxerui.h>
#include <utility>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

#if ARIAMIST_DESKTOP
#if ARIAMIST_USE_MODULES
import ariamist.updates;
#else
#include "updates/updates.h"
#endif
#endif

namespace ariamist {
using namespace huxerui;

namespace {

[[huxerui::composable]]
View BrandMark(std::vector<MenuEntry> entries, bool ready) {
  const auto menu = UseMenu();
  const auto anchor = UseViewHandle();
  const auto& theme = UseTheme();
  auto mark = Image(app::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 28.0F, .height = 28.0F});
#if ARIAMIST_ALPHA_VIDEO
  using namespace huxerui::alphavideo;
  auto playing = UseState(false);
  // The packaged clip has no audio track. Keep the GTK stream defaults before it opens.
  auto icon = Stack {
    std::move(mark).With(Padding(4.0F)),
    playing ? AlphaVideo(AlphaVideoSource::FromResource(app::raw::spark_mp4, AlphaPacking::RgbLeftAlphaRight),
                         AlphaVideoPlayback{.iterations = 1, .muted = false}, AlphaVideoViewOptions{.honor_reduced_motion = true})
        .On<AlphaVideoEvents::Completed>([playing] { playing = false; })
        .On<AlphaVideoEvents::Failed>([playing](const AlphaVideoError&) { playing = false; })
        .With(Frame{.width = 28.0F, .height = 28.0F}) : View{},
  };
#else
  auto icon = std::move(mark).With(Padding(4.0F));
#endif
  return std::move(icon).With(anchor, Frame{.width = 28.0F, .height = 28.0F}, Enabled{ready},
                              CornerRadius(theme.shapes.medium), SurfaceHover(theme, theme.shapes.medium))
      .OnClick([=] {
#if ARIAMIST_ALPHA_VIDEO
        playing = true;
#endif
        menu.Show(anchor, entries, {.placement = {AnchorSide::Below, AnchorAlignment::Start}});
      }).Key("app-menu");
}

struct Shell {
  std::optional<WindowHandle> window;
  bool hidden = false;
  bool force_quit = false;

  void Show() {
    hidden = false;
    if (window) window->Activate();
  }
};

#if ARIAMIST_DESKTOP
template <typename Tray>
void ShowTray(const Tray& tray, SystemTrayOptions options, const ThemeSpec& theme) {
  // A desktop shell may own the menu appearance (Linux StatusNotifierItem).
  if constexpr (requires { tray.ShowThemed(app::images::ariamist, options, theme); }) {
    tray.ShowThemed(app::images::ariamist, std::move(options), theme);
  } else {
    tray.Show(app::images::ariamist, std::move(options));
  }
}
#endif

} // namespace

void InstallShell(ApplicationContext& context) {
  auto shell = std::make_shared<Shell>();
  context.Provide(shell);
  context.Provide(std::make_shared<Workspace>());
  context.Provide(std::make_shared<SideChats>());
#if ARIAMIST_DESKTOP
  InstallUpdates(context);
  const auto tray = UseApplication().SystemTray();
  context.OnActivation([shell](ApplicationActivation) { shell->Show(); });
  tray.OnActivate([shell] { shell->Show(); });
#endif
}

[[huxerui::composable]]
View WorkspaceTitleBar() {
  const auto state = UseService<AgentAppState>();
  const auto shell = UseService<Shell>();
  const auto window = UseWindow();
  const auto& theme = UseTheme();
  Lifecycle([shell, window] {
    shell->window = window;
#if defined(_WIN32)
    ConfigureWindowFrame(window);
#endif
    return [shell] { shell->window.reset(); };
  });
#if ARIAMIST_DESKTOP || defined(__APPLE__)
  // Clip at the native host so embedded web views and terminals stay outside path clips.
  const bool rounded = !window.IsMaximized() && !window.IsFullscreen();
#if defined(_WIN32)
  Lifecycle([window, rounded] { SetWindowCorners(window, rounded); },
            rounded, window.ClientSize(), window.CurrentDisplay());
#else
  Lifecycle([window, rounded] { SetWindowCorners(window, rounded); }, rounded);
#endif
#endif
  const auto workspace = UseService<Workspace>();
#if ARIAMIST_DESKTOP
  const bool tray_pref = state->Preference("tray_enabled") != "off";
  const bool close_to_tray = state->Preference("close_action") != "quit";
  const auto tray = UseApplication().SystemTray();
  const auto updates = UseService<Updates>();
  const bool ready = state->phase.Get() == Phase::Ready;
  const bool available = tray.IsAvailable();
  const bool tray_active = tray_pref && available;
  // Leave minimize to the OS. Only consume a close when the tray can restore this window.
  window.OnCloseRequest([state, shell, window, tray, updates, tray_pref, close_to_tray] {
    bool quit = std::exchange(shell->force_quit, false);
#if defined(_WIN32)
    quit = quit || IsExternalCloseRequest(window);
#endif
    if (!quit && state->phase.Get() == Phase::Ready && updates->step.Get() != UpdateStep::Installing &&
        tray_pref && close_to_tray && tray.IsAvailable()) {
      shell->hidden = true;
      window.Hide();
      return true;
    }
    return state->RequestClose([window] { window.Close(); });
  }, tray_pref, close_to_tray);
  Lifecycle([updates, ready] {
    if (ready) UseApplicationTaskScope().Launch(updates->Startup());
  }, ready);
  const auto show_label = UseString(app::strings::show_app);
  const auto new_label = UseString(app::strings::new_chat);
  const auto quit_label = UseString(app::strings::quit_app);
  const auto stop_label = UseString(app::strings::computer_stop);
  const bool controlling = bool(state->computer.Get());
  Lifecycle([tray, shell, state, workspace, tray_pref, show_label, new_label, quit_label, stop_label, controlling, theme] {
    if (!tray_pref) {
      tray.Hide();
      if (shell->hidden) shell->Show();
      return;
    }
    // Native tray menus require raster ImageAsset resources, even for monochrome icons.
    SystemTrayOptions options{
        .tooltip = "Ariamist",
        .menu = {
            MenuItem(app::images::ariamist, show_label, [shell] { shell->Show(); }),
            MenuItem(app::images::tray_side_chat, new_label, [shell, state, workspace] {
              shell->Show();
              workspace->LeaveProvider([workspace, state] {
                workspace->ReturnToChat();
                state->NewChat();
              });
            }).IconTint(theme.colors.on_surface),
            MenuSection{},
            MenuItem(app::images::tray_window_close, quit_label, [shell] {
              shell->force_quit = true;
              if (shell->window) shell->window->Close();
            }).IconTint(theme.colors.on_surface),
        },
    };
    if (controlling) {
      options.menu.insert(options.menu.begin(), MenuItem(app::images::tray_window_close, stop_label,
          [state] { state->StopComputer(); }).IconTint(theme.colors.on_surface));
    }
    ShowTray(tray, std::move(options), theme);
  }, tray_pref, show_label, new_label, quit_label, stop_label, controlling, theme.brightness, theme.colors);
  Lifecycle([shell, tray_active] {
    if (!tray_active && shell->hidden) shell->Show();
  }, tray_active);
#else
  window.OnCloseRequest([state, window] {
    return state->RequestClose([window] { window.Close(); });
  });
#endif
  const bool compact = UseCompactWorkspace();
  const bool shown = state->Preference("sidebar") != "hidden";
  const bool ready_now = state->phase.Get() == Phase::Ready;
  const bool show_settings = ready_now && workspace->show_settings.Get();
  const auto tools = workspace->Pane(*state);
  const bool show_cloud = workspace->show_cloud.Get();
  const bool show_right = tools->shown.Get();
  const auto active_id = state->active.Get();
  const int active_section = workspace->settings_section.Get();
  auto dialogs = UseDialog();

  Lifecycle([workspace, ready_now, show_settings, show_cloud, active_id, active_section] {
    if (!ready_now) return;
    const NavEntry current{show_settings, show_settings || show_cloud ? std::string{} : active_id.value,
                           show_settings ? active_section : 0, show_cloud};
    if (!show_settings && !show_cloud && current.session.empty()) return;
    if (workspace->nav_stepping) {
      workspace->nav_stepping = false;
      return;
    }
    auto history = workspace->nav_history.Get();
    auto index = workspace->nav_index.Get();
    if (history.empty()) {
      history.push_back(current);
      workspace->nav_history = std::move(history);
      workspace->nav_index = 0;
      return;
    }
    if (index >= history.size()) index = history.size() - 1;
    if (history[index] == current) return;
    history.resize(index + 1);
    history.push_back(current);
    if (history.size() > 50) history.erase(history.begin());
    workspace->nav_index = history.size() - 1;
    workspace->nav_history = std::move(history);
  }, ready_now, show_settings, show_cloud, active_id, active_section);

  const auto toggle = [state, workspace](CompactPane side) {
    if (side == CompactPane::Tools) {
      auto pane = workspace->Pane(*state);
      const bool show = !pane->shown.Get();
      pane->motion.Start(show);
      pane->shown = show;
    } else {
      const bool show = state->Preference("sidebar") == "hidden";
      workspace->left_motion.Start(show);
      state->SetPreference("sidebar", show ? "visible" : "hidden");
    }
  };
  auto commands = WorkspaceCommands(dialogs, compact, toggle);
  // Keep the window and navigation lifecycles above active across width changes.
#if !ARIAMIST_DESKTOP
  if (compact) return {};
#endif
  const auto nav_history = workspace->nav_history.Get();
  const auto nav_index = workspace->nav_index.Get();
  const bool can_back = ready_now && nav_index > 0 && nav_index < nav_history.size();
  const bool can_forward = ready_now && !nav_history.empty() && nav_index + 1 < nav_history.size();
  auto navigate = [state, workspace](const NavEntry& target, std::size_t index) {
    workspace->LeaveProvider([state, workspace, target, index] {
      workspace->nav_index = index;
      workspace->nav_stepping = true;
      workspace->compact_pane = CompactPane::Chat;
      workspace->show_cloud = target.cloud;
      if (target.settings) {
        workspace->settings_section = target.settings_section;
        workspace->show_settings = true;
      } else {
        workspace->show_settings = false;
        if (!target.session.empty() && state->active.Get().value != target.session) {
          state->Open(huxerui::agentkit::SessionId{target.session});
        }
      }
    });
  };

  View left_controls = compact ? View{} : Row {
    BrandMark(std::move(commands), ready_now),
    show_settings ? View{} : ActionIcon(shown ? app::images::ic_sidebar_close : app::images::ic_sidebar, app::strings::sidebar, [toggle] {
      toggle(CompactPane::Sessions);
    }, false, true, "toggle-sidebar", 28.0F),
    ActionIcon(app::images::ic_arrow_left, app::strings::nav_back, [workspace, nav_history, nav_index, navigate] {
      if (nav_index == 0 || nav_index >= nav_history.size()) return;
      const auto next = nav_index - 1;
      navigate(nav_history[next], next);
    }, false, can_back, "nav-back", 28.0F),
    ActionIcon(app::images::ic_arrow_right, app::strings::nav_forward, [workspace, nav_history, nav_index, navigate] {
      if (nav_history.empty() || nav_index + 1 >= nav_history.size()) return;
      const auto next = nav_index + 1;
      navigate(nav_history[next], next);
    }, false, can_forward, "nav-forward", 28.0F),
    ActionIcon(app::images::ic_search, app::strings::search_dialog_title, [dialogs] {
      dialogs.Show(SearchDialog);
    }, false, ready_now, "global-search", 28.0F),
  }.With(
      Spacing(4.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets{.right = 6.0F, .left = 10.0F})
  );
  View right_controls;
  if (!compact && ready_now && !show_settings && !show_cloud) {
    right_controls = Row {
      ActionIcon(show_right ? app::images::ic_sidebar_right_close : app::images::ic_sidebar_right, app::strings::right_sidebar, [toggle] {
        toggle(CompactPane::Tools);
      }, false, true, "toggle-right-sidebar", 28.0F),
    }.With(Padding(EdgeInsets{.right = 10.0F, .left = 6.0F}));
  }
  // Keep a drag target before the host supplies caption metrics, even in compact mode.
  return WindowTitleBar {
    std::move(left_controls),
    Spacer().With(Grow(), Frame{.height = 28.0F}),
    std::move(right_controls),
  }.With(
      Padding(EdgeInsets{.top = 6.0F, .right = 0.0F, .bottom = 2.0F, .left = 0.0F}),
      Spacing(0.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Background(theme.colors.surface_container_low)
  );
}

[[huxerui::composable]]
View CompactHeader(View center) {
  const auto workspace = UseService<Workspace>();
  const bool ready = UseService<AgentAppState>()->phase.Get() == Phase::Ready;
  const auto pane = workspace->compact_pane.Get();
  auto toggle = [workspace, pane](CompactPane target) {
    workspace->compact_pane = pane == target ? CompactPane::Chat : target;
  };
  return Row {
    ActionIcon(pane == CompactPane::Sessions ? app::images::ic_sidebar_close : app::images::ic_sidebar, app::strings::sidebar, [toggle] { toggle(CompactPane::Sessions); },
               false, ready, "toggle-sidebar", 44.0F),
    View(center).With(Grow()),
    ActionIcon(pane == CompactPane::Tools ? app::images::ic_sidebar_right_close : app::images::ic_sidebar_right, app::strings::right_sidebar, [toggle] { toggle(CompactPane::Tools); },
               false, ready, "toggle-right-sidebar", 44.0F),
  }.With(Frame{.height = kCompactHeaderHeight}, Spacing(4.0F), Padding(EdgeInsets::Symmetric(6.0F, 0.0F)),
         CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View MainTitleHeader() {
  const auto state = UseService<AgentAppState>();
  const auto& theme = UseTheme();
  const bool compact = UseCompactWorkspace();
  const auto placeholder = UseString(app::strings::new_conversation);
  std::string title = "Ariamist";
  std::string project_path;
  if (state->phase.Get() == Phase::Ready) {
    const auto active = state->active.Get();
    for (const auto& row : state->sessions.Get()) {
      if (row.id == active) {
        title = row.title_source == huxerui::agentkit::SessionTitleSource::Placeholder ? placeholder : row.title;
        break;
      }
    }
    const auto& tree = state->Projects();
    const auto project_id = tree.Of(active.value).project;
    if (!project_id.empty()) project_path = tree.Path(project_id);
  }
  View heading = Row {
    project_path.empty() ? View{} : Row {
      Text(project_path, TextRole::Label)
          .LineLimit(1)
          .Overflow(TextOverflow::StartEllipsis)
          .With(Foreground(theme.colors.on_surface_variant), Tooltip(project_path)),
      Text("/", TextRole::Label)
          .With(Foreground(WithAlpha(theme.colors.on_surface_variant, 0.55F))),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center), Frame{.max_width = compact ? 120.0F : 220.0F}),
    Text(title, TextRole::Title)
        .LineLimit(1)
        .Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Foreground(theme.colors.on_surface)),
  }.With(
      Frame{.height = kHeaderHeight},
      Spacing(6.0F),
      Padding(EdgeInsets::Symmetric(compact ? 0.0F : 18.0F, 0.0F)),
      CrossAlign(CrossAxisAlignment::Center),
      Background(theme.colors.surface)
  );
  if (compact) return CompactHeader(std::move(heading));
  return Column {
    std::move(heading),
    Divider().Key("main-header-divider"),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace ariamist
