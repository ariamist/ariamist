#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace ariamist {

enum class PreviewKind { Text, Markdown, Image, Svg, Html, Audio, Video, Pdf, Office, LegacyOffice };

struct PreviewFormat {
  PreviewKind kind = PreviewKind::Text;
  std::string_view mime;
  std::size_t bytes = 64 * 1024;
  bool HasSource() const { return kind == PreviewKind::Svg || kind == PreviewKind::Html; }
  bool IsText() const { return kind == PreviewKind::Text || kind == PreviewKind::Markdown || HasSource(); }
};

inline PreviewFormat FileFormat(std::string_view path) {
  const auto dot = path.rfind('.');
  if (dot == path.npos || path.size() - dot > 10) return {};
  std::string ext(path.substr(dot + 1));
  for (auto& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  using enum PreviewKind;
  constexpr std::size_t mb = 1024 * 1024;
  if (ext == "md" || ext == "markdown") return {Markdown, "text/markdown"};
  if (ext == "html" || ext == "htm") return {Html, "text/html", 4 * mb};
  if (ext == "svg") return {Svg, "image/svg+xml", 4 * mb};
  if (ext == "pdf") return {Pdf, "application/pdf", 64 * mb};
  if (ext == "docx" || ext == "xlsx" || ext == "pptx") return {Office, {}, 32 * mb};
  if (ext == "doc" || ext == "xls" || ext == "ppt") return {LegacyOffice, {}, 0};
  struct Format { std::string_view extension; PreviewKind kind; std::string_view mime; };
  constexpr Format formats[] = {
    {"png", Image, "image/png"}, {"jpg", Image, "image/jpeg"}, {"jpeg", Image, "image/jpeg"},
    {"gif", Image, "image/gif"}, {"webp", Image, "image/webp"}, {"bmp", Image, "image/bmp"},
    {"avif", Image, "image/avif"}, {"ico", Image, "image/x-icon"},
    {"mp3", Audio, "audio/mpeg"}, {"wav", Audio, "audio/wav"}, {"ogg", Audio, "audio/ogg"},
    {"m4a", Audio, "audio/mp4"}, {"flac", Audio, "audio/flac"}, {"aac", Audio, "audio/aac"},
    {"mp4", Video, "video/mp4"}, {"webm", Video, "video/webm"}, {"mov", Video, "video/quicktime"},
    {"m4v", Video, "video/mp4"}, {"ogv", Video, "video/ogg"},
  };
  for (auto f : formats)
    if (f.extension == ext) return {f.kind, f.mime, (f.kind == Image ? 16 : 64) * mb};
  return {};
}

} // namespace ariamist
