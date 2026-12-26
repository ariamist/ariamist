#include "ui/design.h"
#include "ui/shell.h"
#include "ui/workspace.h"

#include <app_resources.h>
#if ARIAMIST_ALPHA_VIDEO
#include <huxerui/alphavideo.h>
#endif
#include <huxerui/huxerui.h>
#if defined(_WIN32) && ARIAMIST_DESKTOP
#include <huxerui/windows/platform_registry.h>
#include <dwmapi.h>
#endif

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
View WindowCaptionButton(ImageResource icon, StringVariant tooltip, std::function<void()> on_click,
                         bool danger, std::string key) {
  const auto& theme = UseTheme();
  auto hovered = UseState(false);
  const bool dark = theme.brightness == ThemeBrightness::Dark;
  const Color hover_neutral = WithAlpha(dark ? Color::Rgb(255, 255, 255) : Color::Rgb(0, 0, 0), dark ? 0.10F : 0.07F);
  const Color bg = hovered.Get()
      ? (danger ? WithAlpha(theme.colors.error, dark ? 0.18F : 0.14F) : hover_neutral)
      : Color::Transparent();
  const Color fg = hovered.Get() && danger ? theme.colors.error
                 : hovered.Get() ? theme.colors.on_surface
                 : theme.colors.on_surface_variant;
  return Row {
    Icon(icon, 14.0F, fg),
  }.With(
      MainAlign(MainAxisAlignment::Center),
      CrossAlign(CrossAxisAlignment::Center),
      Frame{.width = 28.0F, .height = 28.0F},
      CornerRadius(14.0F),
      Background(bg),
      Tooltip(std::move(tooltip))
  ).On<ViewEvents::Hover>([hovered](const HoverEvent& event) {
    hovered = event.type != HoverEventType::Leave;
  }).OnClick(std::move(on_click)).Key(std::move(key));
}

[[huxerui::composable]]
View BrandMark() {
  auto mark = Image(app::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 28.0F, .height = 28.0F});
#if ARIAMIST_ALPHA_VIDEO
  using namespace huxerui::alphavideo;
  auto playing = UseState(false);
  // The packaged clip has no audio track. Keep the GTK stream defaults before it opens.
  return Stack {
    std::move(mark).With(Padding(4.0F)),
    playing ? AlphaVideo(AlphaVideoSource::FromResource(app::raw::spark_mp4, AlphaPacking::RgbLeftAlphaRight),
                         AlphaVideoPlayback{.iterations = 1, .muted = false}, AlphaVideoViewOptions{.honor_reduced_motion = true})
        .On<AlphaVideoEvents::Completed>([playing] { playing = false; })
        .On<AlphaVideoEvents::Failed>([playing](const AlphaVideoError&) { playing = false; })
        .With(Frame{.width = 28.0F, .height = 28.0F}) : View{},
  }.With(Frame{.width = 28.0F, .height = 28.0F}).OnClick([playing] { playing = !playing; }).Key("spark");
#else
  return std::move(mark).With(Padding(4.0F));
#endif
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

} // namespace

void InstallShell(ApplicationContext& context) {
  auto shell = std::make_shared<Shell>();
  context.Provide(shell);
  context.Provide(std::make_shared<Workspace>());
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
    return [shell] { shell->window.reset(); };
  });
#if defined(_WIN32) && ARIAMIST_DESKTOP
  const bool win_maximized = window.IsMaximized();
  Lifecycle([window, win_maximized] {
    if (HWND hwnd = huxerui::windows::GetPlatformWindow(window)) {
      constexpr DWORD kCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
      constexpr DWORD kDoNotRound = 1;        // DWMWCP_DONOTROUND
      constexpr DWORD kRound = 2;             // DWMWCP_ROUND
      const DWORD preference = win_maximized ? kDoNotRound : kRound;
      DwmSetWindowAttribute(hwnd, kCornerPreference, &preference, sizeof(preference));
    }
  }, win_maximized);
#endif
  const auto workspace = UseService<Workspace>();
  const bool tray_pref = state->Preference("tray_enabled") != "off";
  const bool min_to_tray = state->Preference("minimize_to_tray") != "off";
  const bool close_to_tray = state->Preference("close_action") == "tray";
#if ARIAMIST_DESKTOP
  const auto tray = UseApplication().SystemTray();
  const auto updates = UseService<Updates>();
  const bool ready = state->phase.Get() == Phase::Ready;
  const bool available = tray.IsAvailable();
  const bool tray_active = tray_pref && available;
  window.OnCloseRequest([state, shell, window, tray, tray_pref, close_to_tray] {
    if (!shell->force_quit && tray_pref && close_to_tray && tray.IsAvailable()) {
      shell->hidden = true;
      window.Hide();
      return false;
    }
    shell->force_quit = false;
    return state->RequestClose([window] { window.Close(); });
  });
  Lifecycle([updates, ready] {
    if (ready) UseApplicationTaskScope().Launch(updates->Startup());
  }, ready);
  const auto show_label = UseString(app::strings::show_app);
  const auto new_label = UseString(app::strings::new_chat);
  const auto quit_label = UseString(app::strings::quit_app);
  Lifecycle([tray, shell, state, workspace, tray_pref, show_label, new_label, quit_label] {
    if (!tray_pref) {
      tray.Hide();
      if (shell->hidden) shell->Show();
      return;
    }
    tray.Show(app::images::ariamist, {
        .tooltip = "Ariamist",
        .menu = {
            MenuItem(show_label, [shell] { shell->Show(); }),
            MenuItem(new_label, [shell, state, workspace] {
              shell->Show();
              workspace->show_settings = false;
              state->NewChat();
            }),
            MenuSection{},
            MenuItem(quit_label, [shell] {
              shell->force_quit = true;
              if (shell->window) shell->window->Close();
            }),
        },
    });
  }, tray_pref, show_label, new_label, quit_label);
  Lifecycle([shell, tray_active] {
    if (!tray_active && shell->hidden) shell->Show();
  }, tray_active);
  window.OnMinimizeRequest([shell, window, tray, tray_pref, min_to_tray] {
    if (!tray_pref || !min_to_tray || !tray.IsAvailable()) return false;
    shell->hidden = true;
    window.Hide();
    return true;
  });
