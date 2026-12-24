#include <app_resources.h>
#include "ui/design.h"
#include "ui/shell.h"
#include "ui/workspace.h"

#include <huxerui/agentkit.h>
#include <huxerui/huxerui.h>
#include <ink/ink.h>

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
  const auto composer_focus = UseViewHandle();
  workspace->composer_focus = composer_focus;
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const Phase phase = state->phase;
  const auto& theme = UseTheme();
  View body = Column {
    Row {
      ProgressCircle().With(Frame{.width = 16.0F, .height = 16.0F}),
      Text(app::strings::starting, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(24.0F));
  if (phase == Phase::Closing || phase == Phase::Closed) {
    body = Column {
      Text(app::strings::closing, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
    }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(24.0F));
  } else if (phase == Phase::Failed) {
    body = Column {
      ariamist::SectionCard({
        ariamist::DialogHeader(app::strings::start_failed),
        ariamist::StatusBanner(ariamist::BannerTone::Error, ariamist::HostError(state->error->value()), "startup-issue"),
        Row {
          Spacer(),
          Button(app::strings::retry).OnClick([state] { state->Start(); }),
        },
      }, 16.0F, 12.0F).With(Frame{.width = 360.0F}),
    }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(24.0F));
  } else if (auto conversation = state->conversation.Get()) {
    const auto id = state->active->value;
    auto& draft = workspace->drafts[id];
    kit::AgentChatOptions options{.composer = {.draft = draft.text, .sources = draft.sources, .skills = draft.skills}};
    options.composer.focus = composer_focus;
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
    options.composer.header = [] { return ariamist::ComposerHeader(); };
    options.composer.submit = [state, workspace, id](const TextEditingValue& value) {
      return ariamist::SubmitComposerCommand(state, workspace, id, value);
    };
    options.composer.leading_actions = [] {
      return Row {
        ariamist::PermissionButton(),
        ariamist::VoiceButton(),
      }.With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Center));
    };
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
                ariamist::ModelPicker(running),
              }.With(Spacing(6.0F));
            }
            if (summary.workspace && !summary.active_run) {
              return Column {
                ariamist::ToolFeedback(),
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
        Divider(),
        Column {
          state->MissingSelection()
              ? ariamist::StatusBanner(ariamist::BannerTone::Warning, app::strings::unavailable)
              : ariamist::CredentialPrompt(),
          ariamist::ModelPicker({}),
        }.With(Padding(EdgeInsets::Symmetric(14.0F, 10.0F)), Spacing(8.0F),
               CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface_container_low)),
      }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else if (blocked_skill || blocked_image) {
      // Keep the intact draft and selection until access returns or the user removes the skill.
      body = Column {
        kit::AgentChatMessages(std::move(conversation)).With(Grow()),
        Divider(),
        Column {
          ariamist::StatusBanner(ariamist::BannerTone::Warning,
              blocked_skill ? app::strings::skill_permission : app::strings::image_permission),
          !draft.sources->attachments.empty() ? kit::AgentChatAttachmentChips(draft.sources) : View{},
          TextField(draft.text).Variant(TextFieldVariant::Outlined)
              .LineLimits(TextFieldLineLimits::MultiLine(1, 3))
              .OnChanged([text = draft.text](const TextEditingValue& value) { text = value; }),
          Row {
            blocked_skill ? ariamist::CompactPillButton(app::strings::skill_remove, [skills = draft.skills] {
              skills = std::vector<kit::SkillRef>{};
            }, app::images::ic_skill, false, true, "remove-blocked-skill") : View{},
            Spacer(),
            ariamist::ModelPicker({}),
          }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
        }.With(Padding(EdgeInsets::Symmetric(14.0F, 10.0F)), Spacing(8.0F),
               CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface_container_low)),
      }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else {
      if (folder && folder->granted) {
        body = ariamist::ReviewableChat(std::move(conversation), std::move(options), draft.review).Key(id);
      } else {
        body = kit::AgentChat(std::move(conversation), std::move(options)).Key(id);
      }
    }
  }

  const bool show_settings = phase == Phase::Ready && workspace->show_settings.Get();
  const bool show_right = phase == Phase::Ready && !show_settings && workspace->show_right_sidebar.Get();
  const bool show_sidebar = phase == Phase::Ready &&
      (compact ? workspace->compact_list.Get() : state->Preference("sidebar") != "hidden");
  std::vector<View> banners;
  if (!show_settings && phase == Phase::Ready && state->error->has_value()) {
    banners.push_back(ariamist::StatusBanner(
        ariamist::BannerTone::Error, ariamist::HostError(state->error->value()), "host-issue"));
  }
  if (!show_settings && phase == Phase::Ready && state->folder_unavailable) {
    banners.push_back(ariamist::StatusBanner(
        ariamist::BannerTone::Warning, app::strings::folder_missing));
  }
  if (!show_settings && phase == Phase::Ready && state->side_chat_needs_restart) {
    banners.push_back(ariamist::StatusBanner(
        ariamist::BannerTone::Info, app::strings::restart_selection));
  }
  View main_card = show_settings
      ? Column { ariamist::SettingsPage().With(Grow(1.0F)) }
            .With(CrossAlign(CrossAxisAlignment::Stretch), Background{theme.colors.surface})
      : Column {
          banners.empty() ? View{} : Column(std::move(banners)).With(
              Padding(EdgeInsets::Symmetric(10.0F, 6.0F)),
              Spacing(6.0F),
              CrossAlign(CrossAxisAlignment::Stretch),
              Background(theme.colors.surface)
          ),
          ProvideEnvironment(
              kit::AgentChatLayoutStyle{
                  .content_width = 840.0F,
                  .chat_bubbles = true,
                  .show_run_activity = true,
              },
              std::move(body).With(Grow(1.0F))
          ),
        }.With(
            CrossAlign(CrossAxisAlignment::Stretch),
            Background{theme.colors.surface}
        );
  if (!compact) {
    main_card = std::move(main_card).With(
        Border{.color = theme.colors.outline, .width = 1.0F},
        CornerRadius(theme.shapes.extra_large),
        ClipChildren()
    );
  }

  View right_card;
  if (show_right) {
    right_card = ariamist::RightSidebar().With(ClipChildren(), Grow(1.0F));
    if (!compact) {
      const float radius = theme.shapes.extra_large;
      const float inset = radius * 0.3F;
      right_card = Column { std::move(right_card) }.With(
          Frame{.width = 320.0F},
          CrossAlign(CrossAxisAlignment::Stretch),
          Padding(EdgeInsets::Symmetric(inset, inset)),
          Background(theme.colors.surface),
          Border{.color = theme.colors.outline, .width = 1.0F},
          CornerRadius(radius)
      );
    }
  }

  View content;
  if (show_settings && !compact) {
    content = Row {
      ariamist::SettingsNav().With(Frame{.width = 248.0F}),
      std::move(main_card).With(Grow(1.0F)),
    }.With(
        Padding(EdgeInsets{.top = 0.0F, .right = 8.0F, .bottom = 8.0F, .left = 0.0F}),
        CrossAlign(CrossAxisAlignment::Stretch)
    );
  } else if (show_settings) {
    content = std::move(main_card);
  } else if (compact && show_sidebar) {
    content = ariamist::Sidebar();
  } else if (compact && show_right) {
    content = std::move(right_card);
  } else if (show_sidebar) {
    content = Row {
      ariamist::Sidebar().With(Frame{.width = 248.0F}),
      std::move(main_card).With(Grow(1.0F)),
      show_right ? std::move(right_card) : View{},
    }.With(
        Padding(EdgeInsets{.top = 0.0F, .right = 8.0F, .bottom = 8.0F, .left = 0.0F}),
        Spacing(show_right ? 8.0F : 0.0F),
        CrossAlign(CrossAxisAlignment::Stretch)
    );
  } else if (compact) {
    content = std::move(main_card);
  } else {
    content = Row {
      std::move(main_card).With(Grow(1.0F)),
      show_right ? std::move(right_card) : View{},
    }.With(
        Padding(EdgeInsets{.top = 0.0F, .right = 8.0F, .bottom = 8.0F, .left = 8.0F}),
        Spacing(show_right ? 8.0F : 0.0F),
        CrossAlign(CrossAxisAlignment::Stretch)
    );
  }
  return Column {
    ariamist::WorkspaceTitleBar(),
    std::move(content).With(Grow(1.0F)),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background{theme.colors.surface_container_low});
}

