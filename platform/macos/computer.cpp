#include "../desktop_capture.h"
#include <ApplicationServices/ApplicationServices.h>
#include <unistd.h>
#include <map>

namespace ariamist {
namespace {

struct Release {
  void operator()(CFTypeRef value) const { CFRelease(value); }
};
using Value = std::unique_ptr<const void, Release>;

Value Attribute(AXUIElementRef node, CFStringRef key) {
  CFTypeRef value = nullptr;
  if (node) AXUIElementCopyAttributeValue(node, key, &value);
  return Value(value);
}

AXUIElementRef Element(CFTypeRef value) {
  if (!value || CFGetTypeID(value) != AXUIElementGetTypeID()) return nullptr;
  return (AXUIElementRef)value;
}

std::string String(AXUIElementRef node, CFStringRef key) {
  auto value = Attribute(node, key);
  if (!value || CFGetTypeID(value.get()) != CFStringGetTypeID()) return {};
  char buffer[512]{};
  if (!CFStringGetCString(static_cast<CFStringRef>(value.get()), buffer, sizeof(buffer), kCFStringEncodingUTF8)) return {};
  return buffer;
}

Value ActiveWindow() {
  Value system(AXUIElementCreateSystemWide());
  auto app = Attribute(Element(system.get()), kAXFocusedApplicationAttribute);
  pid_t pid;
  if (!Element(app.get()) || AXUIElementGetPid(Element(app.get()), &pid) != kAXErrorSuccess || pid == getpid()) return {};
  return Attribute(Element(app.get()), kAXFocusedWindowAttribute);
}

std::string Label(AXUIElementRef element) {
  auto role = String(element, kAXRoleAttribute);
  if (role.empty() || String(element, kAXSubroleAttribute) == "AXSecureTextField") return {};
  auto title = String(element, kAXTitleAttribute);
  if (title.empty()) title = String(element, kAXDescriptionAttribute);
  return role + " " + title;
}

class MacComputer final : public ComputerDevice {
  struct Control {
    Value node;
    std::string label;
  };
  desktop::DisplayCapture display_;
  Value window_;
  std::vector<Control> controls_;

  void Visit(AXUIElementRef node, int depth, std::string& text, std::stop_token stop) {
    if (!node || stop.stop_requested() || depth > 16 || controls_.size() >= 128 || text.size() > 30000) return;
    auto label = Label(node);
    if (label.empty()) return;
    controls_.push_back({Value(CFRetain(node)), label});
    text += std::to_string(controls_.size()) + " " + std::string(depth, ' ') + label + "\n";
    auto children = Attribute(node, kAXChildrenAttribute);
    if (!children || CFGetTypeID(children.get()) != CFArrayGetTypeID()) return;
    auto list = static_cast<CFArrayRef>(children.get());
    for (CFIndex i = 0; i < CFArrayGetCount(list) && i < 128 && !stop.stop_requested(); ++i)
      Visit(Element(CFArrayGetValueAtIndex(list, i)), depth + 1, text, stop);
  }

  ComputerResult Accessible(const ComputerAction& cmd, std::stop_token stop) {
    auto target = ActiveWindow();
    if (!target) return {};
    if (cmd.action == "inspect") {
      controls_.clear();
      window_ = std::move(target);
      std::string text;
      Visit(Element(window_.get()), 0, text, stop);
      return {text};
    }
    if (!window_ || !CFEqual(target.get(), window_.get()) || cmd.element < 1 ||
        size_t(cmd.element) > controls_.size()) return {};
    auto& control = controls_[cmd.element - 1];
    auto node = Element(control.node.get());
    if (Label(node) != control.label || stop.stop_requested()) return {};
    if (cmd.action == "press") return {AXUIElementPerformAction(node, kAXPressAction) == kAXErrorSuccess ? "OK" : ""};
    Value text(CFStringCreateWithCString(nullptr, cmd.text.c_str(), kCFStringEncodingUTF8));
    return {text && AXUIElementSetAttributeValue(node, kAXValueAttribute, text.get()) == kAXErrorSuccess ? "OK" : ""};
  }

