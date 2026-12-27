#if ARIAMIST_DESKTOP
#include "storage/diagnostics.h"
#include "ui/diagnostics.h"
#include <app_resources.h>
#include <huxerui/huxerui.h>
#include <huxerui/composition_report.h>

namespace ariamist {
using namespace huxerui;

// The original window tree and its services have already been retired.
View FailureDetails(std::string report, std::function<bool(std::string_view)> copy) {
  return Scope([report = std::move(report), copy = std::move(copy)] {
    auto expanded = UseState(false);
    auto copied = UseState(false);
    auto skipped = UseState(0);
    auto tasks = UseTaskScope();
    const TextStyle body{.foreground = Color::White()};
    std::vector<View> content{
      Row {
        Button(expanded.Get() ? app::strings::failure_collapse : app::strings::failure_details)
            .OnClick([expanded] { expanded = !expanded.Get(); }).Key("failure-details"),
        Button(copied.Get() ? app::strings::msg_copied : app::strings::failure_copy)
            .OnClick([copy, report, copied] { copied = copy(report); })
            .With(Enabled(static_cast<bool>(copy))).Key("failure-copy"),
      }.With(Spacing(10.0F))
    };
    if (expanded.Get()) content.push_back(Text(report).Style(body));
    if (diagnostics::CanSkip()) {
      if (skipped.Get() == 1) {
        content.push_back(Text(app::strings::failure_skipped).Style(body));
      } else {
        content.push_back(Button(app::strings::failure_skip).OnClick([tasks, skipped] {
          tasks.Launch([skipped]() -> Task<void> {
            skipped = co_await RunWorker(diagnostics::SkipOnRestart) ? 1 : -1;
          });
        }).Key("failure-skip"));
        if (skipped.Get() < 0) content.push_back(Text(app::strings::failure_skip_failed).Style(body));
      }
    }
    return Column(std::move(content)).With(Spacing(10.0F));
  });
}

void InstallDiagnostics(ApplicationContext& context) {
  auto service = std::make_shared<CompositionReport>();
  service->report = diagnostics::Report;
  service->details = [](std::string report) {
    auto clipboard = UseApplication().Clipboard();
    if (!clipboard) return FailureDetails(std::move(report), {});
    return FailureDetails(std::move(report), [clipboard](std::string_view text) { return clipboard->WriteText(text); });
  };
  context.Provide(std::move(service));
  const auto path = UseApplication().Directories().data_directory.Path();
  std::filesystem::path directory(std::u8string(path.begin(), path.end()));
#ifdef _WIN32
  directory = directory.parent_path();
#endif
  diagnostics::Start(directory / "logs");
  diagnostics::InstallTerminationHandler();
#ifdef _WIN32
  diagnostics::InstallWindowsExceptionHandler(directory / "logs");
#endif
}
} // namespace ariamist
#endif
