#if ARIAMIST_DESKTOP
#include "desktop.h"

#include <huxerui/desktopupdater.h>
#include <algorithm>
#include <charconv>
#include <chrono>

namespace ariamist {
namespace desktop {
using WriteResult = huxerui::agentkit::AgentResult<std::string>;
WriteResult CreateData(Directory, std::string, std::string, std::stop_token, const PreviewFormat*);
WriteResult ReplaceData(Directory, Replacement, std::stop_token, const PreviewFormat*);

WriteResult Create(Directory directory, std::string path, std::string text, std::stop_token stop) {
  return CreateData(std::move(directory), std::move(path), std::move(text), stop, nullptr);
}

WriteResult Replace(Directory directory, Replacement patch, std::stop_token stop) {
  return ReplaceData(std::move(directory), std::move(patch), stop, nullptr);
}

WriteResult WriteOffice(Directory directory, Replacement patch, std::stop_token stop) {
  const auto format = FileFormat(patch.path);
  if (format.kind != PreviewKind::Office || !WorkspaceAccess::ValidPath(patch.path) ||
      patch.text.size() > format.bytes || !patch.text.starts_with("PK\x03\x04"))
    return WriteResult::Failure({huxerui::agentkit::ErrorCode::InvalidArgument, "Invalid Office document."});
  std::stop_source combined;
  auto cancel = [&] { combined.request_stop(); };
  std::stop_callback on_stop(stop, cancel), on_revoke(patch.revoked, cancel);
  if (patch.expected_version.empty())
    return CreateData(std::move(directory), std::move(patch.path), std::move(patch.text), combined.get_token(), &format);
  return ReplaceData(std::move(directory), std::move(patch), combined.get_token(), &format);
}

std::string Digest(std::string_view text) {
  return huxerui::desktopupdater::ComputeSha256Hex(std::as_bytes(std::span{text.data(), text.size()}));
}

std::optional<std::string> ReadText(Directory directory, std::string path, std::stop_token stop) {
  auto file = InspectFile(std::move(directory), std::move(path), stop);
  if (!file) return {};
  return std::move(file->text);
}

std::optional<std::vector<std::string>> SkillEntries(const Directory& root, const std::string& path, bool dirs) {
  std::vector<std::string> names;
  int budget = 256;
  if (!Visit(root, path, [&](std::string_view name, Kind kind) {
    if (--budget < 0) return false;
    if (kind == Kind::Skip || name.size() > 96 || name.contains(':') || !WorkspaceAccess::ValidPath(name)) return true;
    if (dirs ? kind == Kind::Directory : kind == Kind::File && (name.ends_with(".md") || name.ends_with(".txt")))
      names.emplace_back(name);
    return true;
  })) return {};
  std::ranges::sort(names);
  return names;
}

std::vector<SkillFiles> Skills(Directory folder, std::string id, std::stop_token stop, std::stop_token revoked) {
  if (stop.stop_requested() || revoked.stop_requested()) return {};
  auto ids = SkillEntries(folder, "skills", true);
  if (!ids || ids->size() > 64) return {};
  std::vector<SkillFiles> result;
  std::size_t budget = 4 * 1024 * 1024;
  auto read = [&](const std::string& path) -> std::optional<FileSnapshot> {
    if (stop.stop_requested() || revoked.stop_requested()) return {};
    auto snapshot = InspectFile(folder, path, stop);
    if (!snapshot || snapshot->text.size() > budget) return {};
    budget -= snapshot->text.size();
    return snapshot;
  };
  for (const auto& name : *ids) {
    if (stop.stop_requested() || revoked.stop_requested()) return {};
    if (!id.empty() && name != id) continue;
    auto prefix = "skills/" + name + "/";
    auto instructions = read(prefix + "SKILL.md");
    if (!instructions || instructions->text.empty()) continue;
    auto resources = SkillEntries(folder, prefix + "references", false);
    if (!resources || resources->size() > 16) continue;
    SkillFiles files{.name = name, .instructions = std::move(instructions->text)};
    std::string manifest = instructions->version;
    for (const auto& resource : *resources) {
      auto path = "references/" + resource;
      auto data = read(prefix + path);
      if (!data) break;
      manifest += "\n" + path + "\n" + data->version;
      files.resources.emplace(std::move(path), std::move(data->text));
    }
    if (files.resources.size() != resources->size()) continue;
    // SkillRef requires a positive numeric revision. Include the entire resource manifest.
    auto hex = Digest(manifest);
    if (hex.size() < 15) continue;
    std::from_chars(hex.data(), hex.data() + 15, files.version, 16);
    if (files.version) result.push_back(std::move(files));
  }
  return result;
}

std::optional<std::string> Search(Directory directory, std::string query, std::stop_token stop, std::stop_token revoked) {
  if (query.empty() || query.size() > 256 || !workspace::Previewable(query) ||
      InspectDirectory(directory.path) != directory) return {};
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  std::vector<std::string> pending{""};
  std::string matches;
  int budget = 512;
  bool truncated = false;
  while (!pending.empty()) {
    auto prefix = std::move(pending.back());
    pending.pop_back();
    Visit(directory, prefix, [&](std::string_view name, Kind kind) {
      if (stop.stop_requested() || revoked.stop_requested()) return false;
      if (--budget < 0 || matches.size() >= 8192 || std::chrono::steady_clock::now() > deadline) {
        truncated = true;
        return false;
      }
      if (kind == Kind::Skip) return true;
      auto path = prefix.empty() ? std::string(name) : prefix + "/" + std::string(name);
      if (!WorkspaceAccess::ValidPath(path)) return true;
      if (kind == Kind::Directory) {
        pending.push_back(std::move(path));
      } else if (auto contents = InspectFile(directory, path, stop)) {
        auto pos = contents->text.find(query);
        if (pos == std::string::npos) return true;
        auto line = 1 + std::count(contents->text.begin(), contents->text.begin() + pos, '\n');
        auto match = path + ":" + std::to_string(line) + "\n";
        if (matches.size() + match.size() > 8192) {
          truncated = true;
          return false;
        }
        matches += match;
      }
      return true;
    });
    if (stop.stop_requested() || revoked.stop_requested()) return {};
    if (truncated) return matches + "[search truncated]";
  }
  return matches;
}
} // namespace desktop

DirectoryBackend DesktopDirectories() {
  using namespace desktop;
  return {InspectDirectory, ReadText, Search, InspectFile, Replace, Create, Absent, RunCommand, Skills, List, ListShells, Preview,
          OfficeSnapshot, WriteOffice};
}
} // namespace ariamist
#endif
