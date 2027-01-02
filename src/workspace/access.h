#pragma once

#include <huxerui/agentkit/runtime.h>

#include "receipt.h"
#include "computer.h"
#include "projects/tree.h"
#include <set>

namespace ariamist {

enum class SessionApproval { Ask, AllowEdits, AllowAll };

/// Host bridge for the active session. The opaque target changes whenever the document is replaced.
struct BrowserControl {
  struct Target {
    std::string id;
    std::string origin;
  };
  std::function<std::optional<Target>(bool open)> inspect;
  std::function<huxerui::Task<std::optional<std::string>>(
      std::string target, std::string action, std::string url, std::stop_token)> perform;
};

struct Directory {
  std::string path;
  std::string identity;
  bool operator==(const Directory&) const = default;
};

struct FileSnapshot {
  std::string text;
  std::string version;
};

struct DirectoryEntry {
  std::string name;
  bool directory = false;
  bool operator==(const DirectoryEntry&) const = default;
};

struct SkillFiles {
  std::string name;
  std::string instructions;
  huxerui::agentkit::Revision version = 0;
  std::map<std::string, std::string> resources;
};

struct Replacement {
  std::string path;
  std::string expected_version;
  std::string text;
  std::stop_token revoked;
};

struct CommandOutput {
  int exit_code = 0;
  std::string output;
  bool truncated = false;
};

struct ShellLog {
  std::string command;
  std::string output;
  std::string status;
  std::optional<int> exit_code;
  bool background = false;
  bool running = false;
  bool truncated = false;
  bool operator==(const ShellLog&) const = default;
};

struct ShellOption {
  std::string id;
  std::string label;
  std::vector<std::string> aliases;
  bool operator==(const ShellOption&) const = default;
};

struct CommandPlan {
  std::string command;
  std::string path;
  std::string baseline;
  bool shell = false;
  std::chrono::milliseconds timeout{30000};
  std::stop_token revoked;
  std::string executable;
  // Empty chunk signals successful launch. Readers continue draining after the output cap.
  std::function<void(std::string_view)> stream;
};

/// Synchronous host operations. The registry invokes them on HuxerUI workers.
struct DirectoryBackend {
  std::function<std::optional<Directory>(std::string)> inspect;
  std::function<std::optional<std::string>(Directory, std::string, std::stop_token)> read;
  std::function<std::optional<std::string>(Directory, std::string, std::stop_token, std::stop_token)> search;
  std::function<std::optional<FileSnapshot>(Directory, std::string, std::stop_token)> snapshot;
  std::function<huxerui::agentkit::AgentResult<std::string>(Directory, Replacement, std::stop_token)> replace;
  std::function<huxerui::agentkit::AgentResult<std::string>(Directory, std::string, std::string, std::stop_token)> create;
  std::function<bool(Directory, std::string)> absent;
  std::function<huxerui::agentkit::AgentResult<CommandOutput>(Directory, CommandPlan, std::stop_token)> command;
  std::function<std::vector<SkillFiles>(Directory, std::string, std::stop_token, std::stop_token)> skills;
  std::function<std::optional<std::vector<DirectoryEntry>>(Directory, std::string, std::stop_token)> list;
  std::function<std::vector<ShellOption>()> shells;
  // UI previews do not expose arbitrary bytes to the model.
  std::function<std::optional<std::string>(Directory, std::string, std::stop_token)> preview;
#if ARIAMIST_DESKTOP
  decltype(snapshot) office_snapshot;
  decltype(replace) office_write;
#endif
};

#if ARIAMIST_DESKTOP
DirectoryBackend DesktopDirectories();
#endif

class WorkspaceAccess final : public huxerui::agentkit::SkillSource,
                              public std::enable_shared_from_this<WorkspaceAccess> {
  using WorkspaceId = huxerui::agentkit::WorkspaceId;
  using SessionId = huxerui::agentkit::SessionId;
  using Model = huxerui::agentkit::ModelProviderRef;
  struct Grant {
    WorkspaceId workspace;
    Model model;
    std::string nonce;
    std::stop_source revocation;
    std::map<std::string, WorkspaceId> roots;
    std::optional<WorkspaceId> anchor;
    std::string Alias() const {
      for (const auto& [alias, root] : roots) if (root == workspace) return alias;
      return {};
    }
  };

public:
  WorkspaceAccess(DirectoryBackend backend, std::function<bool()> available);
  bool Available() const;
  void Restore(const std::map<std::string, std::string>& settings);
  std::optional<Directory> Lookup(const WorkspaceId& id) const;
  WorkspaceId Identify(const Directory& directory) const;
  void Bind(WorkspaceId id, Directory directory);
  void Forget(const WorkspaceId& id);
  void SetModel(const Model& model, bool capable);
  bool Supports(const Model& model) const;
  bool ToolCapable(const Model& model) const { return capable_.contains(model); }
  bool Granted(const SessionId& session, const WorkspaceId& id, const Model& model) const;
  huxerui::Task<std::optional<Directory>> Inspect(std::string path) const;
  huxerui::Task<std::optional<std::vector<DirectoryEntry>>> List(
      SessionId session, WorkspaceId id, Model model, std::string path) const;
  huxerui::Task<std::optional<std::string>> ReadPreview(
      SessionId session, WorkspaceId id, Model model, std::string path) const;
#if ARIAMIST_DESKTOP
  huxerui::Task<std::optional<FileSnapshot>> OpenOffice(SessionId, WorkspaceId, Model, std::string path) const;
  huxerui::agentkit::Async<std::string> SaveOffice(SessionId, WorkspaceId, Model, Replacement patch) const;
#endif
  huxerui::Task<bool> Allow(SessionId session, WorkspaceId id, Model model);
  bool HasGrant(const SessionId& session) const;
  void Revoke(const SessionId& session);
  void Revoke(const SessionId& session, const WorkspaceId& id);
  bool HasGrant(const SessionId& session, const WorkspaceId& id) const;
  SessionApproval Approval(const SessionId& session) const;
  void SetApproval(const SessionId& session, SessionApproval mode);
  void Sync(const ProjectTree& projects);
  void ModelChanged(const SessionId& session, const Model& model);
  static std::string ToolName(const huxerui::agentkit::ToolRef& tool);
  huxerui::agentkit::ModelRegistration WithRules(huxerui::agentkit::ModelRegistration model);
  huxerui::Task<void> Preview(SessionId session, Model model, std::string targets);
  std::string PreviewText(const SessionId& session, const Model& model) const;
  static bool PathsOverlap(const std::string& first, const std::string& second);
  bool Compatible(const ProjectNode& project, const Directory& directory) const;
  void RevokeModel(const huxerui::agentkit::ModelId& id);
  huxerui::agentkit::WorkspaceResolver Resolver();
  huxerui::agentkit::AccessPolicy Policy();
  huxerui::agentkit::ToolResourceResolver Resources();
  void BindRuntime(std::weak_ptr<huxerui::agentkit::AgentRuntime> runtime) { runtime_ = std::move(runtime); }
  huxerui::agentkit::ArtifactStore Artifacts(huxerui::agentkit::ArtifactStore fallback);
  huxerui::agentkit::ChangeAdapters Changes();
  huxerui::agentkit::Async<void> PrepareReview(SessionId session, huxerui::agentkit::ArtifactRef ref,
                                              std::optional<std::string> replacement);
  huxerui::Task<std::pair<int, int>> RevertEdits(SessionId session, Model model,
                                                 std::vector<huxerui::agentkit::ToolCallId> calls);
  huxerui::Task<std::optional<ShellLog>> CommandLog(SessionId session, std::string call) const;
  bool StopCommand(const SessionId& session, const std::string& call);
  std::vector<std::string> BackgroundCommands(const SessionId& session) const;
  huxerui::Task<void> ShutdownCommands();
#if ARIAMIST_DESKTOP
  using ComputerSource = std::function<std::shared_ptr<ComputerSession>()>;
  void SetComputerSource(ComputerSource source) { computer_ = std::move(source); }
#endif
  void SetBrowser(BrowserControl browser, std::function<bool(std::string_view)> enabled) {
    browser_ = std::move(browser);
    browser_enabled_ = std::move(enabled);
  }
  void SetProcessCapability(std::function<bool()> enabled) { process_ = std::move(enabled); }
  void SetShell(std::string shell) { shell_ = std::move(shell); }
  const std::string& ShellExecutable() const { return shell_; }
  huxerui::Task<std::vector<ShellOption>> AvailableShells() const;
  void SetJournal(FileJournal journal) { journal_ = std::move(journal); }
  huxerui::agentkit::AgentResult<void> Register(huxerui::agentkit::AgentRuntime& runtime,
                                              const huxerui::agentkit::ModelId& fallback,
                                              std::vector<huxerui::agentkit::ToolCatalogId> catalogs = {});
  std::vector<huxerui::agentkit::ToolId> Tools() const;
  void SetPreset(const huxerui::agentkit::AgentDefinition& preset) { presets_.emplace(preset.ref.id, preset); }
  static huxerui::agentkit::AgentId Assistant();
  static bool ValidPath(std::string_view path, bool include_hidden = false);

  static huxerui::agentkit::SkillSourceId SkillSourceId();
  // Package directory names are single path components. Reserve a separate ID namespace.
  static constexpr std::string_view PersonalPrefix = "personal/";
  void SetPersonalSkillRoot(Directory root) { personal_root_ = std::move(root); }
  const std::optional<Directory>& PersonalSkillRoot() const { return personal_root_; }
  void SetSkillFilter(std::function<bool(const WorkspaceId&, const std::string&)> enabled) {
    skill_enabled_ = std::move(enabled);
  }
  huxerui::Task<std::vector<SkillFiles>> InspectSkills(huxerui::agentkit::SkillSourceRequest request);
  huxerui::agentkit::Async<std::vector<huxerui::agentkit::SkillSummary>> ListAsync(
      huxerui::agentkit::SkillSourceRequest request) override;
  huxerui::agentkit::Async<huxerui::agentkit::SkillPackage> LoadAsync(
      huxerui::agentkit::SkillSourceRequest request, huxerui::agentkit::SkillRef skill) override;
  huxerui::agentkit::Async<huxerui::AsyncInputStream> OpenResourceAsync(
      huxerui::agentkit::SkillSourceRequest request, huxerui::agentkit::SkillRef skill, std::string path) override;

private:
  std::optional<Directory> personal_root_;
  std::function<bool(const WorkspaceId&, const std::string&)> skill_enabled_;
  huxerui::Task<std::vector<SkillFiles>> ReadSkills(huxerui::agentkit::SkillSourceRequest request, std::string id);
#if ARIAMIST_DESKTOP
  huxerui::agentkit::ToolDefinition WriteOffice();
  ComputerSource computer_;
  huxerui::agentkit::ToolDefinition ComputerTool();
  void AttachScreen(huxerui::agentkit::ModelTurnRequest& request);
#endif
  BrowserControl browser_;
  std::function<bool(std::string_view)> browser_enabled_;
  huxerui::agentkit::ToolDefinition BrowserTool();
  huxerui::agentkit::AccessDecision CheckControl(const huxerui::agentkit::PolicyRequest&) const;
  huxerui::agentkit::ToolDefinition ReadFile(bool search);
  huxerui::agentkit::ToolDefinition EditFile(bool revert, std::optional<std::string> replacement = {});
  huxerui::agentkit::ToolDefinition CreateFile();
  huxerui::agentkit::ToolDefinition Shell();
  struct ShellTask;
  std::map<std::string, std::shared_ptr<ShellTask>> commands_;
  bool closing_commands_ = false;
  ProjectTree projects_;
  using Run = huxerui::agentkit::RunId;
  using Targets = std::set<std::pair<std::string, std::string>>;
  using Versions = std::map<std::string, std::string>;
  struct RuleSet {
    std::string prompt, preview;
    Versions versions;
    bool valid = true;
  };
  struct Turn {
    SessionId session;
    Targets pending;
    Versions delivered;
    bool started = false;
    std::optional<std::string> input;
#if ARIAMIST_DESKTOP
    std::string control;
    int width = 0, height = 0;
    bool inspected = false;
    std::optional<huxerui::agentkit::ModelAttachment> screenshot;
#endif
  };
  std::map<Run, Turn> turns_;
  std::map<SessionId, std::pair<Model, std::string>> previews_;
  std::map<std::pair<Run, std::string>, Versions> plans_;
  Targets ParseTargets(const SessionId& session, const Model& model, const std::string& text) const;
  huxerui::Task<RuleSet> Rules(SessionId session, Model model, Targets targets);
  huxerui::Task<bool> CheckRules(SessionId session, Run run, Grant grant, std::string call, std::string path, bool execute, bool review);
  huxerui::Task<bool> Inject(huxerui::agentkit::ModelTurnRequest& request);
  bool Anchored(const SessionId& session, std::optional<WorkspaceId> anchor, const Model& model) const;
  std::optional<Grant> Resolve(const SessionId& session, const std::string& alias) const;
  struct ReviewIntent {
    huxerui::agentkit::CommandId command;
    huxerui::agentkit::ToolCallId original;
    std::string nonce;
    WorkspaceId workspace;
    std::string path;
    std::optional<std::string> replacement;
    huxerui::agentkit::RunId run;
    huxerui::agentkit::ToolCallId call;
  };
  std::weak_ptr<huxerui::agentkit::AgentRuntime> runtime_;
  std::map<SessionId, ReviewIntent> pending_;
  huxerui::agentkit::Async<void> VersionEdit(FileReceipt& edit);
  static void PublishEdit(huxerui::agentkit::ToolExecutionResult& result, const FileReceipt& edit);
  huxerui::agentkit::Async<FileReceipt> LoadEdit(huxerui::agentkit::ArtifactResolveRequest request);
  huxerui::agentkit::AccessDecision CheckReview(const huxerui::agentkit::PolicyRequest& request);
  huxerui::agentkit::Async<huxerui::agentkit::PreparedChange> ReviewPlan(
      huxerui::agentkit::ChangePrepareContext context, SessionId session,
      huxerui::agentkit::ToolCallId original, bool rework);
  bool Permitted(const SessionId& session, const huxerui::agentkit::RunId& run, const std::string& nonce) const;
  std::map<huxerui::agentkit::AgentId, huxerui::agentkit::AgentDefinition> presets_;
  huxerui::agentkit::ToolDefinition Command();
  std::function<bool()> process_;
  std::string shell_;
  FileJournal journal_;
  DirectoryBackend backend_;
  std::function<bool()> available_;
  std::map<WorkspaceId, Directory> directories_;
  std::set<Model> capable_;
  std::map<SessionId, Grant> grants_;
  std::map<SessionId, SessionApproval> approvals_;
  std::map<huxerui::agentkit::RunId, std::string> reading_;
};

} // namespace ariamist