#else
  window.OnCloseRequest([state, window] {
    return state->RequestClose([window] { window.Close(); });
  });
#endif
  const bool compact = UseCompactWorkspace();
  const bool shown = state->Preference("sidebar") != "hidden";
  const bool ready_now = state->phase.Get() == Phase::Ready;
  const bool show_settings = ready_now && workspace->show_settings.Get();
  const bool show_right = workspace->show_right_sidebar.Get();
  const auto active_id = state->active.Get();
  const int active_section = workspace->settings_section.Get();
  auto dialogs = UseDialog();

  Lifecycle([workspace, ready_now, show_settings, active_id, active_section] {
    if (!ready_now) return;
    const NavEntry current{show_settings, show_settings ? std::string{} : active_id.value,
                           show_settings ? active_section : 0};
    if (!show_settings && current.session.empty()) return;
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
  }, ready_now, show_settings, active_id, active_section);

  // Keep the window and navigation lifecycles above active across width changes.
#if !ARIAMIST_DESKTOP
  if (compact) return {};
#endif
  const auto nav_history = workspace->nav_history.Get();
  const auto nav_index = workspace->nav_index.Get();
  const bool can_back = ready_now && nav_index > 0 && nav_index < nav_history.size();
  const bool can_forward = ready_now && !nav_history.empty() && nav_index + 1 < nav_history.size();
  auto navigate = [state, workspace](const NavEntry& target) {
    workspace->nav_stepping = true;
    workspace->compact_pane = CompactPane::Chat;
    if (target.settings) {
      workspace->show_right_sidebar = false;
      workspace->settings_section = target.settings_section;
      workspace->show_settings = true;
    } else {
      workspace->show_settings = false;
      if (!target.session.empty() && state->active.Get().value != target.session) {
        state->Open(huxerui::agentkit::SessionId{target.session});
      }
    }
  };

  View left_controls = compact ? View{} : Row {
    BrandMark(),
    ActionIcon(app::images::ic_sidebar, app::strings::sidebar, [state, shown] {
      state->SetPreference("sidebar", shown ? "hidden" : "visible");
    }, shown, true, "toggle-sidebar", 28.0F),
    ActionIcon(app::images::ic_arrow_left, app::strings::nav_back, [workspace, nav_history, nav_index, navigate] {
      if (nav_index == 0 || nav_index >= nav_history.size()) return;
      const auto next = nav_index - 1;
      workspace->nav_index = next;
      navigate(nav_history[next]);
    }, false, can_back, "nav-back", 28.0F),
    ActionIcon(app::images::ic_arrow_right, app::strings::nav_forward, [workspace, nav_history, nav_index, navigate] {
      if (nav_history.empty() || nav_index + 1 >= nav_history.size()) return;
      const auto next = nav_index + 1;
      workspace->nav_index = next;
      navigate(nav_history[next]);
    }, false, can_forward, "nav-forward", 28.0F),
    ActionIcon(app::images::ic_search, app::strings::search_dialog_title, [dialogs] {
      dialogs.Show(SearchDialog);
    }, false, ready_now, "global-search", 28.0F),
  }.With(
      Spacing(4.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets{.right = 6.0F, .left = 10.0F})
  );
  std::vector<View> trailing;
  if (!compact && ready_now && !show_settings) {
    trailing.push_back(ActionIcon(app::images::ic_sidebar_right, app::strings::right_sidebar, [workspace, show_right] {
      workspace->show_right_sidebar = !show_right;
    }, show_right, true, "toggle-right-sidebar", 28.0F));
  }
#if ARIAMIST_DESKTOP && !defined(__APPLE__)
  const bool maximized = window.IsMaximized();
  trailing.push_back(WindowCaptionButton(app::images::ic_window_minimize, app::strings::window_minimize,
      [window] { window.Minimize(); }, false, "window-minimize"));
  trailing.push_back(WindowCaptionButton(
      maximized ? app::images::ic_window_restore : app::images::ic_window_maximize,
      maximized ? app::strings::window_restore : app::strings::window_maximize,
      [window] { window.ToggleMaximize(); }, false, "window-maximize"));
  trailing.push_back(WindowCaptionButton(app::images::ic_window_close, app::strings::window_close,
      [window] { window.Close(); }, true, "window-close"));
#endif
  View right_controls = trailing.empty()
      ? View{}
      : Row(std::move(trailing)).With(
            Spacing(4.0F),
            CrossAlign(CrossAxisAlignment::Center),
            Padding(EdgeInsets{.right = 10.0F, .left = 6.0F})
        );
  return WindowTitleBar {
    std::move(left_controls),
    Spacer().With(Grow()),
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
    ActionIcon(app::images::ic_sidebar, app::strings::sidebar, [toggle] { toggle(CompactPane::Sessions); },
               pane == CompactPane::Sessions, ready, "toggle-sidebar", 44.0F),
    View(center).With(Grow()),
    ActionIcon(app::images::ic_sidebar_right, app::strings::right_sidebar, [toggle] { toggle(CompactPane::Tools); },
               pane == CompactPane::Tools, ready, "toggle-right-sidebar", 44.0F),
  }.With(Spacing(4.0F), Padding(EdgeInsets::Symmetric(6.0F, 4.0F)), CrossAlign(CrossAxisAlignment::Center));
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
