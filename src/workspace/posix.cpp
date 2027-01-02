#if ARIAMIST_DESKTOP && !defined(_WIN32)
#include "desktop.h"
#include "preview.h"
#include <array>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <sys/file.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <tuple>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <signal.h>
#include <thread>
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

std::optional<FileSnapshot> Snapshot(int fd, std::stop_token stop, const PreviewFormat* preview = nullptr) {
  const auto maximum = preview ? preview->bytes : limit;
  struct stat info{};
  if (fd < 0 || fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_nlink != 1 || info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) > maximum) return {};
  std::string output;
  std::array<char, 4096> buffer{};
  while (!stop.stop_requested()) {
    auto count = read(fd, buffer.data(), buffer.size());
    if (count == 0) {
      struct stat end{};
      if (fstat(fd, &end) != 0 || !SameVersion(info, end) ||
          ((!preview || preview->IsText()) && !workspace::ValidText(output))) return {};
      if (preview && preview->kind != PreviewKind::Office) return FileSnapshot{std::move(output), {}};
      auto version = std::to_string(info.st_ino) + "-" + std::to_string(Changed(info).tv_sec) + "-" +
                     std::to_string(Changed(info).tv_nsec) + "-" + Digest(output);
      return FileSnapshot{std::move(output), std::move(version)};
    }
    if (count < 0 || output.size() + count > maximum) return {};
    output.append(buffer.data(), count);
  }
  return {};
}

static std::optional<FileSnapshot> ReadSnapshot(Directory directory, std::string path, std::stop_token stop,
                                                const PreviewFormat* preview) {
  if (!WorkspaceAccess::ValidPath(path, true) || stop.stop_requested()) return {};
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory) return {};
  Descriptor file(OpenBelow(root.value, path));
  return Snapshot(file.value, stop, preview);
}

std::optional<FileSnapshot> InspectFile(Directory directory, std::string path, std::stop_token stop) {
  return ReadSnapshot(std::move(directory), std::move(path), stop, nullptr);
}

std::optional<FileSnapshot> OfficeSnapshot(Directory directory, std::string path, std::stop_token stop) {
  const auto format = FileFormat(path);
  if (format.kind != PreviewKind::Office || !WorkspaceAccess::ValidPath(path)) return {};
  return ReadSnapshot(std::move(directory), std::move(path), stop, &format);
}

std::optional<std::string> Preview(Directory directory, std::string path, std::stop_token stop) {
  const auto format = FileFormat(path);
  auto data = ReadSnapshot(std::move(directory), std::move(path), stop, &format);
  if (!data) return {};
  return std::move(data->text);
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

std::optional<std::vector<DirectoryEntry>> List(Directory directory, std::string path, std::stop_token stop) {
  if (stop.stop_requested() || (!path.empty() && !WorkspaceAccess::ValidPath(path))) return {};
  std::vector<DirectoryEntry> entries;
  int budget = 512;
  if (!Visit(directory, path, [&](std::string_view name, Kind kind) {
    if (stop.stop_requested()) return false;
    if (--budget < 0) return false;
    if (kind == Kind::Skip || !WorkspaceAccess::ValidPath(name)) return true;
    entries.push_back({std::string(name), kind == Kind::Directory});
    return true;
  })) return {};
  std::ranges::sort(entries, [](const DirectoryEntry& a, const DirectoryEntry& b) {
    if (a.directory != b.directory) return a.directory > b.directory;
    return a.name < b.name;
  });
  return entries;
}

namespace kit = huxerui::agentkit;

kit::AgentResult<std::string> CreateData(Directory directory, std::string path, std::string text, std::stop_token stop,
                                            const PreviewFormat* format) {
  using Result = kit::AgentResult<std::string>;
  const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "File cannot be created safely."};
  const auto conflict = kit::AgentError{kit::ErrorCode::Conflict, "Target already exists."};
  if (stop.stop_requested() || !WorkspaceAccess::ValidPath(path, true) ||
      (!format && (text.size() > limit || !workspace::ValidText(text))))
    return Result::Failure(denied);
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory) return Result::Failure(denied);
  const auto slash = path.rfind('/');
  const auto name = path.substr(slash + 1);
  const auto base = slash == std::string::npos ? "." : path.substr(0, slash);
  Descriptor parent(OpenBelow(root.value, base, true));
  if (parent.value < 0) return Result::Failure(denied);
  struct stat existing{};
  if (fstatat(parent.value, name.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0)
    return Result::Failure(conflict);
  if (errno != ENOENT) return Result::Failure(denied);
  Descriptor output(openat(parent.value, name.c_str(), O_CREAT | O_EXCL | O_CLOEXEC | O_RDWR | O_NOFOLLOW, 0600));
  if (output.value < 0) return Result::Failure(errno == EEXIST ? conflict : denied);
  struct Cleanup {
    int fd;
    std::string name;
    bool keep = false;
    ~Cleanup() { if (!keep) unlinkat(fd, name.c_str(), 0); }
  } cleanup{parent.value, name};
  std::size_t offset = 0;
  while (offset < text.size()) {
    if (stop.stop_requested()) return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
    auto count = write(output.value, text.data() + offset, text.size() - offset);
    if (count <= 0) return Result::Failure(denied);
    offset += count;
  }
  if (fsync(output.value) != 0 || fsync(parent.value) != 0 || stop.stop_requested()) return Result::Failure(denied);
  cleanup.keep = true;
  if (lseek(output.value, 0, SEEK_SET) != 0) return Result::Failure({kit::ErrorCode::ResultUnknown, "Verify the file before retrying."});
  auto snapshot = Snapshot(output.value, {}, format);
  if (!snapshot) return Result::Failure({kit::ErrorCode::ResultUnknown, "Verify the file before retrying."});
  return Result::Success(std::move(snapshot->version));
}

