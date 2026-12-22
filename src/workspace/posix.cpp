#if ARIAMIST_DESKTOP && !defined(_WIN32)
#include "desktop.h"
#include <array>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <sys/file.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if ARIAMIST_LINUX_WORKSPACE
#include "../../platform/linux/directory.h"
#else
#include "../../platform/macos/directory.h"
#endif

namespace ariamist {
namespace desktop {
struct Descriptor {
  explicit Descriptor(int fd) : value(fd) {}
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  ~Descriptor() { if (value >= 0) close(value); }
  int value;
};

std::optional<Directory> InspectDirectory(std::string path) {
  Descriptor root(OpenRoot(path));
  return IdentifyRoot(path, root.value);
}

bool SameVersion(const struct stat& a, const struct stat& b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
         Changed(a).tv_sec == Changed(b).tv_sec && Changed(a).tv_nsec == Changed(b).tv_nsec;
}

std::optional<FileSnapshot> Snapshot(int fd, std::stop_token stop) {
  struct stat info{};
  if (fd < 0 || fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_nlink != 1 || info.st_size < 0 || static_cast<std::size_t>(info.st_size) > limit) return {};
  std::string output;
  std::array<char, 4096> buffer{};
  while (!stop.stop_requested()) {
    auto count = read(fd, buffer.data(), buffer.size());
    if (count == 0) {
      struct stat end{};
      if (fstat(fd, &end) != 0 || !SameVersion(info, end) ||
          !workspace::ValidText(output)) return {};
      auto version = std::to_string(info.st_ino) + "-" + std::to_string(Changed(info).tv_sec) + "-" +
                     std::to_string(Changed(info).tv_nsec) + "-" + Digest(output);
      return FileSnapshot{std::move(output), std::move(version)};
    }
    if (count < 0 || output.size() + count > limit) return {};
    output.append(buffer.data(), count);
  }
  return {};
}

std::optional<FileSnapshot> InspectFile(Directory directory, std::string path, std::stop_token stop) {
  if (!WorkspaceAccess::ValidPath(path) || stop.stop_requested()) return {};
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory) return {};
  Descriptor file(OpenBelow(root.value, path));
  return Snapshot(file.value, stop);
}

bool Visit(const Directory& directory, const std::string& path, const Visitor& visitor) {
  if (!path.empty() && !WorkspaceAccess::ValidPath(path)) return false;
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory) return false;
  int fd = path.empty() ? dup(root.value) : OpenBelow(root.value, path, true);
  if (fd < 0) return errno == ENOENT;
  std::unique_ptr<DIR, int(*)(DIR*)> stream(fdopendir(fd), closedir);
  if (!stream) { close(fd); return false; }
  for (;;) {
    errno = 0;
    auto* entry = readdir(stream.get());
    if (!entry) return errno == 0;
    auto kind = Kind::Skip;
    struct stat info{};
    if (entry->d_name[0] != '.' && fstatat(fd, entry->d_name, &info, AT_SYMLINK_NOFOLLOW) == 0) {
      if (S_ISDIR(info.st_mode)) kind = Kind::Directory;
      else if (S_ISREG(info.st_mode) && info.st_nlink == 1) kind = Kind::File;
    }
    if (!visitor(entry->d_name, kind)) return false;
  }
}

namespace kit = huxerui::agentkit;

kit::AgentResult<std::string> Replace(Directory directory, Replacement patch, std::stop_token stop) {
  using Result = kit::AgentResult<std::string>;
  const auto cancelled = [&] { return stop.stop_requested() || patch.revoked.stop_requested(); };
  const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "File cannot be safely replaced."};
  const auto conflict = kit::AgentError{kit::ErrorCode::Conflict, "File changed. Request a fresh preview."};
  if (cancelled() || !WorkspaceAccess::ValidPath(patch.path) || patch.text.size() > limit ||
      !workspace::ValidText(patch.text)) return Result::Failure(denied);
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory) return Result::Failure(denied);
  auto slash = patch.path.rfind('/');
  std::string name = patch.path.substr(slash + 1);
  auto base = slash == std::string::npos ? "." : patch.path.substr(0, slash);
  Descriptor parent(OpenBelow(root.value, base, true));
  Descriptor file(OpenBelow(parent.value, name));
  struct stat original{};
  if (file.value < 0 || fstat(file.value, &original) != 0 || !S_ISREG(original.st_mode) ||
      original.st_uid != geteuid() || original.st_nlink != 1 || !(original.st_mode & S_IWUSR) ||
      (original.st_mode & (S_ISUID | S_ISGID | S_ISVTX)) || flock(file.value, LOCK_EX | LOCK_NB) != 0)
    return Result::Failure(denied);
  // Avoid dropping file ACLs, capabilities or custom metadata during replacement.
  if (!CanReplace(file.value)) return Result::Failure(denied);
  auto snapshot = Snapshot(file.value, stop);
  if (!snapshot || snapshot->version != patch.expected_version) return Result::Failure(conflict);

  auto temp = ".ariamist-" + kit::NewCommandId().value;
  Descriptor output(openat(parent.value, temp.c_str(), O_CREAT | O_EXCL | O_CLOEXEC | O_RDWR | O_NOFOLLOW, 0600));
  if (output.value < 0) return Result::Failure(denied);
  struct Cleanup {
    int fd;
    std::string name;
    ~Cleanup() { if (!name.empty()) unlinkat(fd, name.c_str(), 0); }
  } cleanup{parent.value, temp};
  std::size_t offset = 0;
  while (offset < patch.text.size() && !cancelled()) {
    auto count = write(output.value, patch.text.data() + offset, patch.text.size() - offset);
    if (count <= 0) return Result::Failure(denied);
    offset += count;
  }
  if (cancelled() || fchown(output.value, original.st_uid, original.st_gid) != 0 ||
      fchmod(output.value, original.st_mode & 0777) != 0 || fsync(output.value) != 0) return Result::Failure(denied);
  struct stat current{}, staged{}, named{};
  Descriptor check(OpenBelow(root.value, patch.path));
  if (InspectDirectory(directory.path) != directory || fstat(check.value, &current) != 0 ||
      !SameVersion(original, current) || fstat(output.value, &staged) != 0 || staged.st_nlink != 1 ||
      fstatat(parent.value, temp.c_str(), &named, AT_SYMLINK_NOFOLLOW) != 0 || !SameVersion(staged, named))
    return Result::Failure(conflict);
  if (cancelled() || renameat(parent.value, temp.c_str(), parent.value, name.c_str()) != 0)
    return Result::Failure(denied);
  cleanup.name.clear();
  if (fsync(parent.value) == 0 && lseek(output.value, 0, SEEK_SET) == 0) {
    auto after = Snapshot(output.value, {});
    if (after && after->text == patch.text) return Result::Success(std::move(after->version));
  }
  return Result::Failure({kit::ErrorCode::ResultUnknown, "Verify the file before retrying."});
}

