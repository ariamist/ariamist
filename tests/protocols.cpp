#include "config/providers.h"
#include "updates/updates.h"

#include <huxerui/huxerui.h>

#include <cstdlib>
#include <iostream>

namespace test {
huxerui::Task<void> TestBrowserStorage(std::string mode);
huxerui::Task<void> TestPresets(std::string base, std::string token);
huxerui::Task<void> TestImages(std::string base, std::string token);
huxerui::Task<void> TestCatalog(std::string base, std::string token);
huxerui::Task<void> TestMcp(std::string base, std::string token);
huxerui::Task<void> TestWorkspace(std::string mode, std::string base, std::string token);
huxerui::Task<void> TestBindings(std::string mode, const std::string& base, const std::string& token);
}

namespace protocol_test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
int status = 1;
bool live_probe = false;

// Opt-in only. Never print endpoints, credentials, provider diagnostics or response bodies.
Task<void> ProbeEnvironment() {
  const char* token = std::getenv("ARIAMIST_API_KEY");
  const char* name = std::getenv("ARIAMIST_MODEL");
  const char* base = std::getenv("ARIAMIST_BASE_URL");
  if (!token || !*token || !name || !*name || !base || !std::string_view(base).starts_with("https://")) {
    std::cerr << "Set a model, API key and explicit HTTPS base URL.\n";
    co_return;
  }
  ariamist::ModelVersion config{{}, {"openai", name, "chat-completions", std::string(base)}, ""};
  auto result = co_await ariamist::ProbeAsync(std::move(config), token, {});
  if (!result.Succeeded()) {
    std::cerr << "Live probe failed, category " << static_cast<int>(result.Error().code) << '\n';
    co_return;
  }
  std::cout << "Live stream completed, text chunks " << result.Value().chunks << '\n';
  status = 0;
}

struct Adapter {
  const char* provider;
  const char* protocol;
};

constexpr Adapter adapters[] = {
    {"openai", "chat-completions"}, {"deepseek", "chat-completions"}, {"google", "chat-completions"},
    {"zhipu", "chat-completions"}, {"compatible", "chat-completions"}, {"anthropic", "messages"},
    {"openai", "responses"}, {"google", "generate-content"}, {"google", "interactions"},
};

Task<void> CancelAfterDelay(std::stop_source stop) {
  co_await Delay(std::chrono::milliseconds(200));
  stop.request_stop();
}

Task<void> TestUpdates(std::string base) {
  namespace du = huxerui::desktopupdater;
  using enum ariamist::UpdateStep;
  auto service = UseService<du::DesktopUpdater>();
  auto updates = UseService<ariamist::Updates>();
  if (updates->step.Get() != Idle || !base.starts_with("http://127.0.0.1:"))
    throw std::runtime_error("Unexpected test updater setup");
  du::UpdaterConfig config{
      .current_version = du::SemVer::Parse(ARIAMIST_VERSION).value(),
      .source = du::GitHubReleasesSource{.owner = "ariamist", .repo = "ariamist", .api_base_url = base},
      .verification = {.require_https = false, .allowed_hosts = {"127.0.0.1"}, .require_ed25519_signature = false},
  };
  if (!service->Configure(config).Succeeded()) throw std::runtime_error("Cannot configure test feed");
  const auto newer = service->Capabilities().can_install && std::string_view(ARIAMIST_UPDATE_PUBLIC_KEY).empty()
      ? CheckOnly : Managed;
  for (const auto expected : {Current, RateLimited, VerificationError, newer}) {
    co_await updates->Check();
    if (updates->step.Get() != expected) throw std::runtime_error("Unexpected result from update feed");
  }
  if (updates->version.Get() != "99.0.0") throw std::runtime_error("Wrong release version");
  if (newer == CheckOnly) {
    co_await updates->Download();
    if (updates->step.Get() != CheckOnly || co_await updates->Install({}))
      throw std::runtime_error("Unsigned build initiated an update");
  }
  // A feed with a valid digest and no signature cannot pass the distribution policy.
  config.verification.require_ed25519_signature = true;
  config.verification.public_keys.emplace_back();
  if (!service->Configure(std::move(config)).Succeeded()) throw std::runtime_error("Cannot configure signed test feed");
  co_await updates->Check();
  if (updates->step.Get() != VerificationError) throw std::runtime_error("Accepted an unsigned release");
}

