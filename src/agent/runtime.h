#pragma once

#include "agent/models.h"
#include "projects/tree.h"
#include "agent/presets.h"
#include "config/providers.h"
#include "config/discovery.h"
#include "workspace/access.h"

#include <huxerui/agentkit/runtime.h>
#include <huxerui/state.h>
#include <huxerui/file.h>

#include <set>

namespace ariamist {

struct Profile;
class WorkspaceAccess;
class McpDirectory;
class Attachments;
class Exchange;
struct McpGrant;
struct McpScope;
struct McpServer;
enum class McpAction;

struct EditReview {
  huxerui::agentkit::ArtifactRecord record;
  huxerui::agentkit::InteractionId approval;
  huxerui::agentkit::PlanId plan;
  std::optional<huxerui::agentkit::ToolCallId> reverts;
  std::string before;
  std::string after;
  std::string removed;
  std::string inserted;
  bool latest = false;
};

struct FolderStatus {
  huxerui::agentkit::SessionId session;
  huxerui::agentkit::WorkspaceId id;
  huxerui::agentkit::ModelProviderRef model;
  std::string path;
  bool supported = false;
  bool granted = false;
  bool other_grant = false;
  std::string endpoint;
};

struct FileEntry {
  std::string name;
  bool directory = false;
  bool operator==(const FileEntry&) const = default;
};

struct FolderAccess {
  std::string id;
  std::string path;
  bool granted = false;
  bool operator==(const FolderAccess&) const = default;
};

struct ProjectFolder {
  std::string path;
  bool trusted = false;
  bool operator==(const ProjectFolder&) const = default;
};

/// Only installed adapters may advertise a capability.
enum class HostCapability { Storage, Credentials, Workspace, Process, McpStdio };

struct UsageTotals {
  std::uint64_t runs = 0;
  huxerui::agentkit::Usage tokens{};
};

struct UsageReport {
  std::size_t sessions = 0;
  bool incomplete = false;
  UsageTotals total;
  std::int64_t today = 0;
  std::map<std::int64_t, UsageTotals> days;
  std::map<huxerui::agentkit::ModelProviderRef, UsageTotals> models;
};

struct ScheduledPrompt {
  std::string id;
  std::string session;
  std::string prompt;
  std::int64_t due = 0; // UTC epoch seconds
  std::uint32_t interval_minutes = 0;
  bool enabled = true;
  std::string status;
  std::int64_t last_attempt = 0;
};

struct ProviderAccount {
  ProviderInfo info;
  std::vector<ModelVersion> models;
};

struct HostOptions {
  std::function<huxerui::agentkit::AgentResult<huxerui::agentkit::ModelRegistration>()> model = EnvironmentModel;
  std::function<bool(HostCapability)> available = [](HostCapability) { return false; };

  std::optional<huxerui::File> database;
  Credentials credentials;
  BrowserControl browser;
  std::function<void(std::shared_ptr<huxerui::agentkit::AgentRuntime>, huxerui::agentkit::AgentId,
                     huxerui::agentkit::UserRunOptions)> bind_selection;

  /// Check the same capability at request time as at presentation time.
  huxerui::agentkit::AgentResult<void> Require(HostCapability capability) const;
};

enum class ModelNotice { None, Testing, Cancelled, Connected, Failed, Saved, MemoryOnly };

enum class Phase { Idle, Starting, Failed, Ready, Closing, Closed };

/// One service per application. All methods and observations belong to the app thread.
class AgentAppState final : public std::enable_shared_from_this<AgentAppState> {
public:
  AgentAppState(huxerui::TaskScope tasks, HostOptions options);

