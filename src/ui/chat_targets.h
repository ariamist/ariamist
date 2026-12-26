#pragma once

#include <huxerui/data.h>
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace ariamist::chat {

inline bool Website(std::string_view value) {
  if (value.size() > 8192 || (!value.starts_with("https://") && !value.starts_with("http://"))) return false;
  auto rest = value.substr(value.find("://") + 3);
  auto host = rest.substr(0, rest.find_first_of("/?#"));
  return !host.empty() && !host.contains('@') && !value.contains('\\') && huxerui::Uri::Parse(value).has_value();
}

inline bool Digits(std::string_view text) {
  return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

// Interpret a displayed path only within the session's first (file browser) root.
// The caller still has to validate path components and use the granted directory reader.
inline std::optional<std::string> Relative(std::string_view value, std::string root, bool explicit_link) {
  if (explicit_link && value.starts_with("file:///")) {
    value.remove_prefix(7);
    if (value.size() >= 4 && value[2] == ':' && value[3] == '/') value.remove_prefix(1);
  }
  if (value.empty() || value.size() > 4096 || root.empty() || value.contains("://") || value.contains('\0'))
    return {};
  std::string path(value);
  if (explicit_link) {
    for (auto pos = path.find("%20"); pos != path.npos; pos = path.find("%20", pos + 1)) path.replace(pos, 3, " ");
  }
  std::ranges::replace(path, '\\', '/');
  std::ranges::replace(root, '\\', '/');
  if (!root.ends_with('/')) root += '/';
  if (root.size() >= 3 && root[1] == ':' && path.size() >= root.size()) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; };
    if (std::ranges::equal(std::string_view(path).substr(0, root.size()), root, {}, lower, lower))
      path.replace(0, root.size(), root);
  }
  if (path.starts_with(root)) path.erase(0, root.size());
  else if (path.starts_with("root1/")) path.erase(0, 6);
  else if (path.starts_with("./")) path.erase(0, 2);
  else if (path.starts_with('/') || (path.starts_with("root") && Digits(std::string_view(path).substr(4, path.find('/') - 4))))
    return {};
  if (auto hash = path.rfind("#L"); hash != path.npos && Digits(std::string_view(path).substr(hash + 2))) path.resize(hash);
  for (int i = 0; i != 2; ++i) {
    const auto colon = path.rfind(':');
    if (colon == path.npos || !Digits(std::string_view(path).substr(colon + 1))) break;
    path.resize(colon);
  }
  if (path.empty() || path.contains(':') || path.contains('?') || path.contains('#') || path.starts_with('/')
      || path.starts_with('.') || path.contains("/.") || path.contains("//") || path.ends_with('/')) return {};
  if (!explicit_link && path != "Makefile" && path != "Dockerfile" && path != "LICENSE") {
    const auto dot = path.rfind('.');
    if (dot == path.npos || path.size() - dot > 14 || path.size() == dot + 1) return {};
    const auto ext = std::string_view(path).substr(dot + 1);
    if (!std::ranges::all_of(ext, [](char c) {
          return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        }) || Digits(ext) || ext == "com" || ext == "org" || ext == "net") return {};
  }
  return path;
}

// Never hand scripts, shortcuts or arbitrary binary file types to the OS.
inline bool ExternalDocument(std::string_view path) {
  const auto dot = path.rfind('.');
  if (dot == path.npos || path.size() - dot > 10) return false;
  std::string ext(path.substr(dot));
  for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  constexpr std::string_view types =
      "|.txt|.md|.markdown|.log|.cpp|.cc|.cxx|.cppm|.c|.h|.hpp|.rs|.go|.java|.kt|.swift|.ts|.tsx|.jsx|"
      ".json|.toml|.yaml|.yml|.css|.html|.htm|.xml|.cmake|.csv|.pdf|.docx|.xlsx|.pptx|"
      ".png|.jpeg|.jpg|.gif|.webp|.svg|.bmp|.avif|.mp3|.mp4|.wav|.webm|";
  return !ext.contains('|') && types.contains("|" + ext + "|");
}

} // namespace ariamist::chat