Task<void> TestSignedUpdate(std::string mode, std::string base, std::string key) {
  namespace du = huxerui::desktopupdater;
  using enum ariamist::UpdateStep;
  auto service = UseService<du::DesktopUpdater>();
  ariamist::Updates updates(service, key);
  auto parsed = du::Ed25519PublicKey::FromBase64(key);
  if (!parsed || updates.step.Get() != Idle || !base.starts_with("http://127.0.0.1:"))
    throw std::runtime_error("Invalid signed update fixture");
  if (mode == "update-health" || mode == "update-rollback") {
    co_await updates.Startup();
    if (updates.step.Get() != (mode == "update-health" ? Updated : RolledBack))
      throw std::runtime_error("Missing post-update report");
    co_return;
  }
  du::UpdaterConfig config{
      .current_version = du::SemVer::Parse("0.0.1").value(),
      .source = du::GitHubReleasesSource{.owner = "ariamist", .repo = "ariamist", .api_base_url = base},
      .verification = {.require_https = false, .allowed_hosts = {"127.0.0.1"}, .public_keys = {*parsed}},
  };
  const bool relaunch = mode == "update-relaunch";
  if (relaunch) {
    // The launched executable uses "ariamist" instead of "ariamist_tests" as its cache identity.
    auto cache = UseApplication().Directories().cache_directory.Parent();
    if (!cache) throw std::runtime_error("Missing test cache");
    config.staging_directory = cache->Child("ariamist").Child("huxerui-updater");
  }
  if (!service->Configure(std::move(config)).Succeeded()) throw std::runtime_error("Invalid fixture feed");
  if (mode == "update-rejections") {
    for (auto result : {Current, VerificationError, Available, Available}) {
      co_await updates.Check();
      if (updates.step.Get() != result) throw std::runtime_error("Unexpected signed manifest result");
      if (result != Available) continue;
      co_await updates.Download();
      if (updates.version.Get() == "99.0.1") {
        if (updates.step.Get() != VerificationError) throw std::runtime_error("Accepted damaged download");
      } else {
        if (updates.step.Get() != Ready) throw std::runtime_error("Valid signed download was rejected");
        bool called = false;
        bool installed = co_await updates.Install([&called]() -> Task<bool> {
          called = true;
          co_return false;
        });
        if (!called || installed || updates.step.Get() != Ready) throw std::runtime_error("Ignored restart cancellation");
      }
    }
    co_return;
  }
  if (mode != "update-handoff" && !relaunch) throw std::runtime_error("Unknown update scenario");
  // Default tests never launch the fixture. Opt-in relaunch requires an exact
  // match to the local AppImage selected by the caller before starting the feed.
  auto check = co_await service->CheckForUpdateAsync();
  if (!check.Succeeded() || !check.Value().release || check.Value().release->version.ToString() != ARIAMIST_VERSION)
    throw std::runtime_error("Missing fixture release");
  auto download = co_await service->DownloadAndVerifyAsync(*check.Value().release);
  if (!download.Succeeded()) throw std::runtime_error("Failed to verify fixture release");
  const auto* expected = std::getenv("ARIAMIST_TEST_SHA256");
  if (relaunch && (!expected || std::string_view(expected).size() != 64 ||
                   download.Value().verified_sha256_hex != expected))
    throw std::runtime_error("Update is not the requested local build");
  du::InstallOptions options{.relaunch_after_install = relaunch, .quit_application = false};
  auto handoff = co_await service->InstallAndRestartAsync(download.Value(), std::move(options));
  if (!handoff.Succeeded()) throw std::runtime_error("Could not start the update helper");
  std::cout << "handoff" << std::endl;
  std::cin.get();
}

