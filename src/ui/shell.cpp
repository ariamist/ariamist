#include "ui/design.h"
#include "ui/shell.h"
#include "ui/workspace.h"

#include <app_resources.h>
#if ARIAMIST_ALPHA_VIDEO
#include <huxerui/alphavideo.h>
#endif
#include <huxerui/huxerui.h>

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
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const bool shown = compact ? workspace->compact_list.Get() : state->Preference("sidebar") != "hidden";
  std::string title = "Ariamist";
  const auto placeholder = UseString(app::strings::new_conversation);
  for (const auto& row : state->sessions.Get()) {
    if (row.id == state->active.Get())
      title = row.title_source == huxerui::agentkit::SessionTitleSource::Placeholder ? placeholder : row.title;
  }
  const bool show_settings = state->phase.Get() == Phase::Ready && workspace->show_settings.Get();
  const bool show_right = state->phase.Get() == Phase::Ready && !show_settings && workspace->show_right_sidebar.Get();
  const bool wide_sidebar = state->phase.Get() == Phase::Ready && !compact && (shown || show_settings);
  View left_controls = Row {
    BrandMark(),
    ActionIcon(app::images::ic_sidebar, app::strings::sidebar, [state, workspace, compact, shown] {
      const bool next = !shown;
      if (compact) workspace->compact_list = next;
      else state->SetPreference("sidebar", next ? "visible" : "hidden");
    }, shown, true, "toggle-sidebar", 28.0F),
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center));
  if (wide_sidebar) {
    left_controls = std::move(left_controls).With(
        Frame{.width = 248.0F},
        Padding(EdgeInsets{.right = 4.0F, .left = 8.0F})
    );
  } else {
    left_controls = std::move(left_controls).With(
        Padding(EdgeInsets{.right = 6.0F, .left = 8.0F})
    );
  }
  View title_group = show_settings
      ? Row {
          Spacer(),
        }.With(Grow(), Padding(EdgeInsets{.right = 10.0F, .left = compact ? 2.0F : 4.0F}))
      : Row {
          Text(title, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
              .With(Grow(), Foreground(theme.colors.on_surface)),
          state->phase.Get() == Phase::Ready
              ? ActionIcon(app::images::ic_sidebar_right, app::strings::right_sidebar, [workspace, compact] {
                  const bool next = !workspace->show_right_sidebar.Get();
                  workspace->show_right_sidebar = next;
                  if (compact && next) workspace->compact_list = false;
                }, show_right, true, "toggle-right-sidebar", 28.0F)
              : View{},
        }.With(
            Grow(),
            Spacing(8.0F),
            CrossAlign(CrossAxisAlignment::Center),
            Padding(EdgeInsets{.right = 10.0F, .left = compact ? 2.0F : 4.0F})
        );
  return WindowTitleBar {
    std::move(left_controls),
    std::move(title_group),
  }.With(
      Padding(EdgeInsets{.top = 6.0F, .right = 0.0F, .bottom = 4.0F, .left = 0.0F}),
      Spacing(0.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Background(theme.colors.surface_container_low)
  );
}

} // namespace ariamist
