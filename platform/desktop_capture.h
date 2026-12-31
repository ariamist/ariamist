#pragma once
#include "workspace/computer.h"
#include <huxerui/desktop_capture.h>
#include <thread>

namespace ariamist::desktop {

class DisplayCapture {
  std::unique_ptr<huxerui::desktop_capture::DesktopCaptureSession> session_;
  huxerui::Rect bounds_;

public:
  bool Start(std::stop_token stop) {
    using namespace huxerui::desktop_capture;
    for (auto& source : EnumerateSources()) {
      if (source.kind != CaptureSourceKind::Display || !source.desktop_bounds ||
          source.desktop_bounds->x != 0 || source.desktop_bounds->y != 0) continue;
      bounds_ = *source.desktop_bounds;
      session_ = DesktopCaptureSession::Start(source);
      if (!session_) return false;
      for (int i = 0; i < 100 && !stop.stop_requested(); ++i) {
        if (Image().HasValue()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      return false;
    }
    return false;
  }

  huxerui::Bitmap Image() const {
    if (session_) {
      if (auto frame = session_->LatestFrame(); frame && frame->desktop_bounds == bounds_) return frame->pixels;
    }
    return {};
  }

  int X(const ComputerAction& cmd) const { return int((cmd.x + .5) * bounds_.width / cmd.width); }
  int Y(const ComputerAction& cmd) const { return int((cmd.y + .5) * bounds_.height / cmd.height); }
};

} // namespace ariamist::desktop
