#include "storage/diagnostics.h"

#if ARIAMIST_DESKTOP
#include <huxerui/agentkit/store.h>

#include <cstdlib>
#include <exception>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

namespace ariamist::diagnostics {
namespace {
namespace fs = std::filesystem;
namespace kit = huxerui::agentkit;

bool ValidId(std::string_view id) {
  return !id.empty() && id.size() <= 96 && id.find_first_not_of("0123456789-") == id.npos;
}

std::string Filter(std::string_view message) {
  std::string text(message);
  for (auto& c : text) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
  auto lower = text;
  for (auto& c : lower) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  for (auto key : {"authorization", "bearer", "api_key", "api-key", "apikey", "api key", "token",
                   "password", "secret", "cookie", "sk-", "://", "signature", "private key"}) {
    if (!lower.contains(key)) continue;
    auto split = text.find(": ");
    return (text.starts_with("HuxerUI ") && split != text.npos ? text.substr(0, split + 2) : "") + "[redacted]";
  }
  return text;
}

void Append(const fs::path& directory, const std::string& line) {
  const auto file = directory / "ariamist.log";
  std::error_code error;
  auto size = fs::file_size(file, error);
  if (!error && size + line.size() + 1 > 5 * 1024 * 1024) {
    auto old = directory / "ariamist.log.1";
    auto oldest = directory / "ariamist.log.2";
    fs::remove(oldest, error);
    if (fs::exists(old)) fs::rename(old, oldest);
    fs::rename(file, old);
  }
  std::ofstream(file, std::ios::app | std::ios::binary) << line << '\n';
}

// Keep disk access off the UI thread, including during error-page composition.
struct Log {
  std::mutex mutex;
  std::condition_variable pending;
  std::deque<std::string> lines;
  std::string active, context;
  fs::path path;
  bool stopping = false;
  std::thread writer;

  ~Log() {
    if (!writer.joinable()) return;
    {
      std::lock_guard lock(mutex);
      stopping = true;
    }
    pending.notify_one();
    writer.join();
  }

  void Run() {
    std::error_code error;
    fs::create_directories(path, error);
    std::unique_lock lock(mutex);
    for (;;) {
      pending.wait(lock, [&] { return stopping || !lines.empty(); });
      if (lines.empty()) return;
      auto line = std::move(lines.front());
      lines.pop_front();
      lock.unlock();
      try { Append(path, line); } catch (...) {} // Diagnostics must not break the host.
      lock.lock();
    }
  }

  void Queue(std::string line) {
    using namespace std::chrono;
    if (lines.size() >= 256) lines.pop_front();
    lines.push_back(std::to_string(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count())
                    + " " + line);
    pending.notify_one();
  }
};

Log log;

class ObservedStore final : public kit::SessionStore {
  std::shared_ptr<kit::SessionStore> inner_;
public:
  explicit ObservedStore(std::shared_ptr<kit::SessionStore> inner) : inner_(std::move(inner)) {}
  kit::Async<kit::StoreImage> LoadAsync(std::vector<kit::StoreRead> reads) override {
    return inner_->LoadAsync(std::move(reads));
  }
  kit::Async<std::optional<kit::Revision>> FindCommitAsync(kit::CommitId id) override {
    return inner_->FindCommitAsync(std::move(id));
  }
  kit::Async<kit::Revision> CommitAsync(kit::StoreTransaction transaction) override {
    constexpr std::string_view prefix = "agentkit.session-events/";
    std::string session, first, last;
    for (const auto& write : transaction.writes) {
      if (!write.collection.starts_with(prefix) || !ValidId(write.key)) continue;
      const auto id = std::string_view(write.collection).substr(prefix.size());
      if (!ValidId(id) || (!session.empty() && id != session)) continue;
      session = id;
      if (first.empty() || write.key < first) first = write.key;
      if (last.empty() || write.key > last) last = write.key;
    }
    const auto before = transaction.expected_store_revision;
    const auto commit = transaction.commit.value;
    auto result = co_await inner_->CommitAsync(std::move(transaction));
    std::lock_guard lock(log.mutex);
    auto context = "commit_id=" + (ValidId(commit) ? commit : "-");
    if (result.Succeeded()) {
      context += " revision=" + std::to_string(result.Value());
      log.context = context;
    } else {
      context += " failed";
    }
    log.Queue("commit from=" + std::to_string(before) + " " + context +
              (session.empty() ? "" : " session_id=" + session + " events=" + first + ".." + last));
    co_return result;
  }
};
} // namespace

void Start(fs::path directory) {
  if (log.writer.joinable()) return;
  log.path = std::move(directory);
  try {
    log.writer = std::thread([] { log.Run(); });
  } catch (const std::system_error&) {
    return;
  }
  Action("startup version=" ARIAMIST_VERSION);
}

// Fatal paths cannot wait for the queue or take its mutex. Keep just the most recent failure.
void InstallTerminationHandler() {
  std::set_terminate([]() noexcept {
    try {
      std::ofstream file(log.path / "terminate.log", std::ios::trunc);
      file << "Ariamist " ARIAMIST_VERSION " std::terminate" << std::endl;
      if (auto error = std::current_exception()) {
        try {
          std::rethrow_exception(error);
        } catch (const std::exception& e) {
          file << Filter(std::string_view(e.what()).substr(0, 1024)) << std::endl;
        } catch (...) {
          file << "Unknown exception" << std::endl;
        }
      }
    } catch (...) {}
    std::abort();
  });
}

bool Enabled() { return log.writer.joinable(); }

std::shared_ptr<kit::SessionStore> Observe(std::shared_ptr<kit::SessionStore> store) {
  return std::make_shared<ObservedStore>(std::move(store));
}

void Database(std::uint64_t schema, std::uint64_t revision, std::string_view commit) {
  std::lock_guard lock(log.mutex);
  log.context = "revision=" + std::to_string(revision) + " commit_id=" + (ValidId(commit) ? std::string(commit) : "-");
  log.Queue("database schema_version=" + std::to_string(schema) + " " + log.context);
}

void Action(std::string_view operation, std::string_view session, std::uint64_t sequence) {
  if (!Enabled()) return;
  std::lock_guard lock(log.mutex);
  const auto id = ValidId(session) ? std::string(session) : "";
  if (operation == "open") log.active = id;
  log.Queue(std::string(operation) + (id.empty() ? "" : " session_id=" + id)
            + (sequence ? " sequence=" + std::to_string(sequence) : "") + " " + log.context);
}

std::string Report(std::string_view message) {
  std::lock_guard lock(log.mutex);
  auto report = Filter(message) + "\nAriamist " ARIAMIST_VERSION " session_id=" +
                (log.active.empty() ? "-" : log.active) + " " + log.context;
  if (Enabled()) log.Queue(report);
  return report;
}

bool CanSkip() {
  std::lock_guard lock(log.mutex);
  return !log.active.empty();
}

bool SkipOnRestart() {
  std::string id;
  {
    std::lock_guard lock(log.mutex);
    id = log.active;
  }
  if (id.empty()) return false;
  std::ofstream marker(log.path / "skip-once");
  marker << id;
  marker.close();
  return marker.good();
}

bool ShouldSkip(std::string session) {
  try {
    auto file = log.path / "skip-once";
    std::ifstream marker(file);
    std::string id;
    marker.width(98);
    if (!(marker >> id)) return false;
    marker.close();
    fs::remove(file);
    return ValidId(id) && id == session;
  } catch (...) {
    return false;
  }
}

} // namespace ariamist::diagnostics
#endif
