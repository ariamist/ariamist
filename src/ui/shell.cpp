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
  auto mark = Image(app::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 38.0F, .height = 38.0F});
#if ARIAMIST_ALPHA_VIDEO
  using namespace huxerui::alphavideo;
  auto playing = UseState(false);
  // The packaged clip has no audio track. Keep the GTK stream defaults before it opens.
  return Stack {
    std::move(mark).With(Padding(6.0F)),
    playing ? AlphaVideo(AlphaVideoSource::FromResource(app::raw::spark_mp4, AlphaPacking::RgbLeftAlphaRight),
                         AlphaVideoPlayback{.iterations = 1, .muted = false}, AlphaVideoViewOptions{.honor_reduced_motion = true})
        .On<AlphaVideoEvents::Completed>([playing] { playing = false; })
        .On<AlphaVideoEvents::Failed>([playing](const AlphaVideoError&) { playing = false; })
        .With(Frame{.width = 38.0F, .height = 38.0F}) : View{},
  }.With(Frame{.width = 38.0F, .height = 38.0F}).OnClick([playing] { playing = !playing; }).Key("spark");
#else
  return std::move(mark).With(Padding(6.0F));
#endif
}

struct Shell {
  std::optional<WindowHandle> window;
  bool hidden = false;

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
  window.OnCloseRequest([state, window] {
    return state->RequestClose([window] { window.Close(); });
  });
#if ARIAMIST_DESKTOP
  const auto tray = UseApplication().SystemTray();
  const auto updates = UseService<Updates>();
  const bool ready = state->phase.Get() == Phase::Ready;
  Lifecycle([updates, ready] {
    if (ready) UseApplicationTaskScope().Launch(updates->Startup());
  }, ready);
  const auto show_label = UseString(app::strings::show_app);
  const auto new_label = UseString(app::strings::new_chat);
  const auto quit_label = UseString(app::strings::quit_app);
  Lifecycle([tray, shell, state, show_label, new_label, quit_label] {
    tray.Show(app::images::ariamist, {
        .tooltip = "Ariamist",
        .menu = {
            MenuItem(show_label, [shell] { shell->Show(); }),
            MenuItem(new_label, [shell, state] {
              shell->Show();
              state->NewChat();
            }),
            MenuSection{},
            MenuItem(quit_label, [shell] {
              if (shell->window) shell->window->Close();
            }),
        },
    });
  }, show_label, new_label, quit_label);
  const bool available = tray.IsAvailable();
  Lifecycle([shell, available] {
    if (!available && shell->hidden) shell->Show();
  }, available);
  window.OnMinimizeRequest([shell, window, tray] {
    if (!tray.IsAvailable()) return false;
    shell->hidden = true;
    window.Hide();
    return true;
  });
#endif
  const auto workspace = UseService<Workspace>();
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const bool shown = compact ? workspace->compact_list.Get() : state->Preference("sidebar") != "hidden";
  std::string title = "Ariamist";
  const auto placeholder = UseString(app::strings::new_conversation);
  for (const auto& row : state->sessions.Get()) {
    if (row.id == state->active.Get())
      title = row.title_source == huxerui::agentkit::SessionTitleSource::Placeholder ? placeholder : row.title;
  }
  const auto model = state->MissingSelection() ? UseString(app::strings::choose_model)
                     : state->next->model && state->next->model->id.value == "ariamist.echo" ?
                         UseString(app::strings::local_echo) : state->model_label.Get();
  return WindowTitleBar {
    BrandMark(),
    Chip(app::strings::sidebar, shown).OnChanged([state, workspace, compact](bool show) {
      if (compact) workspace->compact_list = show;
      else state->SetPreference("sidebar", show ? "visible" : "hidden");
    }).Key("toggle-sidebar"),
    Text(title, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
    compact ? View{} : Text(model, TextRole::Label)
        .LineLimit(1)
        .Overflow(TextOverflow::Ellipsis)
        .With(Foreground(theme.colors.on_surface_variant)),
    Button(app::strings::new_chat)
        .OnClick([state, workspace] { workspace->compact_list = false; state->NewChat(); })
        .With(Enabled{state->phase.Get() == Phase::Ready && !state->busy}, Frame{.height = 32.0F}),
  }.With(
      Padding(EdgeInsets::Symmetric(14.0F, 8.0F)),
      Spacing(10.0F),
      Background(theme.colors.surface_container_low)
  );
}

} // namespace ariamist
