#pragma once

#include <huxerui/app.h>

namespace ariamist {

/// Install after the runtime service so tray commands use the normal close and new-chat paths.
void InstallShell(huxerui::ApplicationContext& context);
// The 14 DIP workbench card sits 8 DIP inside the window.
inline constexpr int kWindowCornerRadius = 22;
#if defined(_WIN32)
void ConfigureWindowFrame(const huxerui::WindowHandle& window);
bool IsExternalCloseRequest(const huxerui::WindowHandle& window);
#endif
void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded);
huxerui::View WorkspaceTitleBar();
huxerui::View CompactHeader(huxerui::View center);
huxerui::View MainTitleHeader();

} // namespace ariamist
