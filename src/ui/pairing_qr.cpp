#include "ui/pairing_qr.h"

#if !defined(__EMSCRIPTEN__)
#include <stdexcept>

#if !ARIAMIST_DESKTOP
#include <app_resources.h>
#include <huxerui/camera.h>
#include <algorithm>
#include <atomic>
#include "ui/design.h"
#endif

namespace ariamist {
using namespace huxerui;

InvitationQr EncodeInvitation(const std::string& invitation) {
  try {
    return std::make_shared<qrcode::Symbol>(qrcode::Encode(invitation));
  } catch (const std::invalid_argument&) {
    return {};
  }
}

std::optional<std::string> DecodeInvitation(qrcode::ImageView frame) {
  try {
    auto result = qrcode::Decode(frame, {.formats = {qrcode::BarcodeFormat::QRCode}, .max_symbols = 1});
    if (result) return std::move(result->text);
  } catch (const std::invalid_argument&) {
    // A malformed frame can be skipped without ending the scan.
  }
  return {};
}

#if !ARIAMIST_DESKTOP
namespace {

// Camera planes are borrowed only for the duration of WithCpuPlanes.
std::optional<std::string> ReadCode(const camera::AnalysisFrameView& frame) {
  std::optional<std::string> code;
  auto mapped = frame.WithCpuPlanes([&](const auto& image, auto planes) {
    if (image.format != camera::AnalysisPixelFormat::Luma8 || planes.empty()) return;
    const auto& plane = planes.front();
    const auto [x, y, width, height] = image.visible;
    if (!width || !height || width > 8192 || height > 8192 ||
        x > plane.sample_width || width > plane.sample_width - x ||
        y > plane.sample_height || height > plane.sample_height - y ||
        plane.pixel_stride == 0 || plane.pixel_stride > 16 || plane.row_stride == 0 ||
        plane.row_stride > INT32_MAX || plane.row_stride < -INT32_MAX || plane.first_row_offset > INT32_MAX) return;
    const auto offset = [&](std::uint32_t row) {
      return static_cast<std::int64_t>(plane.first_row_offset) +
             static_cast<std::int64_t>(y + row) * plane.row_stride +
             static_cast<std::int64_t>(x) * static_cast<std::int64_t>(plane.pixel_stride);
    };
    const auto first = offset(0);
    const auto last = offset(height - 1);
    if (std::min(first, last) < 0 ||
        std::uint64_t(std::max(first, last)) + (width - 1) * plane.pixel_stride >= plane.bytes.size()) return;
    const std::span pixels(reinterpret_cast<const std::uint8_t*>(plane.bytes.data()), plane.bytes.size());
    if (plane.pixel_stride == 1 && plane.row_stride >= static_cast<int>(width)) {
      code = DecodeInvitation({pixels.subspan(first), static_cast<int>(width), static_cast<int>(height),
                               qrcode::PixelFormat::Gray8, static_cast<int>(plane.row_stride)});
    } else {
      qrcode::GrayImage packed{static_cast<int>(width), static_cast<int>(height),
                               std::vector<std::uint8_t>(width * height)};
      for (unsigned row = 0; row < height; ++row) {
        const auto* source = pixels.data() + offset(row);
        for (unsigned col = 0; col < width; ++col)
          packed.pixels[row * width + col] = source[col * plane.pixel_stride];
      }
      code = DecodeInvitation(packed.View());
    }
  });
  return mapped.Succeeded() ? code : std::nullopt;
}

[[huxerui::composable]]
View ScanPreview(std::function<void(std::string)> scanned, State<bool> failed) {
  auto tasks = UseTaskScope();
  constexpr camera::AnalysisOutputId output = 1;
  const auto profile = [](camera::AnalysisTransfers transfers) {
    return camera::AnalysisProfile{.outputs = {{.id = output, .representations = {{
      .access = camera::AnalysisAccess::Cpu,
      .formats = {camera::AnalysisPixelFormat::Luma8},
      .allowed_transfers = transfers,
    }}}}};
  };
  static const camera::AdvancedAnalysisOptions analysis{.preferred_profiles = {
      profile({}), profile({.cpu_copy = true}), profile({.cpu_copy = true, .conversion = true}),
      profile({.cpu_copy = true, .readback = true, .conversion = true}),
  }};
  auto session = camera::UseCamera({
      .facing = camera::Facing::Back,
      .preferred_capture_pixel_width = 1280, .preferred_capture_pixel_height = 720,
      .analysis = analysis,
  });
  const auto status = session.Status();
  const auto generation = status.analysis.generation;
  const bool unavailable = status.state == camera::SessionState::Failed ||
                           status.analysis.state == camera::AnalysisState::Unavailable;
  const bool ready = status.state == camera::SessionState::Running &&
                     status.analysis.state == camera::AnalysisState::Running && generation.has_value();
  Lifecycle([=]() -> std::function<void()> {
    if (unavailable) failed = true;
    if (!ready || unavailable) return [] {};
    auto accepting = std::make_shared<std::atomic<bool>>(true);
    auto result = session.SubscribeAnalysis({
        .output = output,
        .delivery = {.max_fps = 6.0},
        .on_frame = [tasks, accepting, generation, scanned, session](const camera::AnalysisFrameView& frame) {
          if (!accepting->load() || frame.Info().id.generation != generation) return;
          auto text = ReadCode(frame);
          if (!text || !accepting->exchange(false)) return;
          tasks.Post([session, generation, scanned, value = std::move(*text)] {
            if (session.Status().analysis.generation == generation) scanned(value);
          });
        },
    });
    if (!result.Succeeded()) {
      failed = true;
      return [] {};
    }
    auto subscription = std::make_shared<camera::AnalysisSubscription>(std::move(result).Value());
    return [subscription, accepting] {
      accepting->store(false);
      subscription->Cancel();
    };
  }, ready, unavailable, generation);
  return camera::CameraPreview(session, {.fit = ImageFit::Contain})
      .With(Frame{.height = std::clamp(UseWindow().ClientSize().height * 0.4F, 160.0F, 360.0F)},
            CornerRadius(UseTheme().shapes.medium), ClipChildren()).Key("device-camera");
}

} // namespace

[[huxerui::composable]]
View InvitationScanner(std::function<void(std::string)> scanned, std::function<void()> cancel) {
  auto granted = UseState(false);
  auto failed = UseState(false);
  auto tasks = UseTaskScope();
  Lifecycle([tasks, granted, failed] {
    tasks.Launch([granted, failed]() -> Task<void> {
      auto permission = co_await UseApplication().RequestPermissionAsync(Permission::Camera);
      if (permission == PermissionStatus::Granted) granted = true;
      else failed = true;
    });
  });
  return Column {
    failed ? StatusBanner(BannerTone::Warning, app::strings::device_camera_failed)
           : View(Text(app::strings::device_scan_hint, TextRole::Label)),
    granted && !failed ? ScanPreview(scanned, failed) : View{},
    SecondaryButton(failed ? app::strings::close : app::strings::cancel, cancel, true, "device-scan-cancel"),
  }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
#endif

} // namespace ariamist
#endif
