#pragma once

#include <huxerui/agentkit/types.h>
#include <functional>

namespace ariamist {

/// Only the inverse hunk and its offset are retained, never the rest of the file.
struct FileReceipt {
  std::string call;
  std::string session;
  std::string workspace;
  std::string path;
  std::string before;
  std::string after;
  std::string removed;
  std::string inserted;
  std::int64_t offset = 0;
  std::string operation = "edit";
  // Command output, or the decimal artifact revision for a versioned edit.
  std::string output;
};

struct FileJournal {
  std::function<huxerui::agentkit::Async<void>(FileReceipt)> save;
  std::function<huxerui::agentkit::Async<std::optional<FileReceipt>>(std::string)> find;
};

} // namespace ariamist
