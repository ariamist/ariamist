#pragma once

#if ARIAMIST_DESKTOP
#include <huxerui/agentkit/runtime.h>
#include <huxerui/bitmap.h>
#include <huxerui/state.h>
#include <functional>
#include <stop_token>

namespace ariamist {

struct ComputerAction {
  std::string action;
  std::string text;
  int element = 0;
  int x = -1;
  int y = -1;
  int steps = 0;
  int width = 0, height = 0;
};

struct ComputerResult {
  std::string text;
  huxerui::Bitmap image;
};

/// One native desktop connection. All operations run serially on workers.
class ComputerDevice {
public:
  virtual ~ComputerDevice() = default;
  virtual bool Start(bool screen, std::stop_token stop) = 0;
  virtual ComputerResult Perform(const ComputerAction& action, std::stop_token stop) = 0;
};

std::shared_ptr<ComputerDevice> DesktopComputer();

struct ComputerSession {
  huxerui::agentkit::SessionId chat;
  huxerui::agentkit::ModelProviderRef model;
  std::string nonce = huxerui::agentkit::NewCommandId().value;
  bool screen = false;
  std::shared_ptr<ComputerDevice> device;
  std::stop_source revoke;
  std::stop_source operation;
  huxerui::WorkerSequence worker;
  huxerui::State<bool> ready{false};
  huxerui::State<bool> waiting{false};
  std::function<bool()> foreground;
};

} // namespace ariamist
#endif
