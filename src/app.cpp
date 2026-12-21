#include <app_resources.h>
#include "ui/shell.h"
#include "ui/workspace.h"

#include <huxerui/agentkit.h>
#include <huxerui/huxerui.h>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
import ariamist.config;
import ariamist.storage;
#else
#include "agent/runtime.h"
#include "storage/profile.h"
#endif

using namespace huxerui;
namespace kit = huxerui::agentkit;

namespace {

[[huxerui::composable]]
View AgentWorkspace() {
  using ariamist::Phase;
  const auto state = UseService<ariamist::AgentAppState>();
  Lifecycle([state] { state->Start(); });

  const auto workspace = UseService<ariamist::Workspace>();
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const Phase phase = state->phase;
  View body = Text(app::strings::starting).With(Padding(24.0F));
  if (phase == Phase::Closing || phase == Phase::Closed) {
    body = Text(app::strings::closing).With(Padding(24.0F));
  } else if (phase == Phase::Failed) {
    body = Column {
      Text(app::strings::start_failed, TextRole::Title),
      Text(ariamist::HostError(state->error->value())).Key("startup-issue"),
      Button(app::strings::retry).OnClick([state] { state->Start(); }),
    }.With(Padding(24.0F), Spacing(8.0F));
  } else if (auto conversation = state->conversation.Get()) {
    const auto id = state->active->value;
    auto& draft = workspace->drafts[id];
    kit::AgentChatOptions options{.composer = {.draft = draft.text, .sources = draft.sources, .skills = draft.skills}};
    if (state->Collaborative()) options.renderers.form = ariamist::ReviewReply;
    options.labels.agent = [state](const kit::AgentRef& ref) { return state->AgentLabel(ref); };
    if (auto images = state->Images()) {
      options.renderers.artifact_summary = [images, session = state->active.Get()](
          const kit::ArtifactPreview& preview, std::shared_ptr<kit::Conversation>) -> std::optional<View> {
        auto image = images->Preview(session, preview.artifact);
        if (!image) return std::nullopt;
        return Column {
          Image(*image).Fit(ImageFit::Contain).With(Frame{.height = 160.0F}),
          Text(preview.summary, TextRole::Label),
        }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch));
      };
    }
    if (state->CanUseImages())
      options.composer.attachment_import = ariamist::ImageImporter(state, draft.sources);
    if (state->side_chat_needs_restart) {
      options.selection = kit::AgentChatTextSelection::Binding{std::shared_ptr<const kit::AgentChatTextSelection>{}};
    }
    const auto echo = UseString(app::strings::local_echo);
    if (!state->Models().empty()) {
      options.composer.run_controls = kit::AgentChatRunControls{
          .next = state->next,
          .render = [state](const kit::SessionSummary& summary, std::optional<kit::RunStartBinding> running) -> View {
            if (state->UsingPreset() && summary.workspace && summary.pending_interactions) {
              auto folder = state->Folder();
              if (!folder || !folder->granted)
                return Column {
                  Text(app::strings::agent_expired, TextRole::Label),
                  ariamist::ModelPicker(running),
                }.With(Spacing(6.0F));
            }
            if (summary.run_state == kit::RunState::Failed) {
              return Column {
                ariamist::RunFeedback(),
                summary.workspace && !state->UsingPreset() ? ariamist::SkillPicker() : View{},
                ariamist::ModelPicker(running),
              }.With(Spacing(6.0F));
            }
            if (summary.workspace && !summary.active_run) {
              return Column {
                ariamist::ToolFeedback(),
                state->UsingPreset() ? View{} : ariamist::SkillPicker(),
                ariamist::ModelPicker(running),
              }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch));
            }
            return ariamist::ModelPicker(running);
          },
          .describe = [state, echo](const kit::RunStartBinding& binding) {
            return binding.model.id.value == "ariamist.echo" ? echo : state->Describe(binding.model);
          },
      };
    }
    auto folder = state->Folder();
    const bool blocked_skill = !draft.skills->empty() && (!folder || !folder->granted);
    const bool blocked_image = !draft.sources->attachments.empty() && !state->CanUseImages();
    if (state->MissingSelection() || state->MissingKey()) {
      body = Column {
        kit::AgentChatMessages(std::move(conversation)).With(Grow()),
        state->MissingSelection() ? View(Text(app::strings::unavailable)) : ariamist::CredentialPrompt(),
        ariamist::ModelPicker({}),
      }.With(Padding(16.0F), Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else if (blocked_skill || blocked_image) {
      // Keep the intact draft and selection until access returns or the user removes the skill.
      body = Column {
        kit::AgentChatMessages(std::move(conversation)).With(Grow()),
        Text(blocked_skill ? app::strings::skill_permission : app::strings::image_permission),
        !draft.sources->attachments.empty() ? kit::AgentChatAttachmentChips(draft.sources) : View{},
        TextField(draft.text).LineLimits(TextFieldLineLimits::MultiLine(1, 3))
            .OnChanged([text = draft.text](const TextEditingValue& value) { text = value; }),
        blocked_skill ? Chip(app::strings::skill_remove).OnClick([skills = draft.skills] {
          skills = std::vector<kit::SkillRef>{};
        }).Key("remove-blocked-skill") : View{},
        ariamist::ModelPicker({}),
      }.With(Padding(16.0F), Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else {
      if (folder && folder->granted) {
        body = ariamist::ReviewableChat(std::move(conversation), std::move(options), draft.review).Key(id);
      } else {
        body = kit::AgentChat(std::move(conversation), std::move(options)).Key(id);
      }
    }
  }

  if (phase == Phase::Ready && (compact ? workspace->compact_list.Get() : state->Preference("sidebar") != "hidden")) {
    if (compact) body = ariamist::Sidebar();
    else body = Row {
      ariamist::Sidebar().With(Frame{.width = 252.0F}),
      Divider(Axis::Vertical),
      std::move(body).With(Grow()),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  }
  return Column {
    ariamist::WorkspaceTitleBar(),
    Divider(),
    phase == Phase::Ready && state->error->has_value() ?
        Text(ariamist::HostError(state->error->value())).With(Padding(8.0F)).Key("host-issue") : View{},
    phase == Phase::Ready && state->folder_unavailable ?
        Text(app::strings::folder_missing, TextRole::Label).With(Padding(8.0F)) : View{},
    phase == Phase::Ready && !(compact && workspace->compact_list.Get()) ? ariamist::FolderBar() : View{},
    phase == Phase::Ready && state->side_chat_needs_restart ?
        Text(app::strings::restart_selection, TextRole::Label).With(Padding(8.0F)) : View{},
    ProvideEnvironment(
        kit::AgentChatLayoutStyle{
            .content_width = 760.0F,
            .chat_bubbles = true,
            .show_run_activity = true,
        },
        std::move(body).With(Grow(1.0F))
    ),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background{UseTheme().colors.surface});
}

[[huxerui::composable]]
View ThemedWorkspace() {
  const auto system = UseSystemThemeBrightness();
  const auto state = UseService<ariamist::AgentAppState>();
  const auto appearance = state->Preference("appearance");
  const auto language = state->Preference("language");
  const auto system_locale = UseEnvironment<Locale>();
  const auto locale = language == "zh" || language == "en" ? Locale::FromLanguageTag(language) : system_locale;
  const bool dark = appearance == "dark" || (appearance != "light" && system == ThemeBrightness::Dark);
  return HuxerTheme {
    dark ? HuxerDarkThemeSpec() : HuxerLightThemeSpec(),
    ProvideEnvironment(locale, Scope([] { return AgentWorkspace(); })),
  };
}

} // namespace

View App() { return ThemedWorkspace(); }

void InstallAgent(ApplicationContext& context) {
  ariamist::HostOptions options;
#if ARIAMIST_WEB_STORAGE
  options.bind_selection = ariamist::InstallSelection(context);
  options.model = [] { return kit::AgentResult<kit::ModelRegistration>::Success(ariamist::EchoModel()); };
  options.available = [](ariamist::HostCapability capability) {
    return capability == ariamist::HostCapability::Storage;
  };
  options.database = UseApplication().Directories().data_directory.Child("ariamist.cbor");
#elif ARIAMIST_HAS_SQLITE
  options.bind_selection = ariamist::InstallSelection(context);
  options.credentials = ariamist::SystemCredentials();
  options.available = [vault = static_cast<bool>(options.credentials.read)](ariamist::HostCapability capability) {
#if ARIAMIST_DESKTOP
    if (capability == ariamist::HostCapability::Workspace || capability == ariamist::HostCapability::Process) return true;
#endif
#if ARIAMIST_LINUX_WORKSPACE
    if (capability == ariamist::HostCapability::McpStdio) return true;
#endif
    return capability == ariamist::HostCapability::Storage || (vault && capability == ariamist::HostCapability::Credentials);
  };
  options.database = UseApplication().Directories().data_directory.Child("ariamist.sqlite3");
#endif
  context.Provide(std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options)));
}
