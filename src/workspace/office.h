#pragma once

#if ARIAMIST_DESKTOP
#include "workspace/access.h"
#include "workspace/preview.h"
#include <huxerui/office/document.h>

namespace ariamist::workspace {
using OfficeDocument = huxerui::office::OfficeDocument;

std::optional<OfficeDocument> DecodeOffice(std::string_view path, std::string_view bytes);
std::optional<std::string> EncodeOffice(const OfficeDocument& document);
std::optional<std::string> ReadOfficeText(const DirectoryBackend& backend, Directory directory, std::string path,
                                          std::int64_t offset, std::stop_token stop);
huxerui::agentkit::JsonSchema OfficeSchema();
struct OfficeChange {
  std::string summary;
  std::string bytes;
};
std::optional<OfficeChange> BuildOffice(const DirectoryBackend& backend, Directory directory, std::string version,
                                        huxerui::agentkit::JsonValue args, std::stop_token stop);
} // namespace ariamist::workspace
#endif