bool Absent(Directory directory, std::string name) {
  if (!WorkspaceAccess::ValidPath(name)) return false;
  Descriptor root(OpenRoot(directory.path));
  struct stat info{};
  if (IdentifyRoot(directory.path, root.value) != directory) return false;
  auto slash = name.rfind('/');
  Descriptor parent(slash == std::string::npos ? dup(root.value) : OpenBelow(root.value, name.substr(0, slash), true));
  return parent.value >= 0 &&
         fstatat(parent.value, name.substr(slash + 1).c_str(), &info, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT;
}

kit::AgentResult<std::string> RunCommand(Directory directory, CommandPlan plan, std::stop_token stop) {
  using Result = kit::AgentResult<std::string>;
  using namespace std::chrono_literals;
  const auto invalid = kit::AgentError{kit::ErrorCode::PermissionDenied, "Command not permitted."};
  const auto conflict = kit::AgentError{kit::ErrorCode::Conflict, "Target changed after preview."};
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory || !WorkspaceAccess::ValidPath(plan.path))
    return Result::Failure(invalid);
  if (plan.command == "wc_lines") {
    Descriptor file(OpenBelow(root.value, plan.path));
    auto snapshot = Snapshot(file.value, stop);
    if (!snapshot || snapshot->version != plan.baseline) return Result::Failure(conflict);
#if ARIAMIST_LINUX_WORKSPACE
    const char* argv[] = {"/usr/bin/wc", "-l", nullptr};
    return linux_host::Run(root.value, argv, snapshot->text.c_str(), stop, plan.revoked, 3s, false);
#else
    if (stop.stop_requested() || plan.revoked.stop_requested()) return Result::Failure(invalid);
    return Result::Success(std::to_string(std::ranges::count(snapshot->text, '\n')));
#endif
  }
  if (plan.command != "mkdir" || plan.path.contains('/')) return Result::Failure(invalid);
  if (!Absent(directory, plan.path)) return Result::Failure(conflict);
#if ARIAMIST_LINUX_WORKSPACE
  const char* argv[] = {"/usr/bin/mkdir", "-m", "0700", "--", plan.path.c_str(), nullptr};
  auto result = linux_host::Run(root.value, argv, nullptr, stop, plan.revoked, 3s, true);
  if (!result.Succeeded()) return result;
#else
  if (stop.stop_requested() || plan.revoked.stop_requested() || mkdirat(root.value, plan.path.c_str(), 0700) != 0)
    return Result::Failure(invalid);
#endif
  Descriptor created(OpenBelow(root.value, plan.path, true));
  auto info = IdentifyRoot(plan.path, created.value);
  if (!info || fsync(root.value) != 0)
    return Result::Failure({kit::ErrorCode::ResultUnknown, "Inspect the directory before retrying."});
  return Result::Success(info->identity);
}

} // namespace desktop

#if ARIAMIST_PROCESS_TESTS
using namespace desktop;
int CommandLaunches() { return linux_host::launches.load(); }

bool TestCommandTermination(std::string path) {
  using namespace std::chrono_literals;
  Descriptor root(OpenRoot(path));
  const char* argv[] = {"/usr/bin/sleep", "15", nullptr};
  auto timed = linux_host::Run(root.value, argv, nullptr, {}, {}, 100ms, false);
  if (timed.Succeeded() || timed.Error().code != kit::ErrorCode::DeadlineExceeded) return false;
  std::stop_source stop;
  std::jthread cancel([&] { std::this_thread::sleep_for(100ms); stop.request_stop(); });
  auto cancelled = linux_host::Run(root.value, argv, nullptr, stop.get_token(), {}, 5s, false);
  return !cancelled.Succeeded() && cancelled.Error().code == kit::ErrorCode::AlreadyClosed;
}
#endif

} // namespace ariamist
#endif
