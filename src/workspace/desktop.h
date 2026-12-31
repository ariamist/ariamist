#pragma once

#include "workspace/access.h"
#include "workspace/arguments.h"
#include "workspace/preview.h"

namespace ariamist::desktop {
inline constexpr std::size_t limit = workspace::kTextLimit;
std::optional<std::string> Preview(Directory directory, std::string path, std::stop_token stop);
std::optional<FileSnapshot> OfficeSnapshot(Directory directory, std::string path, std::stop_token stop);
huxerui::agentkit::AgentResult<std::string> WriteOffice(Directory directory, Replacement patch, std::stop_token stop);
std::string Digest(std::string_view text);
std::optional<Directory> InspectDirectory(std::string path);
std::optional<FileSnapshot> InspectFile(Directory directory, std::string path, std::stop_token stop);
huxerui::agentkit::AgentResult<std::string> Replace(Directory directory, Replacement patch, std::stop_token stop);
huxerui::agentkit::AgentResult<std::string> Create(Directory directory, std::string path, std::string text, std::stop_token stop);
bool Absent(Directory directory, std::string name);
huxerui::agentkit::AgentResult<CommandOutput> RunCommand(Directory directory, CommandPlan plan, std::stop_token stop);
std::vector<ShellOption> ListShells();
std::optional<std::vector<DirectoryEntry>> List(Directory directory, std::string path, std::stop_token stop);

// Count each entry against the budget, even if hidden or ineligible for reading.
enum class Kind { Skip, Directory, File };
using Visitor = std::function<bool(std::string_view, Kind)>;
bool Visit(const Directory& directory, const std::string& path, const Visitor& visitor);
} // namespace ariamist::desktop
