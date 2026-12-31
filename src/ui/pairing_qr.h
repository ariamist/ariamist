#pragma once

#if !defined(__EMSCRIPTEN__)
#include <huxerui/qrcode.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace ariamist {

using InvitationQr = std::shared_ptr<const huxerui::qrcode::Symbol>;
InvitationQr EncodeInvitation(const std::string& invitation);
std::optional<std::string> DecodeInvitation(huxerui::qrcode::ImageView frame);

#if !ARIAMIST_DESKTOP
huxerui::View InvitationScanner(std::function<void(std::string)> scanned, std::function<void()> cancel);
#endif

} // namespace ariamist
#endif