  /// Coalesce pending starts. A failed start can be retried.
  void Start();
  void NewChat();
  void CompactContext();
  std::vector<ScheduledPrompt> Schedules() const;
  void SaveSchedule(ScheduledPrompt item);
  void RemoveSchedule(const std::string& id);
  void StartGoal(std::string objective);
  huxerui::agentkit::Async<std::shared_ptr<huxerui::agentkit::Conversation>> CreateSideChatAsync(std::string approval_title);
  huxerui::Task<bool> CanRestartAsync() const;
  std::vector<Preset> Presets() const;
  std::string AgentLabel(const huxerui::agentkit::AgentRef& ref) const;
  bool CanStartPreset(const Preset& p) const;
  bool UsingPreset() const { return current_preset_.has_value(); }
  void StartPreset(huxerui::agentkit::AgentId id, bool in_folder);
  void SavePreset(Preset preset);
  bool CanOpenFolder() const;
  huxerui::agentkit::Async<std::vector<huxerui::agentkit::SkillSummary>> ListSkills();
  std::optional<huxerui::File> PersonalSkillDirectory() const;
  bool CanUsePersonalSkills() const;
  huxerui::Task<std::vector<SkillFiles>> InspectSkills(bool personal = false);
  bool SkillEnabled(const huxerui::agentkit::WorkspaceId& folder, const std::string& name) const;
  void SetSkillEnabled(const std::optional<FolderStatus>& expected, const std::string& name, bool enabled);
  bool CanUseImages() const;
#if ARIAMIST_DESKTOP
  bool CanControlComputer() const;
  void StartComputer(std::shared_ptr<ComputerDevice> device, bool screen, std::function<bool()> foreground);
  void StopComputer();
  std::shared_ptr<ComputerSession> CurrentComputer() const;
  huxerui::State<std::shared_ptr<ComputerSession>> computer{std::shared_ptr<ComputerSession>{}};
  huxerui::State<bool> computer_failed{false};
#endif
  std::shared_ptr<Attachments> Images() const { return images_; }
  bool CanLaunchMcp() const;
  bool CanGrantMcp() const;
  std::vector<McpServer> McpServers() const;
  void AddMcp(McpGrant grant);
  void UpdateMcp(std::string id, McpAction action);
  huxerui::State<std::optional<huxerui::agentkit::ErrorCode>> mcp_error{std::nullopt};
  void OpenFolder(std::string path, std::string project = {}, std::string relocate = {},
                  std::optional<bool> trust = std::nullopt,
                  std::optional<huxerui::agentkit::SessionId> attach_to = std::nullopt);
  void CreateProject(std::string parent, std::string name, std::vector<ProjectFolder> folders = {});
  void EditProject(std::string project, std::string name, std::vector<ProjectFolder> folders);
  std::string ProjectFolderPath(const ProjectRoot& root) const;
  void NewProjectChat(std::string project);
  const ProjectTree& Projects() const { (void)settings_revision.Get(); return projects_; }
  void SaveProjects(ProjectTree tree);
  void LoadDirectory();
  std::string RulePreview() const;
  void PreviewRules(std::string targets);
  huxerui::agentkit::Async<EditReview> ReadReview(huxerui::agentkit::ArtifactRef ref);
  huxerui::agentkit::Async<void> PrepareReview(huxerui::agentkit::ArtifactRef ref,
                                             std::optional<std::string> replacement);
  void ForkFrom(huxerui::agentkit::MessageRef ref, huxerui::agentkit::Sequence sequence);
  std::vector<huxerui::agentkit::ToolCallId> RevertibleEditsFrom(const huxerui::agentkit::Message& message) const;
  void RewindTo(huxerui::agentkit::Message message, bool revert_files,
                std::function<void(std::string)> restore_draft);
  huxerui::State<std::optional<int>> rewind_failed_count{std::nullopt};
  std::optional<FolderStatus> Folder() const;
  std::vector<FolderAccess> Folders() const;
  huxerui::agentkit::Async<std::vector<FileEntry>> ListFilesAsync(std::string path);
#if ARIAMIST_DESKTOP
  huxerui::Task<std::optional<FileSnapshot>> OpenOfficeAsync(FolderStatus folder, std::string path);
  huxerui::agentkit::Async<std::string> SaveOfficeAsync(FolderStatus folder, Replacement patch);
#endif
  huxerui::agentkit::Async<std::string> ReadFileAsync(std::string path);
  void SetFolderRead(FolderStatus expected, bool allow);
  void ForgetFolder(FolderStatus expected);
  bool FolderTrusted(const huxerui::agentkit::WorkspaceId& id) const;
  void AutoGrantFolder();
  SessionApproval ApprovalMode() const;
  void SetApprovalMode(SessionApproval mode);
  huxerui::State<bool> folder_unavailable{false};
  void Open(huxerui::agentkit::SessionId session);
  void LoadMore();
  void TestConnection(ModelVersion model, std::string key);
  void CancelTest();
  huxerui::State<bool> testing{false};
  huxerui::State<bool> side_chat_needs_restart{false};
  void SaveModel(ModelVersion model, std::string key);
  std::vector<ProviderAccount> Providers() const;
  void SaveProvider(ProviderAccount account, std::string key, std::set<std::string> initially_disabled = {});
  huxerui::agentkit::Async<std::string> ProviderKeyAsync(std::string credential, std::string base_url);
  void SetReasoningEffort(ModelVersion model, std::string effort);
  void SetModelEnabled(huxerui::agentkit::ModelId id, bool enabled);
  void DeleteProvider(const std::string& provider_id);
  void DeleteModel(huxerui::agentkit::ModelId id);
  bool Disabled(const huxerui::agentkit::ModelId& id) const;
  bool MissingSelection() const;
  std::optional<ModelVersion> MissingKey() const;
  std::optional<ModelVersion> RejectedKey() const;
  bool UseTemporaryKey(const huxerui::agentkit::ModelProviderRef& ref, std::string key);
  void SelectModel(huxerui::agentkit::ModelId id, std::optional<std::string> effort = {});
  std::optional<ModelVersion> SelectedModel() const;
  huxerui::Task<std::string> PredictDraft(std::string text, std::stop_token stop);
  std::function<void()> on_task_completed;
  huxerui::Task<UsageReport> ReadUsage() const;
  void SaveLayout(std::string key, std::string value);
  void SetPreference(std::string key, std::string value);
  std::string Preference(const std::string& key) const;
  huxerui::Task<std::optional<ShellLog>> CommandLog(huxerui::agentkit::SessionId session, std::string call) const;
  std::vector<std::string> BackgroundCommands() const;
  void StopCommand(const huxerui::agentkit::SessionId& session, const std::string& call);
  huxerui::Task<std::vector<ShellOption>> AvailableShells() const;
  std::vector<ModelVersion> Models(bool include_disabled = false) const;
  std::string Describe(const huxerui::agentkit::ModelProviderRef& ref, bool show_revision = true) const;
  huxerui::State<huxerui::agentkit::UserRunOptions> next{huxerui::agentkit::UserRunOptions{}};
  huxerui::State<ModelNotice> notice{ModelNotice::None};
  huxerui::agentkit::ModelCapabilities tested_capabilities{};
  huxerui::agentkit::ErrorCode test_error{};
  huxerui::State<int> settings_revision{0};
  void Update(const huxerui::agentkit::SessionSummary& session, huxerui::agentkit::SessionMetadataChange change);
  /// Consume native requests while draining outstanding work, then reissue close once.
  bool RequestClose(std::function<void()> finish);

