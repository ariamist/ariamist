#pragma once

#include <huxerui/agentkit/chat.h>
#include <huxerui/huxerui.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace huxerui::git {
class GitService;
}
namespace huxerui::speech {
class SpeechRecognizer;
}

namespace ariamist {

class Plugins;

struct GitInfo {
  std::string path;
  std::string branch;
  std::string head;
  std::size_t changed = 0;
  bool repo = false;
  bool detached = false;
  std::string error;
  std::vector<std::string> branches;
  bool operator==(const GitInfo&) const = default;
};

struct ReviewRoute {
  using Page = std::optional<huxerui::agentkit::AgentChatReviewRequest>;
  huxerui::State<Page> request{std::nullopt};
  huxerui::State<Page> page{std::nullopt};
  void Open(huxerui::agentkit::ArtifactRef ref) const {
    auto next = huxerui::agentkit::AgentChatReviewRequest{ref, ref.version};
    if (page.Get()) page = next;
    else request = next;
  }
};

struct Draft {
  ReviewRoute review;
  huxerui::State<std::vector<huxerui::agentkit::SkillRef>> skills{std::vector<huxerui::agentkit::SkillRef>{}};
  huxerui::State<huxerui::TextEditingValue> text{huxerui::TextEditingValue{}};
  huxerui::State<huxerui::agentkit::AgentChatDraftSources> sources{huxerui::agentkit::AgentChatDraftSources{}};
};

struct ProjectDraft {
  huxerui::TextEditingValue name;
  std::vector<std::string> folders;
  bool use_folder_name = true;
  bool operator==(const ProjectDraft&) const = default;

  void EditName(const huxerui::TextEditingValue& value) {
    if (value.text != name.text) use_folder_name = value.text.find_first_not_of(" ") == std::string::npos;
    name = value;
  }

  void SelectFolder(const huxerui::File& folder) {
    auto path = folder.Path();
    if (std::ranges::find(folders, path) != folders.end()) return;
    folders.push_back(std::move(path));
    if (use_folder_name && folders.size() == 1) name = huxerui::TextEditingValue::FromText(folder.Name());
  }

  void RemoveFolder(const std::string& path) {
    auto item = std::ranges::find(folders, path);
    if (item == folders.end()) return;
    const bool primary = item == folders.begin();
    folders.erase(item);
    if (use_folder_name && primary)
      name = huxerui::TextEditingValue::FromText(folders.empty() ? "" : huxerui::File(folders.front()).Name());
  }

  void PlaceFolder(const std::string& path, const std::string& relative, bool after) {
    if (path == relative) return;
    const auto source = std::ranges::find(folders, path);
    const auto target = std::ranges::find(folders, relative);
    if (source == folders.end() || target == folders.end()) return;
    const auto position = after ? target + 1 : target;
    if (source == position || source + 1 == position) return;
    if (source < position) std::rotate(source, source + 1, position);
    else std::rotate(position, source, source + 1);
    if (use_folder_name && (source == folders.begin() || position == folders.begin()))
      name = huxerui::TextEditingValue::FromText(huxerui::File(folders.front()).Name());
  }
};

struct CommandError {
  std::string draft;
  huxerui::StringVariant message = huxerui::StringVariant("");
};

enum class RightTabKind { SideChat, Context, Terminal, Browser, Files, Changes };

struct RightTab {
  std::uint64_t id = 0;
  RightTabKind kind = RightTabKind::SideChat;
  std::string target;
  std::string session;
  std::string root;
  bool operator==(const RightTab&) const = default;
};

// The saved visibility is the destination. Keep each outgoing pane mounted
// until the live divider has reached the edge, including on a quick reversal.
struct SidebarMotion {
  huxerui::State<bool> running{false};
  huxerui::State<float> progress{1.0F};

