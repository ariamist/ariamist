#include "ui/shell.h"

#include <huxerui/windows/platform_registry.h>
#include <cmath>

namespace ariamist {

void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded) {
  HWND hwnd = huxerui::windows::GetPlatformWindow(window);
  if (!hwnd) return;
  if (!rounded) {
    SetWindowRgn(hwnd, nullptr, TRUE);
    return;
  }
  RECT bounds{};
  if (IsIconic(hwnd) || !GetWindowRect(hwnd, &bounds)) return;
  const auto display = window.CurrentDisplay();
  const int diameter = static_cast<int>(std::lround(2 * kWindowCornerRadius * (display ? display->scale_factor : 1.0F)));
  // Win32 excludes the lower-right point and owns the region only on success.
  HRGN region = CreateRoundRectRgn(0, 0, bounds.right - bounds.left + 1, bounds.bottom - bounds.top + 1,
                                   diameter, diameter);
  if (region && !SetWindowRgn(hwnd, region, TRUE)) DeleteObject(region);
}

} // namespace ariamist
