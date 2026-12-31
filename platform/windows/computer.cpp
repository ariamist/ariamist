#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../desktop_capture.h"
#include <windows.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#include <map>
#include <memory>

namespace ariamist {
namespace {
using Microsoft::WRL::ComPtr;

std::wstring Wide(const std::string& text) {
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), int(text.size()), nullptr, 0);
  std::wstring value(n, L'\0');
  if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), int(text.size()), value.data(), n);
  return value;
}

std::string ReadString(BSTR value) {
  if (!value) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, value, SysStringLen(value), nullptr, 0, nullptr, nullptr);
  std::string text(n, '\0');
  if (n) WideCharToMultiByte(CP_UTF8, 0, value, SysStringLen(value), text.data(), n, nullptr, nullptr);
  SysFreeString(value);
  return text;
}

struct Apartment {
  HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

struct Control {
  std::vector<int> id;
  std::string label;
  bool operator==(const Control&) const = default;
};

Control Describe(IUIAutomationElement* element) {
  BOOL password = TRUE, hidden = TRUE;
  int pid = 0;
  if (FAILED(element->get_CurrentProcessId(&pid)) || !pid || DWORD(pid) == GetCurrentProcessId() ||
      FAILED(element->get_CurrentIsPassword(&password)) || password ||
      FAILED(element->get_CurrentIsOffscreen(&hidden)) || hidden) return {};
  SAFEARRAY* array = nullptr;
  if (FAILED(element->GetRuntimeId(&array)) || !array) return {};
  Control result;
  LONG low, high;
  if (SUCCEEDED(SafeArrayGetLBound(array, 1, &low)) && SUCCEEDED(SafeArrayGetUBound(array, 1, &high))) {
    for (LONG i = low; i <= high; ++i) {
      int value;
      if (FAILED(SafeArrayGetElement(array, &i, &value))) break;
      result.id.push_back(value);
    }
  }
  SafeArrayDestroy(array);
  BSTR role = nullptr, name = nullptr;
  element->get_CurrentLocalizedControlType(&role);
  element->get_CurrentName(&name);
  result.label = ReadString(role) + " " + ReadString(name);
  return result;
}

bool External(HWND window) {
  DWORD pid = 0;
  return window && GetWindowThreadProcessId(window, &pid) && pid && pid != GetCurrentProcessId();
}

class WindowsComputer final : public ComputerDevice {
  desktop::DisplayCapture display_;
  HWND window_ = nullptr;
  std::vector<Control> controls_;