Task<void> TestProtocols() {
  std::string base = std::getenv("ARIAMIST_TEST_URL");
  std::string token = std::getenv("ARIAMIST_TEST_TOKEN");
  if (const auto* mode = std::getenv("ARIAMIST_TEST_MODE")) {
    if (std::string_view(mode).starts_with("web-")) co_await test::TestBrowserStorage(mode);
    else if (std::string_view(mode).starts_with("update-")) co_await TestSignedUpdate(mode, base, token);
    else if (std::string_view(mode) == "updates") co_await TestUpdates(base);
    else if (std::string_view(mode) == "presets") co_await test::TestPresets(base, token);
    else if (std::string_view(mode) == "images") co_await test::TestImages(base, token);
    else if (std::string_view(mode) == "catalog") co_await test::TestCatalog(base, token);
    else if (std::string_view(mode) == "mcp") co_await test::TestMcp(base, token);
    else if (std::getenv("ARIAMIST_TEST_FOLDER")) co_await test::TestWorkspace(mode, base, token);
    else co_await test::TestBindings(mode, base, token);
    status = 0;
    co_return;
  }
  for (const auto& adapter : adapters) {
    for (std::string scenario : {"success", "auth", "limit", "cancel", "truncated"}) {
      std::string path = std::string(adapter.protocol) + "/" + adapter.provider + "/" + scenario;
      ariamist::ModelVersion model{{}, {adapter.provider, "fixture-model", adapter.protocol, base + "/" + path}, ""};
      std::stop_source stop;
      if (scenario == "cancel") UseApplicationTaskScope().Launch(CancelAfterDelay(stop));
      auto response = co_await ariamist::ProbeAsync(model, token, stop.get_token());
      if (scenario == "success") {
        if (!response.Succeeded() || response.Value().chunks != 2 || !response.Value().capabilities.text_stream) {
          std::cerr << path << " failed: " << (response.Succeeded() ? "wrong stream" : response.Error().message) << '\n';
          co_return;
        }
      } else {
        using enum kit::ErrorCode;
        auto expected = scenario == "auth" ? PermissionDenied : scenario == "limit" ? RateLimited :
                        scenario == "cancel" ? AlreadyClosed : ProtocolError;
        if (response.Succeeded() || response.Error().code != expected) {
          std::cerr << path << " unexpected result: " << (response.Succeeded() ? "success" : response.Error().message) << '\n';
          co_return;
        }
      }
    }
  }
  status = 0;
}

Task<void> RunSuites(WindowHandle window) {
  try {
    if (live_probe) co_await ProbeEnvironment();
    else co_await TestProtocols();
  } catch (const std::exception& e) {
    std::cerr << (live_probe ? "Live probe failed" : e.what()) << '\n';
  }
  window.Close();
}

[[huxerui::composable]]
View ProtocolRunner() {
  auto window = UseWindow();
  Lifecycle([window] {
    UseApplicationTaskScope().Launch(RunSuites(window));
  });
  return Text(live_probe ? "Testing model connection" : "Testing local streaming protocols");
}

View Root() { return ProtocolRunner(); }
} // namespace

int RunProtocolTests(bool live) {
  using namespace protocol_test;
  live_probe = live;
  if (!live && (!std::getenv("ARIAMIST_TEST_URL") || !std::getenv("ARIAMIST_TEST_TOKEN"))) return 2;
  huxerui::Application app(Root, {.window = {.title = "Ariamist local test", .initial_size = {400, 120}},
                                 .show_debug_overlay = false, .application_hooks = {ariamist::InstallUpdates}});
  return huxerui::RunApplication() == 0 ? status : 1;
}
