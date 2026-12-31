#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_DESKTOP
#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

[[huxerui::composable]]
View ComputerBanner() {
  auto state = UseService<AgentAppState>();
  auto grant = state->computer.Get();
  auto window = UseWindow();
  const bool valid = grant && state->phase.Get() == Phase::Ready && grant->chat == state->active.Get() &&
                     grant->model == state->next->model && !UseService<Workspace>()->sharing.Get();
  window.OnLifecycleChanged([state](WindowLifecycleState value) {
    if (value == WindowLifecycleState::Background) state->StopComputer();
    if (value == WindowLifecycleState::Active) {
      if (auto current = state->computer.Get()) current->operation.request_stop();
    }
  }, state);
  Lifecycle([state, grant, valid, window]() -> std::function<void()> {
    if (!grant) return [] {};
    if (!valid || window.LifecycleState() == WindowLifecycleState::Background) {
      state->StopComputer();
      return [] {};
    }
    return [state, grant] {
      if (state->computer.Get() == grant) state->StopComputer();
    };
  }, grant, valid);
  // On hosts with non-activating top-level windows the stop button can
  // stay above a maximized target without taking keyboard focus from it.
  const bool floating = valid && grant->ready && window.LifecycleState() == WindowLifecycleState::Inactive;
  Lifecycle([app = UseApplication(), window, state, grant, floating]() -> std::function<void()> {
    const auto support = app.WindowSupport();
    if (!floating || !app.SupportsMultipleWindows() || !support.always_on_top ||
        !support.non_activating || !support.position_control) return [] {};
    auto display = window.CurrentDisplay();
    if (!display) return [] {};
    auto area = display->work_area;
    auto stop = [state, grant] {
      if (state->computer.Get() == grant) state->StopComputer();
    };
    try {
      auto button = app.OpenWindow([stop] {
        return Button(app::strings::computer_stop).OnClick(stop).With(Frame{.width = 144.0F, .height = 40.0F});
      }, {
          .title = "Ariamist", .initial_size = {144.0F, 40.0F},
          .initial_position = Point{area.x + area.width - 160.0F, area.y + 16.0F},
          .chrome_mode = WindowChromeMode::None, .always_on_top = true, .activatable = false, .resizable = false,
      });
      return [button] { if (button.IsOpen()) button.Close(); };
    } catch (const std::runtime_error&) {
      // A window manager can decline creation. The in-app stop bar stays mounted.
      return [] {};
    }
  }, grant, floating);
  if (!valid) return View{};
  const auto& theme = UseTheme();
  return Row {
    Icon(app::images::ic_computer, 17.0F, theme.colors.primary),
    Text(!grant->ready ? app::strings::computer_starting : grant->waiting ? app::strings::computer_focus :
         app::strings::computer_active, TextRole::Label).With(Grow()),
    SecondaryButton(app::strings::computer_stop, [state] { state->StopComputer(); }, true, "computer-stop")
        .With(Foreground(theme.colors.error)),
  }.With(Padding(EdgeInsets::Symmetric(12.0F, 4.0F)), Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center),
         Background(theme.colors.surface_container_high));
}

[[huxerui::composable]]
View ComputerSettings() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto window = UseWindow();
  auto grant = state->computer.Get();
  auto screen = UseState(false);
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  const auto& theme = UseTheme();
  const bool available = state->CanControlComputer() && !workspace->sharing.Get() && snapshot &&
      !snapshot->summary.active_run && !snapshot->summary.pending_interactions && !snapshot->summary.queued_inputs;
  const bool vision = state->CanUseImages();
  const bool share_screen = grant ? grant->screen : (vision && screen);
  return Column {
    SectionTitle(share_screen ? app::strings::computer_both : app::strings::computer_accessibility),
    Text(app::strings::computer_desc, TextRole::Label),
    Divider(),
    SettingRow(app::strings::computer_screen,
        Switch(share_screen).OnChanged([screen](bool on) { screen = on; })
            .With(Enabled{vision && !grant}).Key("computer-screen"),
        vision ? app::strings::computer_screen_desc : app::strings::computer_no_images),
    Text(app::strings::computer_scope, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
    state->computer_failed ? StatusBanner(BannerTone::Warning, app::strings::computer_failed) : View{},
    !available && !grant ? StatusBanner(BannerTone::Info, app::strings::computer_unavailable) : View{},
    !grant ? Row {
      Button(app::strings::computer_authorize).OnClick([state, workspace, window, share_screen] {
        if (workspace->sharing.Get()) return;
        state->StartComputer(DesktopComputer(), share_screen, [window] {
          return window.LifecycleState() != WindowLifecycleState::Inactive;
        });
      }).With(Enabled{available && !state->busy}).Key("computer-authorize"),
    } : View{},
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace ariamist
#endif