[[huxerui::composable]]
View ThemedWorkspace() {
  const auto system = UseSystemThemeBrightness();
  const auto state = UseService<ariamist::AgentAppState>();
  const auto workspace = UseService<ariamist::Workspace>();
  const auto appearance = state->Preference("appearance");
  const auto language = state->Preference("language");
  const bool default_right = state->Preference("right_sidebar") == "visible";
  Lifecycle([workspace, default_right] {
    workspace->show_right_sidebar = default_right;
  }, default_right);
  const auto system_locale = UseEnvironment<Locale>();
  const auto locale = language == "zh" || language == "en" ? Locale::FromLanguageTag(language) : system_locale;
  const bool dark = appearance == "dark" || (appearance != "light" && system == ThemeBrightness::Dark);
  const bool use_ink = state->Preference("theme") != "modern";
  if (use_ink) {
    const auto brightness = dark ? ThemeBrightness::Dark : ThemeBrightness::Light;
    auto tokens = ink::InkThemeSpec(brightness);
    // Keep Ariamist's compact workbench scale and subtle nested card borders.
    tokens.typography.body_large = 14.0F;
    tokens.typography.body_medium = 13.0F;
    tokens.typography.body_small = 11.5F;
    tokens.typography.label_large = 12.5F;
    tokens.typography.title_large = 15.0F;
    tokens.typography.headline_small = 20.0F;
    tokens.colors.outline = ariamist::WithAlpha(tokens.colors.on_surface, dark ? 0.14F : 0.13F);
    return Theme {
      ink::InkThemeDefinition(tokens),
      ProvideEnvironment(locale, Scope([] { return AgentWorkspace(); })),
    };
  }
  const auto theme = ariamist::AriamistTheme(dark);
  return HuxerTheme {
    theme,
    ProvideEnvironment(locale, Scope([] { return ariamist::ApplyWorkbenchStyles(Scope([] { return AgentWorkspace(); })); })),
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
