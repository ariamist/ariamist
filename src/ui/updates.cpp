#if ARIAMIST_DESKTOP
#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.updates;
import ariamist.agent;
#else
#include "updates/updates.h"
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace {

bool CanRestart(const AgentAppState& host) {
  if (host.busy || host.phase.Get() != Phase::Ready) return false;
  for (const auto& session : host.sessions.Get())
    if (session.active_run || session.queued_inputs) return false;
  return true;
}

Task<void> Restart(std::shared_ptr<Updates> updates, std::shared_ptr<AgentAppState> host, WindowHandle window) {
  auto can_restart = [host] { return host->CanRestartAsync(); };
  if (co_await updates->Install(can_restart)) window.Close();
}

StringResource Message(UpdateStep step) {
  using enum UpdateStep;
  switch (step) {
    case Unsupported: return app::strings::update_unsupported;
    case InvalidKey: return app::strings::update_key;
    case Checking: return app::strings::update_checking;
    case Current: return app::strings::update_current;
    case Available: return app::strings::update_available;
    case CheckOnly: return app::strings::update_metadata;
    case Managed: return app::strings::update_managed;
    case Downloading: return app::strings::update_downloading;
    case Ready: return app::strings::update_ready;
    case Installing: return app::strings::update_installing;
    case RateLimited: return app::strings::update_limited;
    case NetworkError: return app::strings::update_network;
    case VerificationError: return app::strings::update_verification;
    case InstallError: return app::strings::update_failed;
    case Updated: return app::strings::update_success;
    case RolledBack: return app::strings::update_rollback;
    case Idle: return app::strings::update_check;
  }
  return app::strings::update_unsupported;
}

} // namespace

[[huxerui::composable]]
View UpdateSettings() {
  using enum UpdateStep;
  auto updates = UseService<Updates>();
  auto host = UseService<AgentAppState>();
  auto dialog = UseDialog();
  auto window = UseWindow();
  auto tasks = UseApplicationTaskScope();
  const auto step = updates->step.Get();
  const bool busy = step == Checking || step == Downloading || step == Installing;
  const bool ready = step == Ready;
  const bool blocked = ready && !CanRestart(*host);
  const auto label = ready ? app::strings::update_restart :
                     step == Available ? app::strings::update_download : app::strings::update_check;
  const auto act = [=] {
    if (step == Available) tasks.Launch(updates->Download());
    else if (ready) {
      dialog.Show(app::strings::update_restart, app::strings::update_confirm,
                  app::strings::update_restart, app::strings::cancel,
                  [=] { tasks.Launch(Restart(updates, host, window)); });
    } else tasks.Launch(updates->Check());
  };
  View message;
  if (blocked) message = StatusBanner(BannerTone::Warning, app::strings::update_busy);
  else if (step == Downloading) message = Column {
    Text(StringVariant::Format(Message(step), std::to_string(updates->percent.Get())), TextRole::Label)
        .With(Foreground(UseTheme().colors.on_surface_variant)),
    ProgressBar(static_cast<float>(updates->percent.Get()) / 100.0F).With(Frame{.height = 4.0F}),
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch));
  else if (step == Available || step == Managed || step == CheckOnly || ready)
    message = StatusBanner(BannerTone::Info, StringVariant::Format(Message(step), updates->version.Get()));
  else if (step != Idle) {
    const auto tone = step == Updated ? BannerTone::Success
                    : (step == NetworkError || step == VerificationError || step == InstallError || step == InvalidKey)
                          ? BannerTone::Error
                          : (step == RolledBack || step == RateLimited) ? BannerTone::Warning
                          : BannerTone::Info;
    message = StatusBanner(tone, Message(step));
  }
  return Column {
    Divider(),
    Row {
      Text("Ariamist " ARIAMIST_VERSION, TextRole::Label)
          .With(Grow(), Foreground(UseTheme().colors.on_surface_variant)),
      SecondaryButton(label, act, !busy && !blocked && step != Unsupported && step != InvalidKey, "update-action"),
    }.With(Padding(EdgeInsets::Symmetric(2.0F, 2.0F)), CrossAlign(CrossAxisAlignment::Center)),
    std::move(message),
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace ariamist
#endif
