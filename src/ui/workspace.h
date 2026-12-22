#pragma once

#include <huxerui/agentkit/chat.h>
#include <huxerui/huxerui.h>

#include <map>

namespace ariamist {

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

struct Workspace {
  huxerui::State<bool> compact_list{false};
  std::map<std::string, Draft> drafts;
};

void ConfigureSideImages(huxerui::agentkit::AgentChatComposerOptions& composer,
                         huxerui::agentkit::SessionId session, huxerui::agentkit::AgentId assistant);

inline auto InstallSelection(huxerui::ApplicationContext& context) {
  namespace kit = huxerui::agentkit;
  auto selection = std::make_shared<kit::AgentChatSelection>();
  context.Provide(selection);
  return [selection](std::shared_ptr<kit::AgentRuntime> runtime, kit::AgentId assistant) {
    selection->runtime = std::move(runtime);
    selection->assistant = std::move(assistant);
    selection->configure_side = ConfigureSideImages;
  };
}

huxerui::View Sidebar();
huxerui::View ProjectActions(std::string id);
huxerui::View ProjectFolders();
huxerui::View RuleEditor(huxerui::DialogContext dialog, std::string id);
void MoveChat(huxerui::DialogHandle dialogs, std::shared_ptr<class AgentAppState> state,
              std::string chat, std::string project);
std::vector<huxerui::MenuEntry> ChatDestinations(huxerui::DialogHandle dialogs,
    std::shared_ptr<class AgentAppState> state, std::string chat);
huxerui::View FolderBar();
huxerui::View EditHistory();
huxerui::View ReviewableChat(std::shared_ptr<huxerui::agentkit::Conversation> chat,
                             huxerui::agentkit::AgentChatOptions options, ReviewRoute route);
huxerui::View ToolFeedback();
#if ARIAMIST_DESKTOP
huxerui::View UpdateSettings();
#endif
huxerui::View SettingsPanel(std::vector<huxerui::View> fields, huxerui::View actions);
huxerui::View AgentActivity();
huxerui::View Collaboration();
std::optional<huxerui::View> ReviewReply(const huxerui::agentkit::InteractionSnapshot& item,
                                         std::shared_ptr<huxerui::agentkit::Conversation> chat);
huxerui::View PresetsDialog(huxerui::DialogContext dialog);
huxerui::View McpDialog(huxerui::DialogContext dialog);
huxerui::View SettingsDialog(huxerui::DialogContext dialog);
huxerui::View CredentialPrompt(bool rejected = false);
huxerui::StringResource HostError(const huxerui::agentkit::AgentError& error);
huxerui::View RunFeedback();
class AgentAppState;
huxerui::agentkit::AgentChatAttachmentImport ImageImporter(std::shared_ptr<AgentAppState> host,
    huxerui::State<huxerui::agentkit::AgentChatDraftSources> sources);
huxerui::View ImagePicker();
huxerui::View SkillPicker();
huxerui::View ModelPicker(std::optional<huxerui::agentkit::RunStartBinding> running);

} // namespace ariamist
