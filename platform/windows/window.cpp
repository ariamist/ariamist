#include "ui/shell.h"

#include <huxerui/windows/platform_registry.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <cmath>
#include <utility>

namespace ariamist {
namespace {

// The installer posts WM_CLOSE directly. The HuxerUI caption requests close
// before sending a native message, and Alt+F4 goes through SC_CLOSE.
thread_local HWND system_close = nullptr;
thread_local HWND external_close = nullptr;

LRESULT CALLBACK TrackClose(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, TrackClose, id);
  const bool system_command = message == WM_SYSCOMMAND && (wparam & 0xfff0U) == SC_CLOSE;
  if (!system_command && (message != WM_CLOSE || system_close == hwnd))
    return DefSubclassProc(hwnd, message, wparam, lparam);

  // OnCloseRequest runs synchronously. Restore the previous context even
  // when another window receives a nested close during dispatch.
  auto& current = system_command ? system_close : external_close;
  const auto previous = std::exchange(current, hwnd);
  const auto result = DefSubclassProc(hwnd, message, wparam, lparam);
  current = previous;
  return result;
}

} // namespace

bool IsExternalCloseRequest(const huxerui::WindowHandle& window) {
  return external_close && external_close == huxerui::windows::GetPlatformWindow(window);
}

void ConfigureWindowFrame(const huxerui::WindowHandle& window) {
  HWND hwnd = huxerui::windows::GetPlatformWindow(window);
  if (!hwnd) return;
  SetWindowSubclass(hwnd, TrackClose, 1, 0);

  // HuxerUI requests the system frame's smaller rounded outline. The window
  // region below must own all four corners, including the shadow boundary.
  const DWMNCRENDERINGPOLICY policy = DWMNCRP_DISABLED;
  DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));

  // These Windows 11 attributes are absent from older SDKs and ignored on Windows 10.
  constexpr DWORD corner_preference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
  constexpr DWORD border_color = 34; // DWMWA_BORDER_COLOR
  constexpr DWORD no_rounding = 1; // DWMWCP_DONOTROUND
  constexpr COLORREF no_border = 0xfffffffe; // DWMWA_COLOR_NONE
  DwmSetWindowAttribute(hwnd, corner_preference, &no_rounding, sizeof(no_rounding));
  DwmSetWindowAttribute(hwnd, border_color, &no_border, sizeof(no_border));
}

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