  huxerui::State<Phase> phase{Phase::Idle};
  huxerui::State<std::optional<huxerui::agentkit::AgentError>> error{std::nullopt};
  huxerui::State<std::string> model_label{""};
  huxerui::State<std::shared_ptr<huxerui::agentkit::Conversation>> conversation{std::shared_ptr<huxerui::agentkit::Conversation>{}};
  huxerui::State<huxerui::agentkit::SessionId> active{huxerui::agentkit::SessionId{}};
  using Rows = std::vector<huxerui::agentkit::SessionSummary>;
  bool Collaborative() const;
  Rows Recipients() const;
  void Share(huxerui::agentkit::SessionId to, std::string text, huxerui::agentkit::Duration duration);
  void WithdrawRequest(huxerui::agentkit::CollaborationMessageId id);
  void DecideRequest(huxerui::agentkit::CollaborationMessageId id, bool accept);
  huxerui::agentkit::Async<huxerui::agentkit::CollaborationRecord> ReadRequest(huxerui::agentkit::CollaborationMessageId id);
  huxerui::State<Rows> sessions{Rows{}};
  huxerui::State<bool> has_more{false};
  huxerui::State<bool> busy{false};
  // An effort save still serializes model writes, but keeps the current composer interactive.
  huxerui::State<std::optional<std::string>> pending_effort{std::nullopt};
  bool ComposerBusy() const { return busy && !pending_effort->has_value(); }

private:
  ProjectTree projects_;
  void SaveProjectFolders(ProjectTree tree, std::string project, std::vector<ProjectFolder> folders, bool creating);
  huxerui::agentkit::Async<void> LoadProjects();
  huxerui::agentkit::Async<void> StoreProjects(ProjectTree tree, std::map<std::string, std::string> settings = {});
  using Chat = std::shared_ptr<huxerui::agentkit::Conversation>;

