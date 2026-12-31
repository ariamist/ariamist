#pragma once

#include <huxerui/agentkit/types.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <cstring>
#include <gio/gio.h>
#include <mutex>
#include <signal.h>
#include <thread>
#include <unistd.h>
#include "workspace/access.h"
#include "elevation.h"

namespace ariamist::linux_host {

#if ARIAMIST_PROCESS_TESTS
inline std::atomic<int> launches = 0;
#endif

/// Call only on a worker, with fixed executable and option lists from this adapter.
inline huxerui::agentkit::AgentResult<std::string> Run(int root, const char* const* argv, const char* input,
    std::stop_token stop, std::stop_token revoked, std::chrono::milliseconds timeout, bool changes) {
  namespace kit = huxerui::agentkit;
  using Result = kit::AgentResult<std::string>;
  auto flags = G_SUBPROCESS_FLAGS_STDERR_SILENCE |
      (input ? G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE : G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(flags));
  char* empty[] = {nullptr};
  g_subprocess_launcher_set_environ(launcher, empty);
  g_subprocess_launcher_setenv(launcher, "LC_ALL", "C", true);
  const auto cwd = "/proc/self/fd/" + std::to_string(root);
  g_subprocess_launcher_set_cwd(launcher, cwd.c_str());
  if (stop.stop_requested() || revoked.stop_requested())
    return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv, nullptr);
  if (!child) return Result::Failure({kit::ErrorCode::Unsupported, "Command unavailable."});

#if ARIAMIST_PROCESS_TESTS
  ++launches;
#endif
  std::atomic<bool> expired = false;
  auto kill = [child] { g_subprocess_force_exit(child); };
  std::stop_callback cancel(stop, kill);
  std::stop_callback revoke(revoked, kill);
  std::jthread deadline([&](std::stop_token shutdown) {
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable_any condition;
    condition.wait_for(lock, shutdown, timeout, [] { return false; });
    if (!shutdown.stop_requested()) {
      expired = true;
      kill();
    }
  });
  g_autofree char* output = nullptr;
  // The only stdout producer is wc -l on at most 64 KiB; no file data or stderr is forwarded.
  bool read = !input || g_subprocess_communicate_utf8(child, input, nullptr, &output, nullptr, nullptr);
  const bool settled = g_subprocess_wait(child, nullptr, nullptr);
  deadline.request_stop();
  deadline.join();
  if (read && settled && g_subprocess_get_successful(child)) {
    if (output && std::strlen(output) > 64) return Result::Failure({kit::ErrorCode::BudgetExceeded, "Output limit exceeded."});
    return Result::Success(output ? g_strstrip(output) : "");
  }
  if (changes && (!settled || g_subprocess_get_if_signaled(child)))
    return Result::Failure({kit::ErrorCode::ResultUnknown, "Inspect the directory before retrying."});
  if (expired) return Result::Failure({kit::ErrorCode::DeadlineExceeded, "Command timed out."});
  if (stop.stop_requested() || revoked.stop_requested())
    return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  return Result::Failure({kit::ErrorCode::InvalidState, "Command failed."});
}

// sudo launches the helper itself with a private password pipe. Never capture
// helper output in the command's stdout/stderr or consult the workspace PATH.
inline const char* DesktopAskpass() {
  if (const char* configured = g_getenv("SUDO_ASKPASS"); configured && *configured)
    return configured[0] == '/' ? configured : nullptr;
  for (const char* path : {"/usr/libexec/openssh/gnome-ssh-askpass", "/usr/lib/openssh/gnome-ssh-askpass",
                           "/usr/bin/ssh-askpass", "/usr/bin/ksshaskpass", "/usr/lib/ssh/ssh-askpass"}) {
    if (access(path, X_OK) == 0) return path;
  }
  return nullptr; // Fall back to the system's sudo.conf.
}

inline void ChildProcessGroup(gpointer) { setpgid(0, 0); }

