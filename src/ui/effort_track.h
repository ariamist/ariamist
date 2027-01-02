#pragma once

#include "ui/design.h"

#include <algorithm>
#include <cmath>

namespace ariamist {

// The native slider owns the thumb, focus, gestures and accessibility. Only the
// track is redrawn on animation frames, without recomposing the conversation.
struct EffortTrack {
  class Extension;
  static constexpr float thumb = 26.0F;
  static constexpr float rail_height = 20.0F;
  float progress;
  huxerui::Color background;
  huxerui::Color outline;
  huxerui::Color marker;
  bool operator==(const EffortTrack&) const = default;
};

class EffortTrack::Extension final : public huxerui::NodeExtension {
public:
  Extension(huxerui::ViewNode&, EffortTrack track) : track_(track) {}

  void Update(huxerui::ViewNode&, EffortTrack track) {
    if (track_ != track) InvalidatePaint(PaintInvalidation::Content);
    track_ = track;
  }

  FrameResult OnFrame(huxerui::ViewNode&, const huxerui::FrameInfo& frame) override {
    if (frame.reduced_motion || track_.progress <= 0.0F) return {};
    phase_ = static_cast<float>(std::fmod(frame.timestamp, 60.0));
    InvalidatePaint(PaintInvalidation::Content);
    return {.wake_after = 1.0 / 30.0};
  }

  void PaintBehindContent(const huxerui::ViewNode& node, huxerui::PaintContext& paint) const override {
    using namespace huxerui;
    const auto bounds = node.Bounds();
    const float width = bounds.width;
    if (width < thumb) return;
    const float y = bounds.height * 0.5F;
    const float end = thumb / 2 + (width - thumb) * track_.progress;
    const Rect rail{0, y - rail_height / 2, width, rail_height};
    const CornerRadii radius{rail_height / 2};
    paint.DrawRect(rail, track_.background, radius);
    paint.DrawBorder(rail, track_.outline, StrokeStyle{.width = 1.0F}, radius);
    if (track_.progress > 0.0F) {
      paint.PushClip(rail, radius);
      paint.PushClip({0, rail.y, end, rail.height});
      PaintFill(paint, {0, rail.y, end, rail.height});
      paint.PopClip();
      paint.PopClip();
    }
    paint.DrawCircle({thumb / 2, y}, 2.0F, WithAlpha(Color::White(), 0.38F));
    paint.DrawCircle({width - thumb / 2, y}, 2.0F, track_.marker);
  }

private:
  void PaintFill(huxerui::PaintContext& paint, huxerui::Rect fill) const {
    using namespace huxerui;
    const float strength = track_.progress;
    const auto green = Color::Rgb(65, 187, 115);
    const auto mint = Color::Rgb(74, 210, 145);
    const auto cyan = Color::Rgb(27, 185, 196);
    const auto violet = Color::Rgb(126, 100, 238);
    const auto white = Color::White();
    const float y = fill.y + fill.height / 2;
    // Start with an emerald fill, then introduce a traveling highlight,
    // brighter motes, and finally an aurora with four-point glints.
    paint.DrawRect(fill, LinearGradient{.stops = {
        {0, green}, {0.48F, strength > 0.72F ? cyan : mint}, {1, strength > 0.88F ? violet : green}}});
    const float sweep = std::fmod(phase_ * (strength > 0.72F ? 0.5F : 0.25F), 1.0F);
    const float glow = (sweep * 1.7F - 0.35F) * fill.width;
    paint.DrawRect({glow - 86, y - 34, 172, 68}, RadialGradient{.stops = {
        {0, WithAlpha(white, 0.08F + 0.18F * strength)}, {1, WithAlpha(white, 0)}}});
    if (strength < 0.4F) return;
    const int count = static_cast<int>(strength * strength * 26);
    for (int i = 0; i < count; ++i) {
      const float travel = std::fmod(0.618034F * i + phase_ * (3 + i % 4) / 60.0F, 1.0F);
      const float x = fill.width * travel;
      const float h = y + fill.height * 0.3F * std::sin(i * 7.3F + travel * 6.2831853F);
      const float pulse = 0.5F + 0.5F * std::cos(6.2831853F * (phase_ * 0.75F + i * 0.37F));
      const auto light = WithAlpha(white, strength * (0.24F + 0.56F * pulse));
      paint.DrawCircle({x, h}, 0.7F + 0.8F * pulse, light);
      if (strength > 0.72F && i % 5 == 0) {
        const float span = 1.6F + pulse * 2.8F;
        paint.DrawRect({x - span, h - 0.5F, 2 * span, 1}, light);
        paint.DrawRect({x - 0.5F, h - span, 1, 2 * span}, light);
      }
    }
  }

  EffortTrack track_;
  float phase_ = 0.0F;
};

} // namespace ariamist