  huxerui::agentkit::AgentResult<void> RegisterPresets();
  bool CanUseModel(const Preset& p) const;
  std::map<huxerui::agentkit::AgentId, Preset> presets_;
  std::set<huxerui::agentkit::AgentId> registered_presets_;
  std::optional<huxerui::agentkit::AgentId> current_preset_;
  huxerui::agentkit::Async<void> StartAsync();
  huxerui::agentkit::Async<Chat> RestoreAsync();
  huxerui::agentkit::Async<Chat> CreateConversationAsync(
      std::optional<huxerui::agentkit::WorkspaceId> folder = {}, std::optional<huxerui::agentkit::AgentId> agent = {}, std::string project = {}, std::string source = {});
  huxerui::agentkit::Async<Chat> OpenAsync(huxerui::agentkit::SessionId session, std::string source = {});
  huxerui::agentkit::Async<void> ObserveDirectoryAsync();
  std::set<huxerui::agentkit::SessionId> running_sessions_;
  void RefreshDirectory();
  huxerui::Task<void> RefreshDirectoryAsync();
  huxerui::agentkit::AgentResult<huxerui::agentkit::ModelRegistration> Configured(const ModelVersion& model);
  void SaveBindings(std::vector<ModelVersion> models, std::string key, std::string options,
                    std::set<std::string> initially_disabled);
  huxerui::agentkit::Async<void> PublishAsync(std::vector<ModelVersion> models, std::string key, std::string options,
                    std::set<std::string> initially_disabled);
  void RemoveModels(std::set<std::string> ids);
  huxerui::agentkit::Async<void> CheckRemovalAsync(const std::set<std::string>& ids, std::string keep = {});
  void ForgetModels(const std::set<std::string>& ids, const std::string& keep = {});
  huxerui::agentkit::ModelId startup_model_;
  bool CurrentBinding(const huxerui::agentkit::ModelProviderRef& ref) const;
  huxerui::agentkit::Async<void> RememberModel(std::string session, std::string id, bool manual,
                                              std::optional<std::string> effort = {}, std::string source = {});
  void RefreshSelection();
  std::optional<huxerui::agentkit::ModelProviderRef> SessionModel(const std::string& session) const;
  huxerui::TaskHandle schedule_timer_;
  void ChangeSchedules(std::vector<ScheduledPrompt> items);
  void StartScheduleTimer();
  huxerui::Task<void> DeliverScheduled(std::vector<ScheduledPrompt> items);
  huxerui::Task<bool> PersistSchedules(const std::vector<ScheduledPrompt>& items);
  struct SideTarget {
    huxerui::agentkit::SessionId parent;
    huxerui::agentkit::ModelProviderRef model;
    std::weak_ptr<huxerui::agentkit::Conversation> side;
    std::string approval_title;
  };
  std::map<huxerui::agentkit::SessionId, SideTarget> side_targets_;
  std::set<huxerui::agentkit::ModelId> panel_models_;
  Chat MainTarget(const huxerui::agentkit::SessionId& side) const;
  huxerui::agentkit::ToolDefinition MainPromptTool();
  void BindSideChat(const huxerui::agentkit::ModelProviderRef& ref);
  void StoreSetting(std::string key, std::string value);
  void Switch(std::optional<huxerui::agentkit::SessionId> session);
  void FinishOperation();
  huxerui::Task<void> ReleaseAsync();
  huxerui::Task<void> CloseAsync();

  std::stop_source probe_;
  huxerui::TaskScope tasks_;
  HostOptions options_;
  std::shared_ptr<huxerui::agentkit::AgentRuntime> runtime_;
  std::shared_ptr<Profile> profile_;
  std::shared_ptr<WorkspaceAccess> folders_;
  std::shared_ptr<McpDirectory> mcp_;
  std::shared_ptr<Attachments> images_;
  std::shared_ptr<Exchange> exchange_;
  void ChangeRequest(huxerui::agentkit::Async<void> operation);
  bool McpCapable(const huxerui::agentkit::ModelProviderRef& model) const;
  void ChangeMcp(huxerui::agentkit::Async<void> operation);
  std::map<std::string, std::string> temporary_keys_;
  std::set<std::string> inaccessible_keys_;
  std::set<std::pair<huxerui::agentkit::SessionId, huxerui::agentkit::WorkspaceId>> manually_revoked_;
  std::set<huxerui::agentkit::ModelId> side_chat_models_;
  std::map<std::string, std::string> transient_preferences_;
  std::optional<huxerui::agentkit::Subscription> directory_;
  std::optional<huxerui::agentkit::SessionId> pending_open_;
  std::size_t directory_limit_ = 50;
  bool refreshing_ = false;
  bool writing_layout_ = false;
  std::map<std::string, std::string> pending_layout_;
  bool dirty_ = false;
  std::function<void()> finish_close_;
};

} // namespace ariamist
