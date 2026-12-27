#pragma once
#if ARIAMIST_DESKTOP
#include <huxerui/app.h>
#include <functional>

namespace ariamist {
void InstallDiagnostics(huxerui::ApplicationContext& context);
huxerui::View FailureDetails(std::string report, std::function<bool(std::string_view)> copy);
}
#endif