  ComputerResult Accessible(const ComputerAction& cmd, std::stop_token stop) {
    Apartment apartment;
    ComPtr<IUIAutomation> ui;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui)))) return {};
    HWND target = GetForegroundWindow();
    if (!External(target)) return {};
    bool read = cmd.action == "inspect";
    if (read) {
      controls_.clear();
      window_ = target;
    } else if (target != window_ || cmd.element <= 0 || size_t(cmd.element) > controls_.size()) return {};
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(ui->ElementFromHandle(target, &root)) || !root ||
        FAILED(ui->get_ControlViewWalker(&walker)) || !walker) return {};
    // Reacquire by runtime ID on each worker. Never carry COM pointers across apartments.
    std::vector<ComPtr<IUIAutomationElement>> queue{root};
    std::string text;
    for (size_t i = 0; i < queue.size() && !stop.stop_requested(); ++i) {
      auto element = queue[i];
      auto info = Describe(element.Get());
      if (info.id.empty()) continue;
      if (read) {
        if (info.label.size() < 512 && text.size() < 30000) {
          controls_.push_back(info);
          text += std::to_string(controls_.size()) + " " + info.label + "\n";
        }
      } else if (info == controls_[cmd.element - 1]) {
        BOOL enabled = FALSE;
        if (FAILED(element->get_CurrentIsEnabled(&enabled)) || !enabled) return {};
        if (cmd.action == "press") {
          ComPtr<IUIAutomationInvokePattern> invoke;
          if (SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) &&
              invoke && !stop.stop_requested() && target == GetForegroundWindow() && SUCCEEDED(invoke->Invoke()))
            return {"OK"};
        } else {
          ComPtr<IUIAutomationValuePattern> value;
          const auto content = Wide(cmd.text);
          if (content.empty()) return {};
          // UI Automation requires a length-prefixed BSTR owned by the caller.
          const std::unique_ptr<OLECHAR, decltype(&SysFreeString)> input(
              SysAllocStringLen(content.data(), static_cast<UINT>(content.size())), &SysFreeString);
          if (!input) return {};
          if (SUCCEEDED(element->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value))) &&
              value && !stop.stop_requested() && target == GetForegroundWindow() &&
              SUCCEEDED(value->SetValue(input.get()))) return {"OK"};
        }
        return {};
      }
      ComPtr<IUIAutomationElement> child;
      walker->GetFirstChildElement(element.Get(), &child);
      while (child && queue.size() < 160 && !stop.stop_requested()) {
        queue.push_back(child);
        ComPtr<IUIAutomationElement> next;
        walker->GetNextSiblingElement(child.Get(), &next);
        child = std::move(next);
      }
    }
    return {text};
  }

  static bool Key(WORD value, bool unicode) {
    INPUT pair[2]{};
    for (auto& input : pair) {
      input.type = INPUT_KEYBOARD;
      if (unicode) {
        input.ki.dwFlags = KEYEVENTF_UNICODE;
        input.ki.wScan = value;
      } else input.ki.wVk = value;
    }
    pair[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    return SendInput(2, pair, sizeof(INPUT)) == 2;
  }

public:
  bool Start(bool screen, std::stop_token stop) override {
    Apartment apartment;
    ComPtr<IUIAutomation> ui;
    return SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui))) &&
           (!screen || display_.Start(stop));
  }

  ComputerResult Perform(const ComputerAction& cmd, std::stop_token stop) override {
    if (stop.stop_requested()) return {};
    if (cmd.action == "inspect" || cmd.action == "press" || cmd.action == "set_text") return Accessible(cmd, stop);
    auto image = display_.Image();
    if (!image.HasValue()) return {};
    if (cmd.action == "screenshot") return {"", image};
    auto target = GetForegroundWindow();
    if (!External(target)) return {};
    if (cmd.action == "key") {
      static const std::map<std::string, WORD> keys = {
          {"Enter", VK_RETURN}, {"Escape", VK_ESCAPE}, {"Tab", VK_TAB}, {"Backspace", VK_BACK},
          {"Delete", VK_DELETE}, {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"Up", VK_UP}, {"Down", VK_DOWN},
          {"Home", VK_HOME}, {"End", VK_END}, {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"Space", VK_SPACE}};
      return {keys.contains(cmd.text) && Key(keys.at(cmd.text), false) ? "OK" : ""};
    }
    if (cmd.action == "type") {
      auto text = Wide(cmd.text);
      for (auto ch : text) {
        if (stop.stop_requested() || target != GetForegroundWindow() || !Key(ch, true)) return {};
      }
      return {text.empty() ? "" : "OK"};
    }
    POINT point{display_.X(cmd), display_.Y(cmd)};
    if (!External(WindowFromPoint(point)) || !SetCursorPos(point.x, point.y)) return {};
    bool right = cmd.action == "right_click", wheel = cmd.action == "scroll";
    INPUT pair[2]{};
    pair[0].type = pair[1].type = INPUT_MOUSE;
    pair[0].mi.dwFlags = wheel ? MOUSEEVENTF_WHEEL : right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    pair[1].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    if (wheel) pair[0].mi.mouseData = DWORD(-cmd.steps * WHEEL_DELTA);
    UINT count = wheel ? 1 : 2;
    for (int i = 0; i < (cmd.action == "double_click" ? 2 : 1); ++i) {
      if (stop.stop_requested() || !External(WindowFromPoint(point)) || SendInput(count, pair, sizeof(INPUT)) != count)
        return {};
    }
    return {"OK"};
  }
};
} // namespace

std::shared_ptr<ComputerDevice> DesktopComputer() { return std::make_shared<WindowsComputer>(); }
} // namespace ariamist
