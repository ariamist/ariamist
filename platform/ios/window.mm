#include "ui/shell.h"

#import <QuartzCore/QuartzCore.h>
#include <huxerui/ios/platform_registry.h>

namespace ariamist {

void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded) {
  UIWindow* native = huxerui::ios::GetPlatformWindow(window);
  native.opaque = NO;
  native.backgroundColor = UIColor.clearColor;
  UIView* content = native.rootViewController.view;
  content.layer.cornerCurve = kCACornerCurveContinuous;
  content.layer.cornerRadius = rounded ? kWindowCornerRadius : 0;
  content.layer.masksToBounds = rounded;
}

} // namespace ariamist