inline huxerui::agentkit::AgentResult<ariamist::CommandOutput> RunShell(int root, const char* command,
    std::stop_token stop, std::stop_token revoked, std::chrono::milliseconds timeout, bool changes,
    const char* shell = nullptr, const std::function<void(std::string_view)>& stream = {}) {
  namespace kit = huxerui::agentkit;
  using Result = kit::AgentResult<ariamist::CommandOutput>;
  constexpr std::size_t limit = 128 * 1024;
  if (!command || !*command) return Result::Failure({kit::ErrorCode::InvalidArgument, "Command is empty."});
  if (stop.stop_requested() || revoked.stop_requested())
    return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  const auto flags = static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(flags);
  g_subprocess_launcher_setenv(launcher, "LC_ALL", "C", true);
  g_subprocess_launcher_setenv(launcher, "GIT_TERMINAL_PROMPT", "0", true);
  g_subprocess_launcher_setenv(launcher, "GCM_INTERACTIVE", "never", true);
  g_subprocess_launcher_setenv(launcher, "PAGER", "cat", true);
  g_subprocess_launcher_setenv(launcher, "GIT_PAGER", "cat", true);
  const auto cwd = "/proc/self/fd/" + std::to_string(root);
  g_subprocess_launcher_set_cwd(launcher, cwd.c_str());
  g_subprocess_launcher_set_child_setup(launcher, &ChildProcessGroup, nullptr, nullptr);
  const char* interpreter = "/bin/sh";
  if (shell && *shell) {
    if (shell[0] != '/' || access(shell, X_OK) != 0)
      return Result::Failure({kit::ErrorCode::Unsupported, "Selected terminal is unavailable. Update it in Settings."});
    interpreter = shell;
  }
  const auto elevation = ElevationFor(command);
  if (elevation != Elevation::None && timeout.count() == 0)
    return Result::Failure({kit::ErrorCode::InvalidArgument, "Desktop authentication requires a foreground command."});
  if (elevation == Elevation::Sudo) {
    if (auto helper = DesktopAskpass()) g_subprocess_launcher_setenv(launcher, "SUDO_ASKPASS", helper, true);
    else g_subprocess_launcher_unsetenv(launcher, "SUDO_ASKPASS");
  }
  const auto script = DesktopCommand(command, elevation);
  const char* argv[] = {interpreter, "-c", script.c_str(), nullptr};
  g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv, nullptr);
  if (!child) return Result::Failure({kit::ErrorCode::Unsupported, "Shell unavailable."});
#if ARIAMIST_PROCESS_TESTS
  ++launches;
#endif
  if (stream) stream({});
  if (auto* input = g_subprocess_get_stdin_pipe(child))
    g_output_stream_close(input, nullptr, nullptr);
  gint64 pid = 0;
  if (const char* id = g_subprocess_get_identifier(child)) {
    auto begin = id;
    auto end = id + std::strlen(id);
    std::from_chars(begin, end, pid);
  }
  auto kill = [child = static_cast<GSubprocess*>(child), pid] {
    if (pid > 0) ::kill(static_cast<pid_t>(-pid), SIGKILL);
    g_subprocess_force_exit(child);
  };
  std::atomic<bool> expired = false;
  std::stop_callback cancel(stop, kill);
  std::stop_callback revoke(revoked, kill);
  std::jthread deadline;
  if (timeout.count() > 0) deadline = std::jthread([&](std::stop_token shutdown) {
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable_any condition;
    condition.wait_for(lock, shutdown, timeout, [] { return false; });
    if (!shutdown.stop_requested()) {
      expired = true;
      kill();
    }
  });
  std::string output;
  std::atomic<bool> truncated = false;
  GInputStream* pipe = g_subprocess_get_stdout_pipe(child);
  std::thread reader([pipe, &output, &truncated, &stream] {
    if (!pipe) return;
    std::array<char, 8192> buffer{};
    for (;;) {
      auto count = g_input_stream_read(pipe, buffer.data(), buffer.size(), nullptr, nullptr);
      if (count <= 0) break;
      if (stream) stream({buffer.data(), static_cast<std::size_t>(count)});
      const std::size_t room = output.size() < limit ? limit - output.size() : 0;
      const auto take = std::min(room, static_cast<std::size_t>(count));
      if (take) output.append(buffer.data(), take);
      if (take < static_cast<std::size_t>(count)) truncated = true;
    }
  });
  const bool settled = g_subprocess_wait(child, nullptr, nullptr);
  if (pid > 0) ::kill(static_cast<pid_t>(-pid), SIGKILL);
  deadline.request_stop();
  if (deadline.joinable()) deadline.join();
  if (reader.joinable()) reader.join();
  gchar* valid = g_utf8_make_valid(output.data(), static_cast<gssize>(output.size()));
  std::string text = valid ? valid : std::string{};
  g_free(valid);
  if (!settled) return Result::Failure({kit::ErrorCode::InvalidState, "Command could not be collected."});
  if (expired) return Result::Failure({kit::ErrorCode::DeadlineExceeded, "Command timed out."});
  if (stop.stop_requested() || revoked.stop_requested())
    return Result::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  if (g_subprocess_get_if_signaled(child)) {
    if (changes) return Result::Failure({kit::ErrorCode::ResultUnknown, "Inspect the workspace before retrying."});
    return Result::Failure({kit::ErrorCode::InvalidState, "Command was terminated."});
  }
  const int exit_code = g_subprocess_get_successful(child) ? 0 :
      (g_subprocess_get_if_exited(child) ? g_subprocess_get_exit_status(child) : 1);
  return Result::Success(ariamist::CommandOutput{exit_code, std::move(text), truncated.load()});
}

} // namespace ariamist::linux_host
