#include "workspace/access.h"
#include "workspace/preview.h"
#include "workspace/office.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

std::string Utf8(const fs::path& path) {
  auto value = path.generic_u8string();
  return {reinterpret_cast<const char*>(value.data()), value.size()};
}

void RequireDirectory(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void Write(const fs::path& path, std::string_view text) {
  std::ofstream file(path, std::ios::binary);
  file.write(text.data(), text.size());
  file.close();
  RequireDirectory(file.good(), "cannot create desktop fixture");
}
} // namespace

void TestDirectories() {
  auto files = ariamist::DesktopDirectories();
  auto base = fs::canonical(fs::temp_directory_path()) /
              ("ariamist-" + huxerui::agentkit::NewCommandId().value);
  RequireDirectory(fs::create_directory(base), "cannot create test directory");
  struct Cleanup {
    fs::path base;
    ~Cleanup() { std::error_code error; fs::remove_all(base, error); }
  } cleanup{base};
  auto folder = base / u8"项目 资料";
  auto target = folder / u8"文档 1/例子.txt";
  fs::create_directories(target.parent_path());
  Write(target, "原文\nsecond\n");
  const auto path = Utf8(target.lexically_relative(folder));
  auto root = files.inspect(Utf8(folder));
  RequireDirectory(root && !files.inspect("relative"), "UTF-8 absolute root");
  auto initial = files.snapshot(*root, path, {});
  RequireDirectory(initial && initial->text == "原文\nsecond\n", "UTF-8 snapshot");
  auto search = files.search(*root, "second", {}, {});
  RequireDirectory(search && search->contains(path + ":2\n"), "UTF-8 search");
  auto created_file = files.create(*root, "new.html", "<title>测试</title>", {});
  RequireDirectory(created_file.Succeeded() && !files.create(*root, "new.html", "overwrite", {}).Succeeded() &&
                   files.read(*root, "new.html", {}) == "<title>测试</title>", "exclusive create with Unicode content");
  for (auto project : {".gitignore", ".env.example", ".github/workflows/build.yml", "app/.editorconfig"})
    RequireDirectory(!ariamist::WorkspaceAccess::ValidPath(project) &&
                     ariamist::WorkspaceAccess::ValidPath(project, true), "project dotfile opt-in");
  for (auto bad : {".git/config", ".env", ".env.local", ".ssh/id_rsa", ".github/../secret", ".github/.env"})
    RequireDirectory(!ariamist::WorkspaceAccess::ValidPath(bad, true), "private or escaping path accepted");
  for (auto bad : {"../outside", ".env", "a//b", "a\\b", "a\u202eb", "a\u2028b", "f\xff"})
    RequireDirectory(!ariamist::WorkspaceAccess::ValidPath(bad), "unexpected path accepted");
#ifdef _WIN32
  const auto shells = files.shells();
  for (const auto& shell : shells) {
    if (shell.label != "Windows PowerShell") continue;
    auto output = files.command(*root, ariamist::CommandPlan{
        .command = R"ps([Console]::Write('say "hello world"'))ps", .shell = true, .executable = shell.id}, {});
    RequireDirectory(output.Succeeded() && output.Value().exit_code == 0 &&
                     output.Value().output == R"(say "hello world")", "PowerShell quote handling");
  }
  for (auto bad : {"c:/temp", "example:stream", "nul.txt", "COM1", "Lpt3.log", "child.", "child "})
    RequireDirectory(!ariamist::WorkspaceAccess::ValidPath(bad), "unexpected Windows alias accepted");
#endif
  Write(folder / "binary", std::string{"a\0b", 3});
  Write(folder / "large", std::string(65537, 'x'));
  Write(folder / "invalid", "\xff");
  for (auto bad : {"binary", "large", "invalid"})
    RequireDirectory(!files.read(*root, bad, {}), "unexpected file accepted");
  const std::string image(80000, '\0');
  Write(folder / "image.PnG", image);
  RequireDirectory(files.preview(*root, "image.PnG", {}) == image &&
                   !files.read(*root, "image.PnG", {}) && !files.snapshot(*root, "image.PnG", {}),
                   "binary preview must not expand agent read or edit access");
  RequireDirectory(!files.preview(*root, "binary", {}) && !files.preview(*root, "../image.PnG", {}),
                   "preview accepted an invalid text file or path");
  std::stop_source cancelled;
  cancelled.request_stop();
  RequireDirectory(!files.preview(*root, "image.PnG", cancelled.get_token()), "revoked preview");
  fs::create_hard_link(folder / "image.PnG", folder / "linked.png");
  RequireDirectory(!files.preview(*root, "linked.png", {}), "preview followed a hard link");
  fs::remove(folder / "linked.png");
  fs::resize_file(folder / "image.PnG", ariamist::FileFormat("image.png").bytes + 1);
  RequireDirectory(!files.preview(*root, "image.PnG", {}), "oversized preview");
  fs::remove(folder / "image.PnG");
  using enum ariamist::PreviewKind;
  RequireDirectory(ariamist::FileFormat("example.svg").HasSource() && ariamist::FileFormat("index.HTML").HasSource() &&
                   ariamist::FileFormat("report.PDF").kind == Pdf && ariamist::FileFormat("table.xlsx").kind == Office &&
                   ariamist::FileFormat("table.xls").kind == LegacyOffice && ariamist::FileFormat("sound.wav").kind == Audio &&
                   ariamist::FileFormat("film.mp4").kind == Video && ariamist::FileFormat("readme.MD").kind == Markdown,
                   "preview format detection");
  fs::create_hard_link(target, folder / "other");
  RequireDirectory(!files.read(*root, path, {}), "hard link");
  fs::remove(folder / "other");
  std::error_code error;
  fs::create_directory_symlink(target.parent_path(), folder / "alias", error);
#ifndef _WIN32
  RequireDirectory(!error, "symlink fixture");
#endif
  if (!error && fs::is_symlink(folder / "alias")) {
    RequireDirectory(!files.inspect(Utf8(folder / "alias")) &&
                     !files.read(*root, "alias/例子.txt", {}), "directory symlink");
    fs::remove(folder / "alias");
  }
  auto refs = folder / "skills/writer/references";
  fs::create_directories(refs);
  Write(refs.parent_path() / "SKILL.md", "Instructions");
  Write(refs / "style.txt", "abc");
  auto skills = files.skills(*root, "writer", {}, {});
  RequireDirectory(skills.size() == 1 && skills[0].resources.at("references/style.txt") == "abc", "skill discovery");
  Write(refs / "style.txt", "xyz");
  auto revised = files.skills(*root, "writer", {}, {});
  RequireDirectory(revised.size() == 1 && revised[0].version != skills[0].version, "skill version");
  initial = files.snapshot(*root, path, {});
  RequireDirectory(initial.has_value(), "refresh snapshot");
  std::stop_source revoked;
  revoked.request_stop();
  RequireDirectory(!files.search(*root, "原文", {}, revoked.get_token()) &&
      !files.replace(*root, {path, initial->version, "denied", revoked.get_token()}, {}).Succeeded() &&
      !files.command(*root, ariamist::CommandPlan{.command = "mkdir", .path = "denied", .baseline = {}, .revoked = revoked.get_token()}, {}).Succeeded() &&
      !files.command(*root, ariamist::CommandPlan{.command = "mkdir", .path = "cancelled", .revoked = revoked.get_token()}, revoked.get_token()).Succeeded() &&
      files.absent(*root, "denied") && files.absent(*root, "cancelled") &&
      files.read(*root, path, {}) == initial->text, "revoked operations changed disk");
  auto count = files.command(*root, ariamist::CommandPlan{.command = "wc_lines", .path = path, .baseline = initial->version}, {});
  RequireDirectory(count.Succeeded() && count.Value().output == "2", "snapshot newline count");
  auto created = files.command(*root, ariamist::CommandPlan{.command = "mkdir", .path = "批准 创建"}, {});
  RequireDirectory(created.Succeeded() && fs::is_directory(folder / u8"批准 创建") &&
                   !files.command(*root, ariamist::CommandPlan{.command = "mkdir", .path = "批准 创建"}, {}).Succeeded(), "mkdir exclusivity");
  Write(target, "changed");
  RequireDirectory(!files.replace(*root, {path, initial->version, "stale"}, {}).Succeeded() &&
      !files.command(*root, ariamist::CommandPlan{.command = "wc_lines", .path = path, .baseline = initial->version}, {}).Succeeded() &&
      files.read(*root, path, {}) == "changed", "stale version");
  auto current = files.snapshot(*root, path, {});
  RequireDirectory(current.has_value(), "current snapshot");
  auto replaced = files.replace(*root, {path, current->version, "更新\n"}, {});
  auto after = files.snapshot(*root, path, {});
  RequireDirectory(replaced.Succeeded() && after && after->version == replaced.Value() &&
                   after->text == "更新\n", "replace and verify");
  auto reverted = files.replace(*root, {path, after->version, current->text}, {});
  RequireDirectory(reverted.Succeeded() && files.read(*root, path, {}) == "changed", "inverse edit");
  // Split a multi-byte character at the page boundary and round-trip the returned offset.
  using namespace ariamist::workspace;
  auto word = OfficeDocument::CreateWord("Report");
  word.AsWord()->blocks.clear();
  std::string paragraph(48 * 1024 - 9, 'x');
  paragraph += "中文末尾";
  RequireDirectory(word.AppendParagraph(paragraph).has_value(), "Office paragraph");
  auto bytes = EncodeOffice(word);
  RequireDirectory(bytes && !DecodeOffice("wrong.xlsx", *bytes) && !DecodeOffice("bad.docx", "invalid"),
                   "invalid or mismatched Office input");
  const std::string report = "预算.DOCX";
  RequireDirectory(files.office_write(*root, {report, "", *bytes}, {}).Succeeded() &&
                   !files.office_write(*root, {"other.txt", "", *bytes}, {}).Succeeded() &&
                   !files.office_write(*root, {"../other.docx", "", *bytes}, {}).Succeeded() &&
                   !files.office_write(*root, {"stop.docx", "", *bytes, revoked.get_token()}, {}).Succeeded() &&
                   !files.read(*root, report, {}), "Office write boundaries");
  auto first = ReadOfficeText(files, *root, report, 0, {});
  RequireDirectory(first && first->contains("More available with offset="), "missing Office offset");
  const auto offset = std::stoll(first->substr(first->find("offset=") + 7));
  auto last = ReadOfficeText(files, *root, report, offset, {});
  RequireDirectory(last && last->ends_with("中文末尾\n") &&
                   !ReadOfficeText(files, *root, report, offset + 1, {}), "Office UTF-8 pagination");

  fs::rename(folder, base / "moved");
  fs::create_directories(target.parent_path());
  Write(target, "replacement");
  RequireDirectory(!files.read(*root, path, {}) && !files.command(*root, ariamist::CommandPlan{.command = "mkdir", .path = "denied"}, {}).Succeeded() &&
                   !fs::exists(folder / "denied"), "old grant followed a new directory");
}
