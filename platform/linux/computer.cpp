#include <map>
#include "portal.h"
#include <gdk/gdk.h>
#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#if __has_include(<X11/extensions/XTest.h>)
#include <X11/extensions/XTest.h>
#else
// Some GTK SDKs ship the runtime library without the XTest extension header.
extern "C" int XTestFakeKeyEvent(Display*, unsigned, int, unsigned long);
extern "C" int XTestFakeButtonEvent(Display*, unsigned, int, unsigned long);
extern "C" int XTestFakeMotionEvent(Display*, int, int, int, unsigned long);
#endif

namespace ariamist {
namespace {
class LinuxComputer final : public ComputerDevice {
  desktop::Accessibility accessible_;
  desktop::Portal portal_;
  Display* display_ = nullptr;
  int width_ = 0, height_ = 0;
  bool screen_ = false;

  huxerui::Bitmap Capture(std::stop_token stop) {
    if (!display_) return portal_.Capture(stop);
    XWindowAttributes attr{};
    auto root = DefaultRootWindow(display_);
    if (!XGetWindowAttributes(display_, root, &attr) || attr.width <= 0 || attr.height <= 0 ||
        attr.width > 16384 || attr.height > 16384) return {};
    width_ = attr.width;
    height_ = attr.height;
    auto* image = XGetImage(display_, root, 0, 0, width_, height_, AllPlanes, ZPixmap);
    if (!image) return {};
    huxerui::Bytes pixels(size_t(width_) * height_ * 4);
    auto component = [](unsigned long value, unsigned long mask) {
      return mask ? std::byte((uint64_t(value & mask) * 255) / mask) : std::byte{};
    };
    auto p = pixels.begin();
    for (int y = 0; y < height_ && !stop.stop_requested(); ++y) {
      for (int x = 0; x < width_; ++x) {
        auto value = XGetPixel(image, x, y);
        *p++ = component(value, image->red_mask);
        *p++ = component(value, image->green_mask);
        *p++ = component(value, image->blue_mask);
        *p++ = std::byte{255};
      }
    }
    XDestroyImage(image);
    return huxerui::Bitmap::CopyPixels(width_, height_, pixels, width_ * 4, huxerui::Bitmap::PixelFormat::Rgba8888);
  }

  bool Key(unsigned sym) {
    if (!display_) return portal_.Key(sym);
    auto code = XKeysymToKeycode(display_, sym);
    if (!code) return false;
    bool shift = XkbKeycodeToKeysym(display_, code, 0, 0) != sym;
    if (shift && XkbKeycodeToKeysym(display_, code, 0, 1) != sym) return false;
    auto modifier = XKeysymToKeycode(display_, XK_Shift_L);
    if (shift) XTestFakeKeyEvent(display_, modifier, True, 0);
    bool ok = XTestFakeKeyEvent(display_, code, True, 0);
    XTestFakeKeyEvent(display_, code, False, 0);
    if (shift) XTestFakeKeyEvent(display_, modifier, False, 0);
    XSync(display_, False);
    return ok;
  }

  bool Pointer(const ComputerAction& cmd, std::stop_token stop) {
    if (!display_) return portal_.Pointer(cmd, stop);
    XWindowAttributes attr{};
    if (!XGetWindowAttributes(display_, DefaultRootWindow(display_), &attr) ||
        attr.width != width_ || attr.height != height_) return false;
    if (!XTestFakeMotionEvent(display_, DefaultScreen(display_), int((cmd.x + 0.5) * width_ / cmd.width),
                              int((cmd.y + 0.5) * height_ / cmd.height), 0)) return false;
    bool scroll = cmd.action == "scroll";
    int button = scroll ? (cmd.steps > 0 ? 5 : 4) : cmd.action == "right_click" ? 3 : 1;
    int count = scroll ? std::abs(cmd.steps) : cmd.action == "double_click" ? 2 : 1;
    for (int i = 0; i < count; ++i) {
      if (stop.stop_requested() || !XTestFakeButtonEvent(display_, button, True, 0)) return false;
      XTestFakeButtonEvent(display_, button, False, 0);
      XSync(display_, False);
    }
    return true;
  }

public:
  ~LinuxComputer() override { if (display_) XCloseDisplay(display_); }

  bool Start(bool screen, std::stop_token stop) override {
    auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    bool accessible = bus && accessible_.Start(bus);
    if (screen && !stop.stop_requested()) {
      if (g_getenv("WAYLAND_DISPLAY") || g_strcmp0(g_getenv("XDG_SESSION_TYPE"), "wayland") == 0) {
        screen_ = bus && portal_.Start(bus, stop);
      } else {
        display_ = XOpenDisplay(nullptr);
        int opcode, event, error;
        screen_ = display_ && XQueryExtension(display_, "XTEST", &opcode, &event, &error);
      }
    }
    g_clear_object(&bus);
    return !stop.stop_requested() && (screen ? screen_ : accessible);
  }

  ComputerResult Perform(const ComputerAction& cmd, std::stop_token stop) override {
    if (stop.stop_requested()) return {};
    if (cmd.action == "inspect" || cmd.action == "press" || cmd.action == "set_text")
      return accessible_.Perform(cmd, stop);
    if (!screen_) return {};
    if (cmd.action == "screenshot") return {"", Capture(stop)};
    if (cmd.action == "key") {
      static const std::map<std::string, unsigned> keys = {
          {"Enter", XK_Return}, {"Escape", XK_Escape}, {"Tab", XK_Tab}, {"Backspace", XK_BackSpace},
          {"Delete", XK_Delete}, {"Left", XK_Left}, {"Right", XK_Right}, {"Up", XK_Up}, {"Down", XK_Down},
          {"Home", XK_Home}, {"End", XK_End}, {"PageUp", XK_Page_Up}, {"PageDown", XK_Page_Down}, {"Space", XK_space}};
      return {keys.contains(cmd.text) && Key(keys.at(cmd.text)) ? "OK" : ""};
    }
    if (cmd.action == "type") {
      if (!g_utf8_validate(cmd.text.c_str(), cmd.text.size(), nullptr)) return {};
      for (auto* p = cmd.text.c_str(); *p; p = g_utf8_next_char(p)) {
        if (stop.stop_requested() || !Key(gdk_unicode_to_keyval(g_utf8_get_char(p)))) return {};
      }
      return {"OK"};
    }
    return {Pointer(cmd, stop) ? "OK" : ""};
  }
};
} // namespace

std::shared_ptr<ComputerDevice> DesktopComputer() { return std::make_shared<LinuxComputer>(); }
} // namespace ariamist
