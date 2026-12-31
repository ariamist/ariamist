#include "ui/shell.h"

#import <QuartzCore/QuartzCore.h>
#include <huxerui/macos/platform_registry.h>

namespace ariamist {

void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded) {
  NSWindow* native = huxerui::macos::GetPlatformWindow(window);
  // HuxerUI supplies the clear backing. Only the content layer should define the outline.
  native.hasShadow = NO;
  NSView* content = native.contentView;
  content.wantsLayer = YES;
  content.layer.cornerCurve = kCACornerCurveContinuous;
  content.layer.cornerRadius = rounded ? kWindowCornerRadius : 0;
  content.layer.masksToBounds = rounded;
}

} // namespace ariamist
