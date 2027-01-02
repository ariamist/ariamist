#if ARIAMIST_DESKTOP
#include "updates/updates.h"

#include <cstdlib>

namespace ariamist {
namespace du = huxerui::desktopupdater;
using huxerui::Task;

du::GitHubReleasesSource ReleaseSource() {
  // A Web .tar.gz also looks like a portable desktop archive to the default matcher.
  return {.owner = "ariamist", .repo = "ariamist",
          .asset_filter = [](std::string_view name, du::PlatformKind platform, du::Architecture arch,
                             du::PackageFormat format) {
            using enum du::PackageFormat;
            if (format != WindowsSetupExe && format != MacOsDmg && format != LinuxAppImage) return false;
            const auto cpu = arch == du::Architecture::X64 ? "x86_64" : du::ToString(arch);
            const auto suffix = "-" + std::string(du::ToString(platform)) + "-" + std::string(cpu);
            return name.starts_with("ariamist-") && name.substr(0, name.rfind('.')).ends_with(suffix);
          }};
}

void InstallUpdates(huxerui::ApplicationContext& context) {
  du::Install(context);
  context.Provide(std::make_shared<Updates>(huxerui::UseService<du::DesktopUpdater>(), ARIAMIST_UPDATE_PUBLIC_KEY));
}

Updates::Updates(std::shared_ptr<du::DesktopUpdater> updater, std::string_view key)
    : updater_(std::move(updater)) {
  du::UpdaterConfig config{
      .current_version = du::SemVer::Parse(ARIAMIST_VERSION).value(),
      .source = ReleaseSource(),
  };
  config.verification.allowed_hosts = {"api.github.com", "github.com", "objects.githubusercontent.com",
                                       "release-assets.githubusercontent.com"};
  if (!key.empty()) {
    auto parsed = du::Ed25519PublicKey::FromBase64(key);
    if (!parsed) {
      step = UpdateStep::InvalidKey;
      return;
    }
    config.verification.public_keys.push_back(*parsed);
    signed_build_ = true;
  } else {
    // The library requires a key at Configure time. Metadata-only builds never
    // expose download or handoff, even when the feed contains a signature.
    config.verification.require_ed25519_signature = false;
  }
  if (!updater_->Configure(std::move(config)).Succeeded() || !updater_->Capabilities().can_check)
    step = UpdateStep::Unsupported;
}

Task<void> Updates::Startup() {
  if (started_ || !signed_build_ || step.Get() != UpdateStep::Idle) co_return;
  started_ = true;
  const auto report = updater_->LastUpdateReport();
  if (report.status == du::PostUpdateStatus::Succeeded && report.to_version == du::SemVer::Parse(ARIAMIST_VERSION)) {
    step = UpdateStep::Updated;
    co_await updater_->ConfirmUpdateHealthAsync();
  } else if (report.status == du::PostUpdateStatus::RolledBack) {
    step = UpdateStep::RolledBack;
  } else if (report.status == du::PostUpdateStatus::Failed) {
    step = UpdateStep::InstallError;
  }
}

Task<void> Updates::Check() {
  using enum UpdateStep;
  const auto current = step.Get();
  if (current == Unsupported || current == InvalidKey || current == Checking || current == Downloading ||
      current == Ready || current == Installing) co_return;
  step = Checking;
  release_.reset();
  staged_.reset();
  version = "";
  auto result = co_await updater_->CheckForUpdateAsync();
  if (!result.Succeeded()) {
    using enum du::UpdateErrorCode;
    const auto code = result.Error().code;
    const auto status = result.Error().http_status;
    if (status == 403 || status == 429) step = RateLimited;
    else if (code == NoCompatibleAsset) step = Current;
    else step = code == Network || code == HttpStatus || code == Timeout ? NetworkError : VerificationError;
  } else if (!result.Value().update_available || !result.Value().release) {
    step = Current;
  } else {
    release_ = std::move(result.Value().release);
    version = release_->version.ToString();
    auto caps = updater_->Capabilities();
    if (!caps.can_install || !caps.can_download || caps.install_origin != du::InstallOrigin::SelfManaged)
      step = Managed;
    else if (!signed_build_) step = CheckOnly;
    else if (caps.platform == du::PlatformKind::Linux) {
      // The Linux adapter can verify archives, but only hands off an AppImage.
      const char* app_image = std::getenv("APPIMAGE");
      step = app_image && *app_image && release_->asset.format == du::PackageFormat::LinuxAppImage
          ? Available : Managed;
    } else step = Available;
  }
}

Task<void> Updates::Download() {
  if (!signed_build_ || step.Get() != UpdateStep::Available || !release_ || !updater_->Capabilities().can_download)
    co_return;
  percent = 0;
  step = UpdateStep::Downloading;
  auto result = co_await updater_->DownloadAndVerifyAsync(*release_, [progress = percent](du::DownloadProgress p) {
    if (p.total_bytes && *p.total_bytes)
      progress = static_cast<int>(100 * p.downloaded_bytes / *p.total_bytes);
  });
  if (!result.Succeeded()) {
    step = UpdateStep::VerificationError;
    co_return;
  }
  staged_ = std::move(result).Value();
  step = UpdateStep::Ready;
}

Task<bool> Updates::Install(std::function<Task<bool>()> can_restart) {
  if (!signed_build_ || step.Get() != UpdateStep::Ready || !staged_ || !updater_->Capabilities().can_install ||
      !can_restart) co_return false;
  step = UpdateStep::Installing;
  // Let the normal window close path drain AgentKit and SQLite after handoff.
  du::InstallOptions options{.quit_application = false};
  options.before_quit = std::move(can_restart);
  auto result = co_await updater_->InstallAndRestartAsync(*staged_, std::move(options));
  if (!result.Succeeded()) {
    step = result.Error().code == du::UpdateErrorCode::InvalidState ? UpdateStep::Ready : UpdateStep::InstallError;
    co_return false;
  }
  co_return true;
}

} // namespace ariamist
#endif