  static bool Key(CGKeyCode key, const UniChar* chars = nullptr, size_t count = 0) {
    for (bool down : {true, false}) {
      auto event = CGEventCreateKeyboardEvent(nullptr, key, down);
      if (!event) return false;
      if (chars) CGEventKeyboardSetUnicodeString(event, count, chars);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    }
    return true;
  }

public:
  bool Start(bool screen, std::stop_token stop) override {
    const void* key = kAXTrustedCheckOptionPrompt;
    const void* yes = kCFBooleanTrue;
    Value options(CFDictionaryCreate(nullptr, &key, &yes, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    if (!AXIsProcessTrustedWithOptions(static_cast<CFDictionaryRef>(options.get())) || stop.stop_requested()) return false;
    return !screen || ((CGPreflightScreenCaptureAccess() || CGRequestScreenCaptureAccess()) && display_.Start(stop));
  }

  ComputerResult Perform(const ComputerAction& cmd, std::stop_token stop) override {
    if (stop.stop_requested() || !AXIsProcessTrusted()) return {};
    if (cmd.action == "inspect" || cmd.action == "press" || cmd.action == "set_text") return Accessible(cmd, stop);
    auto image = display_.Image();
    if (!image.HasValue()) return {};
    if (cmd.action == "screenshot") return {"", image};
    auto target = ActiveWindow();
    if (!target || stop.stop_requested()) return {};
    if (cmd.action == "key") {
      static const std::map<std::string, CGKeyCode> codes = {
          {"Enter", 36}, {"Escape", 53}, {"Tab", 48}, {"Backspace", 51}, {"Delete", 117}, {"Left", 123},
          {"Right", 124}, {"Up", 126}, {"Down", 125}, {"Home", 115}, {"End", 119}, {"PageUp", 116},
          {"PageDown", 121}, {"Space", 49}};
      return {codes.contains(cmd.text) && Key(codes.at(cmd.text)) ? "OK" : ""};
    }
    if (cmd.action == "type") {
      Value value(CFStringCreateWithCString(nullptr, cmd.text.c_str(), kCFStringEncodingUTF8));
      if (!value) return {};
      auto text = static_cast<CFStringRef>(value.get());
      for (CFIndex i = 0; i < CFStringGetLength(text); ) {
        UniChar chars[2]{CFStringGetCharacterAtIndex(text, i++)};
        size_t n = 1;
        if (CFStringIsSurrogateHighCharacter(chars[0]) && i < CFStringGetLength(text))
          chars[n++] = CFStringGetCharacterAtIndex(text, i++);
        auto current = ActiveWindow();
        if (!current || !CFEqual(target.get(), current.get()) || stop.stop_requested() || !Key(0, chars, n)) return {};
      }
      return {"OK"};
    }
    CGPoint point = CGPointMake(display_.X(cmd), display_.Y(cmd));
    Value system(AXUIElementCreateSystemWide());
    AXUIElementRef hit = nullptr;
    if (AXUIElementCopyElementAtPosition(Element(system.get()), point.x, point.y, &hit) != kAXErrorSuccess) return {};
    Value item(hit);
    pid_t pid;
    if (!hit || AXUIElementGetPid(hit, &pid) != kAXErrorSuccess || pid == getpid() || stop.stop_requested()) return {};
    bool right = cmd.action == "right_click";
    auto mouse = [&](CGEventType type, int clicks) {
      auto event = CGEventCreateMouseEvent(nullptr, type, point, right ? kCGMouseButtonRight : kCGMouseButtonLeft);
      if (!event) return false;
      CGEventSetIntegerValueField(event, kCGMouseEventClickState, clicks);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
      return true;
    };
    if (!mouse(kCGEventMouseMoved, 0)) return {};
    if (cmd.action == "scroll") {
      auto event = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 1, -cmd.steps);
      if (!event) return {};
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    } else {
      for (int i = 1; i <= (cmd.action == "double_click" ? 2 : 1); ++i) {
        if (stop.stop_requested() || !mouse(right ? kCGEventRightMouseDown : kCGEventLeftMouseDown, i) ||
            !mouse(right ? kCGEventRightMouseUp : kCGEventLeftMouseUp, i)) return {};
      }
    }
    return {"OK"};
  }
};
} // namespace

std::shared_ptr<ComputerDevice> DesktopComputer() { return std::make_shared<MacComputer>(); }
} // namespace ariamist