kit::AgentResult<std::string> ReplaceData(Directory directory, Replacement patch, std::stop_token stop,
                                            const PreviewFormat* format) {
  using Result = kit::AgentResult<std::string>;
  const auto cancelled = [&] { return stop.stop_requested() || patch.revoked.stop_requested(); };
  const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "File cannot be safely replaced."};
  const auto conflict = kit::AgentError{kit::ErrorCode::Conflict, "File changed. Request a fresh preview."};
  if (cancelled() || !WorkspaceAccess::ValidPath(patch.path, true) ||
      (!format && (patch.text.size() > limit || !workspace::ValidText(patch.text)))) return Result::Failure(denied);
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
  auto snapshot = Snapshot(file.value, stop, format);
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
    auto after = Snapshot(output.value, {}, format);
    if (after && after->text == patch.text) return Result::Success(std::move(after->version));
  }
  return Result::Failure({kit::ErrorCode::ResultUnknown, "Verify the file before retrying."});
}

bool Absent(Directory directory, std::string name) {
  if (!WorkspaceAccess::ValidPath(name, true)) return false;
  Descriptor root(OpenRoot(directory.path));
  struct stat info{};
  if (IdentifyRoot(directory.path, root.value) != directory) return false;
  auto slash = name.rfind('/');
  Descriptor parent(slash == std::string::npos ? dup(root.value) : OpenBelow(root.value, name.substr(0, slash), true));
  return parent.value >= 0 &&
         fstatat(parent.value, name.substr(slash + 1).c_str(), &info, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT;
}

#if !ARIAMIST_LINUX_WORKSPACE
kit::AgentResult<CommandOutput> RunShellPosix(int root, const std::string& command,
    std::stop_token stop, std::stop_token revoked, std::chrono::milliseconds timeout,
    const std::string& shell, const std::function<void(std::string_view)>& stream) {
  using Result = kit::AgentResult<CommandOutput>;
  const char* interpreter = "/bin/sh";
  if (!shell.empty()) {
    if (shell.front() != '/' || access(shell.c_str(), X_OK) != 0)
      return Result::Failure({kit::ErrorCode::Unsupported, "Selected terminal is unavailable. Update it in Settings."});
    interpreter = shell.c_str();
  }
  constexpr std::size_t limit = 128 * 1024;
  if (stop.stop_requested() || revoked.stop_requested())
    return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0) return Result::Failure({kit::ErrorCode::Unsupported, "Command unavailable."});
  fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
  const pid_t pid = fork();
  if (pid < 0) {
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    return Result::Failure({kit::ErrorCode::Unsupported, "Command unavailable."});
  }
  if (pid == 0) {
    setpgid(0, 0);
    dup2(pipe_fds[1], STDOUT_FILENO);
    dup2(pipe_fds[1], STDERR_FILENO);
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    if (fchdir(root) != 0) _exit(127);
    int input = open("/dev/null", O_RDONLY);
    if (input < 0) _exit(127);
    dup2(input, STDIN_FILENO);
    if (input != STDIN_FILENO) close(input);
    execl(interpreter, interpreter, "-c", command.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  setpgid(pid, pid);
  close(pipe_fds[1]);
  if (stream) stream({});
  std::string output;
  std::atomic<bool> truncated = false;
  std::thread reader([fd = pipe_fds[0], &output, &truncated, &stream] {
    std::array<char, 8192> buffer{};
    for (;;) {
      auto count = read(fd, buffer.data(), buffer.size());
      if (count <= 0) break;
      if (stream) stream({buffer.data(), static_cast<std::size_t>(count)});
      const auto room = output.size() < limit ? limit - output.size() : 0;
      const auto take = std::min(room, static_cast<std::size_t>(count));
      if (take) output.append(buffer.data(), take);
      if (take < static_cast<std::size_t>(count)) truncated = true;
    }
    close(fd);
  });
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  int status = 0;
  bool settled = false;
  bool expired = false;
  while (!settled) {
    const auto waited = waitpid(pid, &status, WNOHANG);
    if (waited == pid) { settled = true; break; }
    if (waited < 0) break;
    if (stop.stop_requested() || revoked.stop_requested()) {
      ::kill(-pid, SIGKILL);
      waitpid(pid, &status, 0);
      reader.join();
      return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
    }
    if (timeout.count() > 0 && std::chrono::steady_clock::now() >= deadline) {
      expired = true;
      ::kill(-pid, SIGKILL);
      waitpid(pid, &status, 0);
      reader.join();
      return Result::Failure({kit::ErrorCode::DeadlineExceeded, "Command timed out."});
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (!settled) {
    ::kill(-pid, SIGKILL);
    waitpid(pid, &status, 0);
  } else {
    ::kill(-pid, SIGKILL);
  }
  if (reader.joinable()) reader.join();
  if (expired) return Result::Failure({kit::ErrorCode::DeadlineExceeded, "Command timed out."});
  const int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
  return Result::Success(CommandOutput{exit_code, std::move(output), truncated.load()});
}
#endif

std::vector<ShellOption> ListShells() {
  std::vector<ShellOption> result;
  // /bin and /usr/bin may be aliases. Keep sh and bash distinct even when
  // they refer to the same binary, since argv[0] can change shell behavior.
  std::map<std::tuple<std::string, dev_t, ino_t>, std::size_t> seen;
  auto add = [&](std::string path) {
    while (!path.empty() && (path.back() == '\r' || path.back() == '\n' || path.back() == ' ' || path.back() == '\t'))
      path.pop_back();
    std::size_t start = 0;
    while (start < path.size() && (path[start] == ' ' || path[start] == '\t')) ++start;
    if (start > 0) path.erase(0, start);
    if (path.empty() || path.front() != '/') return;
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || access(path.c_str(), X_OK) != 0) return;
    const auto name = path.substr(path.rfind('/') + 1);
    auto [it, inserted] = seen.try_emplace(std::tuple{name, info.st_dev, info.st_ino}, result.size());
    if (inserted) result.push_back({path, name});
    else {
      auto& item = result[it->second];
      if (item.id != path && std::ranges::find(item.aliases, path) == item.aliases.end())
        item.aliases.push_back(path);
    }
  };
  if (std::ifstream file("/etc/shells"); file.is_open()) {
    std::string line;
    while (std::getline(file, line)) {
      if (!line.empty() && line.front() != '#') add(std::move(line));
    }
  }
  for (const char* fallback : {"/bin/sh", "/bin/bash", "/usr/bin/bash", "/bin/zsh", "/usr/bin/zsh", "/usr/bin/fish"}) {
    add(fallback);
  }
  std::ranges::sort(result, [](const ShellOption& a, const ShellOption& b) {
    return a.label == b.label ? a.id < b.id : a.label < b.label;
  });
  for (std::size_t i = 0; i < result.size();) {
    auto end = i + 1;
    while (end < result.size() && result[end].label == result[i].label) ++end;
    if (end > i + 1)
      for (auto j = i; j < end; ++j) result[j].label = result[j].id;
    i = end;
  }
  return result;
}

kit::AgentResult<CommandOutput> RunCommand(Directory directory, CommandPlan plan, std::stop_token stop) {
  using Result = kit::AgentResult<CommandOutput>;
  using namespace std::chrono_literals;
  const auto invalid = kit::AgentError{kit::ErrorCode::PermissionDenied, "Command not permitted."};
  const auto conflict = kit::AgentError{kit::ErrorCode::Conflict, "Target changed after preview."};
  Descriptor root(OpenRoot(directory.path));
  if (IdentifyRoot(directory.path, root.value) != directory || (!plan.shell && !WorkspaceAccess::ValidPath(plan.path)))
    return Result::Failure(invalid);
  if (plan.shell) {
#if ARIAMIST_LINUX_WORKSPACE
    return linux_host::RunShell(root.value, plan.command.c_str(), stop, plan.revoked, plan.timeout, true,
                                plan.executable.empty() ? nullptr : plan.executable.c_str(), plan.stream);
#else
    return RunShellPosix(root.value, plan.command, stop, plan.revoked, plan.timeout, plan.executable, plan.stream);
#endif
  }
  if (plan.command == "wc_lines") {
    Descriptor file(OpenBelow(root.value, plan.path));
    auto snapshot = Snapshot(file.value, stop);
    if (!snapshot || snapshot->version != plan.baseline) return Result::Failure(conflict);
#if ARIAMIST_LINUX_WORKSPACE
    const char* argv[] = {"/usr/bin/wc", "-l", nullptr};
    auto result = linux_host::Run(root.value, argv, snapshot->text.c_str(), stop, plan.revoked, 3s, false);
    if (!result.Succeeded()) return Result::Failure(result.Error());
    return Result::Success(CommandOutput{0, std::move(result).Value(), false});
#else
    if (stop.stop_requested() || plan.revoked.stop_requested()) return Result::Failure(invalid);
    return Result::Success(CommandOutput{0, std::to_string(std::ranges::count(snapshot->text, '\n')), false});
#endif
  }
  if (plan.command != "mkdir" || plan.path.contains('/')) return Result::Failure(invalid);
  if (!Absent(directory, plan.path)) return Result::Failure(conflict);
#if ARIAMIST_LINUX_WORKSPACE
  const char* argv[] = {"/usr/bin/mkdir", "-m", "0700", "--", plan.path.c_str(), nullptr};
  auto result = linux_host::Run(root.value, argv, nullptr, stop, plan.revoked, 3s, true);
  if (!result.Succeeded()) return Result::Failure(result.Error());
#else
  if (stop.stop_requested() || plan.revoked.stop_requested() || mkdirat(root.value, plan.path.c_str(), 0700) != 0)
    return Result::Failure(invalid);
#endif
  Descriptor created(OpenBelow(root.value, plan.path, true));
  auto info = IdentifyRoot(plan.path, created.value);
  if (!info || fsync(root.value) != 0)
    return Result::Failure({kit::ErrorCode::ResultUnknown, "Inspect the directory before retrying."});
  return Result::Success(CommandOutput{0, info->identity, false});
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
  if (cancelled.Succeeded() || cancelled.Error().code != kit::ErrorCode::AlreadyClosed) return false;
#if ARIAMIST_LINUX_WORKSPACE
  // Substitute echo for the interpreter. No sudo, polkit or password prompt runs in tests.
  const auto script_is = [&](const char* command, const std::string& expected) {
    auto result = linux_host::RunShell(root.value, command, {}, {}, 5s, true, "/usr/bin/echo");
    return result.Succeeded() && result.Value().exit_code == 0 && result.Value().output == "-c " + expected + "\n";
  };
  if (!script_is("  sudo id", "/usr/bin/sudo -A -k id") ||
      !script_is("/bin/sudo cat 'a b' | wc -l", "/usr/bin/sudo -A -k cat 'a b' | wc -l") ||
      !script_is("pkexec /usr/bin/id", "/usr/bin/pkexec --disable-internal-agent --keep-cwd /usr/bin/id") ||
      !script_is("printf sudo", "printf sudo") || !script_is("sudoedit example", "sudoedit example")) return false;
  auto job = linux_host::RunShell(root.value, "sudo id", {}, {}, 0ms, true, "/usr/bin/echo");
  if (job.Succeeded() || job.Error().code != kit::ErrorCode::InvalidArgument) return false;
  auto shell_timed = linux_host::RunShell(root.value, "sleep 15", {}, {}, 100ms, true);
  if (shell_timed.Succeeded() || shell_timed.Error().code != kit::ErrorCode::DeadlineExceeded) return false;
  std::stop_source shell_stop;
  std::jthread shell_cancel([&] { std::this_thread::sleep_for(100ms); shell_stop.request_stop(); });
  auto shell_cancelled = linux_host::RunShell(root.value, "sleep 15", shell_stop.get_token(), {}, 5s, true);
  if (shell_cancelled.Succeeded() || shell_cancelled.Error().code != kit::ErrorCode::AlreadyClosed) return false;
  auto shell_ok = linux_host::RunShell(root.value, "printf shell-ok", {}, {}, 5s, true);
  if (!shell_ok.Succeeded() || shell_ok.Value().exit_code != 0 || shell_ok.Value().output != "shell-ok") return false;
  auto shell_fail = linux_host::RunShell(root.value, "printf shell-fail; exit 7", {}, {}, 5s, true);
  if (!shell_fail.Succeeded() || shell_fail.Value().exit_code != 7 ||
      shell_fail.Value().output.find("shell-fail") == std::string::npos) return false;
  auto shell_cap = linux_host::RunShell(root.value, "head -c 200000 /dev/zero | tr '\\0' x", {}, {}, 5s, true);
  if (!shell_cap.Succeeded() || !shell_cap.Value().truncated || shell_cap.Value().output.size() > 128 * 1024) return false;
  // A shell that spawns children must be killed as a group on timeout.
  const auto started = std::chrono::steady_clock::now();
  auto shell_group = linux_host::RunShell(root.value, "sleep 30 & wait", {}, {}, 100ms, true);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  if (shell_group.Succeeded() || shell_group.Error().code != kit::ErrorCode::DeadlineExceeded ||
      elapsed > std::chrono::seconds(2)) return false;
#endif
  return true;
}
#endif

} // namespace ariamist
#endif