  void Start(bool show) {
    if (!running) progress = show ? 0.0F : 1.0F;
    running = progress.Get() != (show ? 1.0F : 0.0F);
  }
};

struct ToolPane {
  std::string session;
  huxerui::State<bool> shown{false};
  huxerui::State<float> width{320.0F};
  huxerui::State<std::vector<RightTab>> tabs{std::vector<RightTab>{
      {1, RightTabKind::SideChat}, {2, RightTabKind::Context}}};
  huxerui::State<std::uint64_t> active{1};
  std::string saved_layout;
  SidebarMotion motion;
};

enum class SidebarSort { Tree, Recent, Title };
enum SettingsSection {
  kGeneral = 0, kModels = 1, kInstructions = 2, kMcp = 3, kAbout = 4, kPlugins = 5, kTerminal = 6, kShortcuts = 7, kSchedules = 8, kUsage = 9, kCloud = 10, kSkills = 11,
  kConnections = 12, kBrowser = 13, kComputer = 14
};

huxerui::View ShortcutSettings();
std::string EffortShortcut(const std::string& saved);
bool CycleEffort(class AgentAppState& state);

enum class CompactPane { Chat, Sessions, Tools };
std::vector<huxerui::MenuEntry> WorkspaceCommands(huxerui::DialogHandle dialogs, bool compact,
                                                std::function<void(CompactPane)> toggle);

inline bool UseCompactWorkspace() {
  const auto size = huxerui::UseViewportClass();
#if !ARIAMIST_DESKTOP && !defined(__EMSCRIPTEN__)
  // A phone in landscape can be wider than the compact breakpoint.
  return size != huxerui::ViewportClass::Expanded;
#else
  return size == huxerui::ViewportClass::Compact;
#endif
}

struct NavEntry {
  bool settings = false;
  std::string session;
  int settings_section = 0;
  bool cloud = false;
  bool operator==(const NavEntry&) const = default;
};

struct EmbeddedPage;
struct BrowserControl;
BrowserControl EmbeddedBrowser();
struct DeviceShare;
struct CloudWorkspace;
struct Workspace {
  std::shared_ptr<CloudWorkspace> cloud;
  huxerui::State<std::shared_ptr<DeviceShare>> sharing{std::shared_ptr<DeviceShare>{}};
  huxerui::State<bool> show_cloud{false};
  void ReturnToChat() {
    show_settings = false;
    show_cloud = false;
    compact_pane = CompactPane::Chat;
  }
  // The mounted provider editor can defer navigation until its draft is persisted.
  using ProviderExit = std::function<void(std::function<void()>)>;
  std::weak_ptr<ProviderExit> provider_exit;
  void LeaveProvider(std::function<void()> next = {}) {
    if (auto leave = provider_exit.lock()) (*leave)(std::move(next));
    else if (next) next();
  }

