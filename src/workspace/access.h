#pragma once

#include <huxerui/agentkit/runtime.h>

#include "receipt.h"
#include <set>

namespace ariamist {

struct Directory {
  std::string path;
  std::string identity;
  bool operator==(const Directory&) const = default;
};

struct FileSnapshot {
  std::string text;
  std::string version;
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

struct CommandPlan {
  std::string command;
  std::string path;
  std::string baseline;
  std::stop_token revoked;
};

/// Synchronous host operations. The registry invokes them on HuxerUI workers.
struct DirectoryBackend {
  std::function<std::optional<Directory>(std::string)> inspect;
  std::function<std::optional<std::string>(Directory, std::string, std::stop_token)> read;
  std::function<std::optional<std::string>(Directory, std::string, std::stop_token, std::stop_token)> search;
  std::function<std::optional<FileSnapshot>(Directory, std::string, std::stop_token)> snapshot;
  std::function<huxerui::agentkit::AgentResult<std::string>(Directory, Replacement, std::stop_token)> replace;
  std::function<bool(Directory, std::string)> absent;
  std::function<huxerui::agentkit::AgentResult<std::string>(Directory, CommandPlan, std::stop_token)> command;
  std::function<std::vector<SkillFiles>(Directory, std::string, std::stop_token, std::stop_token)> skills;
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
  huxerui::Task<bool> Allow(SessionId session, WorkspaceId id, Model model);
  bool HasGrant(const SessionId& session) const;
  void Revoke(const SessionId& session);
  void RevokeModel(const huxerui::agentkit::ModelId& id);
  huxerui::agentkit::WorkspaceResolver Resolver();
  huxerui::agentkit::AccessPolicy Policy();
  huxerui::agentkit::ToolResourceResolver Resources();
  void BindRuntime(std::weak_ptr<huxerui::agentkit::AgentRuntime> runtime) { runtime_ = std::move(runtime); }
  huxerui::agentkit::ArtifactStore Artifacts(huxerui::agentkit::ArtifactStore fallback);
  huxerui::agentkit::ChangeAdapters Changes();
  huxerui::agentkit::Async<void> PrepareReview(SessionId session, huxerui::agentkit::ArtifactRef ref,
                                              std::optional<std::string> replacement);
  void SetProcessCapability(std::function<bool()> enabled) { process_ = std::move(enabled); }
  void SetJournal(FileJournal journal) { journal_ = std::move(journal); }
  huxerui::agentkit::AgentResult<void> Register(huxerui::agentkit::AgentRuntime& runtime,
                                              const huxerui::agentkit::ModelId& fallback,
                                              std::vector<huxerui::agentkit::ToolCatalogId> catalogs = {});
  std::vector<huxerui::agentkit::ToolId> Tools() const;
  void SetPreset(const huxerui::agentkit::AgentDefinition& preset) { presets_.emplace(preset.ref.id, preset); }
  static huxerui::agentkit::AgentId Assistant();
  static bool ValidPath(std::string_view path);

  static huxerui::agentkit::SkillSourceId SkillSourceId();
  huxerui::agentkit::Async<std::vector<huxerui::agentkit::SkillSummary>> ListAsync(
      huxerui::agentkit::SkillSourceRequest request) override;
  huxerui::agentkit::Async<huxerui::agentkit::SkillPackage> LoadAsync(
      huxerui::agentkit::SkillSourceRequest request, huxerui::agentkit::SkillRef skill) override;
  huxerui::agentkit::Async<huxerui::AsyncInputStream> OpenResourceAsync(
      huxerui::agentkit::SkillSourceRequest request, huxerui::agentkit::SkillRef skill, std::string path) override;

private:
  huxerui::Task<std::vector<SkillFiles>> ReadSkills(huxerui::agentkit::SkillSourceRequest request, std::string id);
  huxerui::agentkit::ToolDefinition ReadFile(bool search);
  huxerui::agentkit::ToolDefinition EditFile(bool revert, std::optional<std::string> replacement = {});
  struct ReviewIntent {
    huxerui::agentkit::CommandId command;
    huxerui::agentkit::ToolCallId original;
    std::string nonce;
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
  FileJournal journal_;
  DirectoryBackend backend_;
  std::function<bool()> available_;
  std::map<WorkspaceId, Directory> directories_;
  std::set<Model> capable_;
  std::map<SessionId, Grant> grants_;
  std::map<huxerui::agentkit::RunId, std::string> reading_;
};

} // namespace ariamist
