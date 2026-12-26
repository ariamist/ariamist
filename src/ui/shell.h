#pragma once

#include <huxerui/app.h>

namespace ariamist {

/// Install after the runtime service so tray commands use the normal close and new-chat paths.
void InstallShell(huxerui::ApplicationContext& context);
huxerui::View WorkspaceTitleBar();
huxerui::View CompactHeader(huxerui::View center);
huxerui::View MainTitleHeader();

} // namespace ariamist
