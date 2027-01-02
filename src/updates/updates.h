#pragma once

#include <huxerui/desktopupdater.h>
#include <huxerui/state.h>

namespace ariamist {

huxerui::desktopupdater::GitHubReleasesSource ReleaseSource();

enum class UpdateStep {
  Idle, Unsupported, InvalidKey, Checking, Current, Available, CheckOnly, Managed, Downloading,
  Ready, Installing, RateLimited, NetworkError, VerificationError, InstallError, Updated, RolledBack
};

/// Application-scoped operations survive closing and reopening Settings.
class Updates final {
public:
  Updates(std::shared_ptr<huxerui::desktopupdater::DesktopUpdater> updater, std::string_view verification_key);
  huxerui::Task<void> Startup();
  huxerui::Task<void> Check();
  huxerui::Task<void> Download();
  huxerui::Task<bool> Install(std::function<huxerui::Task<bool>()> can_restart);

  huxerui::State<UpdateStep> step{UpdateStep::Idle};
  huxerui::State<std::string> version{std::string{}};
  huxerui::State<int> percent{0};

private:
  std::shared_ptr<huxerui::desktopupdater::DesktopUpdater> updater_;
  bool signed_build_ = false;
  bool started_ = false;
  std::optional<huxerui::desktopupdater::ReleaseInfo> release_;
  std::optional<huxerui::desktopupdater::StagedUpdate> staged_;
};

void InstallUpdates(huxerui::ApplicationContext& context);

} // namespace ariamist
