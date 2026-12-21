#include "mcp/wire.h"

#include <gio/gio.h>
#include <array>
#include <thread>

namespace ariamist::mcp {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// All pipe access, including shutdown, is serialized on one HuxerUI worker sequence.
struct Child {
  McpEndpoint endpoint;
  GSubprocess* process = nullptr;
  std::string pending;

  explicit Child(McpEndpoint config) : endpoint(std::move(config)) {}
  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
  ~Child() {
    // The final reference may be dropped on the UI thread if the owning task was cancelled.
    if (process) {
      g_subprocess_force_exit(process);
      g_object_unref(process);
    }
  }

  void Close() {
    if (!process) return;
    pending.clear();
    g_output_stream_close(g_subprocess_get_stdin_pipe(process), nullptr, nullptr);
    for (int i = 0; i < 20 && g_subprocess_get_identifier(process); ++i) std::this_thread::sleep_for(5ms);
    if (g_subprocess_get_identifier(process)) g_subprocess_force_exit(process);
    g_subprocess_wait(process, nullptr, nullptr);
    g_clear_object(&process);
  }

  bool Launch() {
    auto flags = G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE;
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(flags));
    char* empty[] = {nullptr};
    g_subprocess_launcher_set_environ(launcher, empty);
    g_subprocess_launcher_setenv(launcher, "PATH", "/usr/bin:/bin", true);
    g_subprocess_launcher_setenv(launcher, "LC_ALL", "C.UTF-8", true);
    g_subprocess_launcher_set_cwd(launcher, "/");
    std::vector<const char*> argv{endpoint.address.c_str()};
    for (const auto& arg : endpoint.arguments) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    process = g_subprocess_launcher_spawnv(launcher, argv.data(), nullptr);
    return process && G_IS_POLLABLE_INPUT_STREAM(g_subprocess_get_stdout_pipe(process)) &&
           G_IS_POLLABLE_OUTPUT_STREAM(g_subprocess_get_stdin_pipe(process));
  }

  Result Send(Request request, std::stop_token stop, std::stop_token task) {
    const auto deadline = Clock::now() + endpoint.timeout;
    auto cancelled = [&] { return stop.stop_requested() || task.stop_requested(); };
    auto fail = [&](Code code, const char* diagnostic) {
      Close();
      return Result::Failure({code, diagnostic});
    };
    if (cancelled()) return fail(Code::AlreadyClosed, "MCP exchange cancelled.");
    if (!process && (request.method != "tools/list" || !Launch()))
      return fail(Code::NotFound, "MCP process could not start.");
    auto input = G_POLLABLE_INPUT_STREAM(g_subprocess_get_stdout_pipe(process));
    auto output = G_POLLABLE_OUTPUT_STREAM(g_subprocess_get_stdin_pipe(process));
    request.body += '\n';
    std::string_view remaining = request.body;
    Decoder decoder{request.id};
    std::array<char, 16384> chunk;
    std::size_t total = pending.size();
    while (true) {
      if (cancelled() || Clock::now() >= deadline) {
        if (remaining.empty())
          g_pollable_output_stream_write_nonblocking(output, request.cancellation.data(), request.cancellation.size(),
                                                     nullptr, nullptr);
        return cancelled() ? fail(Code::AlreadyClosed, "MCP exchange cancelled.")
                           : fail(Code::DeadlineExceeded, "MCP process timed out.");
      }
      g_autoptr(GError) error = nullptr;
      if (!remaining.empty()) {
        auto count = g_pollable_output_stream_write_nonblocking(output, remaining.data(), remaining.size(), nullptr, &error);
        if (count > 0) {
          remaining.remove_prefix(static_cast<std::size_t>(count));
          continue;
        }
      } else {
        if (auto end = pending.find('\n'); end != std::string::npos) {
          auto result = decoder.Frame(std::string_view(pending).substr(0, end));
          pending.erase(0, end + 1);
          if (!result) continue;
          if (!result->Succeeded()) Close();
          return std::move(*result);
        }
        auto count = g_pollable_input_stream_read_nonblocking(input, chunk.data(), chunk.size(), nullptr, &error);
        if (count > 0) {
          total += count;
          if (total > max_bytes) return fail(Code::BudgetExceeded, "MCP response too large.");
          pending.append(chunk.data(), count);
          continue;
        }
      }
      if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
        return fail(Code::ProviderFailure, "MCP process closed the stream.");
      std::this_thread::sleep_for(4ms);
    }
  }
};

class StdioChannel final : public Channel {
public:
  explicit StdioChannel(McpEndpoint endpoint) : child_(std::make_shared<Child>(std::move(endpoint))) {}
  kit::Async<Reply> Send(Request request, std::stop_token stop) override {
    return worker_.Run([](std::stop_token task, std::shared_ptr<Child> child, Request input, std::stop_token token) {
      return child->Send(std::move(input), token, task);
    }, child_, std::move(request), stop);
  }
  huxerui::Task<void> Close() override {
    return worker_.Run([](std::stop_token, std::shared_ptr<Child> child) { child->Close(); }, child_);
  }
private:
  huxerui::WorkerSequence worker_;
  std::shared_ptr<Child> child_;
};
} // namespace

std::shared_ptr<Channel> Stdio(McpEndpoint endpoint) {
  return std::make_shared<StdioChannel>(std::move(endpoint));
}
} // namespace ariamist::mcp
