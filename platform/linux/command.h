#pragma once

#include <huxerui/agentkit/types.h>
#include <atomic>
#include <cstring>
#include <condition_variable>
#include <gio/gio.h>
#include <thread>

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

} // namespace ariamist::linux_host