  huxerui::State<CompactPane> compact_pane{CompactPane::Chat};
  huxerui::State<bool> show_settings{false};
  std::map<std::string, std::shared_ptr<ToolPane>> tool_panes;
  std::shared_ptr<ToolPane> Pane(const AgentAppState& state);
  huxerui::State<int> settings_section{0};
  huxerui::State<std::string> selected_provider{std::string{}};
  huxerui::State<bool> projects_section_collapsed{false};
  huxerui::State<bool> sidebar_archive{false};
  huxerui::State<SidebarSort> sidebar_sort{SidebarSort::Tree};
  bool left_restored = false;
  huxerui::State<float> left_sidebar_width{248.0F};
  SidebarMotion left_motion;
  huxerui::State<std::vector<NavEntry>> nav_history{std::vector<NavEntry>{}};
  huxerui::State<std::size_t> nav_index{0};
  bool nav_stepping = false;
  std::uint64_t next_right_tab_id = 3;
  std::weak_ptr<EmbeddedPage> browser_page;
  std::string browser_scope;
  bool compact_browser = false;
  std::map<std::string, Draft> drafts;
  std::shared_ptr<Plugins> plugins;
  std::shared_ptr<huxerui::git::GitService> git;
  std::shared_ptr<huxerui::speech::SpeechRecognizer> speech;
  huxerui::State<GitInfo> git_info{GitInfo{}};
  huxerui::State<int> git_revision{0};
  huxerui::State<CommandError> command_error{CommandError{}};
  std::optional<huxerui::ViewHandle> composer_focus;
};

void ConfigureSideImages(huxerui::agentkit::AgentChatComposerOptions& composer,
                         huxerui::agentkit::SessionId session, huxerui::agentkit::AgentId assistant);

inline auto InstallSelection(huxerui::ApplicationContext& context) {
  namespace kit = huxerui::agentkit;
  auto selection = std::make_shared<kit::AgentChatSelection>();
  context.Provide(selection);
  return [selection](std::shared_ptr<kit::AgentRuntime> runtime, kit::AgentId assistant, kit::UserRunOptions start) {
    selection->runtime = std::move(runtime);
    selection->assistant = std::move(assistant);
    selection->side_start = std::move(start);
    selection->configure_side = ConfigureSideImages;
  };
}

huxerui::View Sidebar();
huxerui::View SearchDialog(huxerui::DialogContext dialog);
huxerui::View RightSidebar();
huxerui::View RightSidebarHeader();
huxerui::View RightSidebarBody();
huxerui::View TerminalPanel(std::string initial);
huxerui::View ConnectionSettings();
huxerui::View DeviceConnections();
#if ARIAMIST_DESKTOP
huxerui::View ComputerSettings();
huxerui::View ComputerBanner();
#endif
huxerui::View DeviceShareBanner();
huxerui::View BackgroundCommandsPanel();
std::optional<huxerui::View> ChatContentBlock(const huxerui::agentkit::Message& message,
    const huxerui::agentkit::ContentBlock& block, std::shared_ptr<huxerui::agentkit::Conversation> chat);
huxerui::View BrowserPanel(std::uint64_t id, std::string initial);
huxerui::View FilesPanel(std::string initial = {});
void EnableQueueReordering(huxerui::agentkit::AgentChatRunControls& controls,
                           std::shared_ptr<huxerui::agentkit::Conversation> conversation);
huxerui::View ChatMedia(huxerui::View body);
std::optional<huxerui::View> ChatImageBlock(const huxerui::agentkit::Message& message,
    const huxerui::agentkit::ContentBlock& block, std::shared_ptr<huxerui::agentkit::Conversation> chat);
#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
huxerui::View ChangesPanel(std::string root, std::size_t completed_runs);
#endif
huxerui::View ChatContextBar();
huxerui::View ComposerHeader();
huxerui::View PredictiveEditor(huxerui::View editor, huxerui::TextStyle style, float gutter, bool focused);
bool SubmitComposerCommand(std::shared_ptr<class AgentAppState> state,
                           std::shared_ptr<Workspace> workspace,
                           const std::string& session,
                           const huxerui::TextEditingValue& value);
huxerui::View PermissionButton();
huxerui::View MessageHoverActions(huxerui::agentkit::Message message,
                                  std::shared_ptr<huxerui::agentkit::Conversation> conversation);
huxerui::View VoiceButton();
huxerui::View PluginsSection();
void InstallGit(huxerui::ApplicationContext& context);
void InstallSpeech(huxerui::ApplicationContext& context);
huxerui::View ComposerAddMenu();
std::vector<huxerui::MenuEntry> ProjectMenuItems(std::shared_ptr<AgentAppState> host,
                                                  std::shared_ptr<Workspace> workspace, std::string id,
                                                  huxerui::DialogHandle dialogs, huxerui::TaskScope tasks,
                                                  std::shared_ptr<huxerui::FilePicker> picker);
huxerui::View ProjectFolders();
huxerui::View FolderDropTarget(huxerui::View content, std::string path, std::function<huxerui::View()> preview,
                               huxerui::State<ProjectDraft> draft);
huxerui::View RuleEditor(huxerui::DialogContext dialog, std::string id);
huxerui::View RulePreviewDialog(huxerui::DialogContext dialog);
huxerui::View VersionListDialog(huxerui::DialogContext dialog,
                                std::shared_ptr<huxerui::agentkit::Conversation> chat,
                                ReviewRoute route);
huxerui::View CollaborationDialog(huxerui::DialogContext dialog);
huxerui::View AgentActivityDialog(huxerui::DialogContext dialog,
                                  std::shared_ptr<huxerui::agentkit::Conversation> chat);
void LaunchPickImages(std::shared_ptr<class AgentAppState> host,
                      std::shared_ptr<Workspace> workspace,
                      std::shared_ptr<huxerui::FilePicker> picker,
                      huxerui::TaskScope tasks,
                      huxerui::State<bool> failed);
void LaunchPickFolder(std::shared_ptr<class AgentAppState> host,
                      std::shared_ptr<Workspace> workspace,
                      std::shared_ptr<huxerui::FilePicker> picker,
                      huxerui::TaskScope tasks,
                      huxerui::DialogHandle dialogs,
                      std::optional<std::string> project = std::nullopt);
void ShowTrustFolderDialog(huxerui::DialogHandle dialogs,
                           std::string path,
                           std::function<void(bool trusted)> on_decide);
std::string SkillLabel(const huxerui::agentkit::SkillRef& ref, bool version = true);
void LaunchSkillsMenu(std::shared_ptr<class AgentAppState> host,
                      std::shared_ptr<Workspace> workspace,
                      huxerui::TaskScope tasks,
                      huxerui::PopupHandle popup,
                      huxerui::ViewHandle anchor);
void ShowNewNodeDialog(huxerui::DialogHandle dialogs,
                       std::shared_ptr<class AgentAppState> host,
                       std::string parent, bool group);
void MoveChat(huxerui::DialogHandle dialogs, std::shared_ptr<class AgentAppState> state,
              std::string chat, std::string project, std::string relative = {}, bool after = false);
std::vector<huxerui::MenuEntry> ChatDestinations(huxerui::DialogHandle dialogs,
    std::shared_ptr<class AgentAppState> state, std::string chat);
huxerui::View FolderBar();
huxerui::StringResource ToolModelHint(const AgentAppState& state);
huxerui::View FolderReadButton();
huxerui::View SkillSettings();
huxerui::View EditHistory();
huxerui::View ReviewableChat(std::shared_ptr<huxerui::agentkit::Conversation> chat,
                             huxerui::agentkit::AgentChatOptions options, ReviewRoute route);
std::optional<huxerui::View> ToolFeedback();
#if ARIAMIST_DESKTOP
huxerui::View UpdateSettings();
#endif
huxerui::View SettingsPanel(std::vector<huxerui::View> fields, huxerui::View actions);
huxerui::View AgentActivity();
huxerui::View Collaboration();
std::optional<huxerui::View> AskUserCard(const huxerui::agentkit::InteractionSnapshot& item,
                                        std::shared_ptr<huxerui::agentkit::Conversation> chat);
std::optional<huxerui::View> ReviewReply(const huxerui::agentkit::InteractionSnapshot& item,
                                         std::shared_ptr<huxerui::agentkit::Conversation> chat);
huxerui::View PresetsDialog(huxerui::DialogContext dialog);
huxerui::View McpDialog(huxerui::DialogContext dialog);
huxerui::View ScheduleSettings();
huxerui::View UsageSettings();
huxerui::View CloudPage();
huxerui::View CloudSettings();
void BindPanes();
huxerui::View SettingsNav();
huxerui::View SettingsPage();
huxerui::View CredentialPrompt(bool rejected = false);
huxerui::StringResource HostError(const huxerui::agentkit::AgentError& error);
std::optional<huxerui::View> RunFeedback();
class AgentAppState;
huxerui::agentkit::AgentChatAttachmentImport ImageImporter(std::shared_ptr<AgentAppState> host,
    huxerui::State<huxerui::agentkit::AgentChatDraftSources> sources);
huxerui::View ImagePicker();
huxerui::View ModelPicker(huxerui::ViewHandle anchor);

} // namespace ariamist
