#include <app_resources.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include "ui/design.h"
#include "ui/device_connections.h"
#include "ui/notifications.h"
#include "ui/provider.h"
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

using ariamist::CompactPane;

// Use the live split in both directions. Stretching a snapshot of the narrow
// chat would make text and the composer snap back when the snapshot disappears.
struct SidebarReveal {
  class Extension;
  float progress;
  bool shown;
  struct Progress : Event<void(float)> {};
};

class SidebarReveal::Extension final : public NodeExtension {
public:
  Extension(ViewNode& node, const SidebarReveal& reveal) : motion_(reveal.progress) {
    Update(node, reveal);
  }
  void Update(ViewNode&, const SidebarReveal& reveal) {
    const float target = reveal.shown ? 1.0F : 0.0F;
    if (motion_.Target() == target) return;
    motion_.AnimateTo(target, reveal.shown
        ? TweenSpec{0.30, CubicBezierCurve{0.38F, 0.0F, 0.26F, 1.0F}}
        : TweenSpec{0.21, CubicBezierCurve{0.2F, 0.0F, 0.0F, 1.0F}});
  }
  FrameResult OnFrame(ViewNode&, const FrameInfo& frame) override {
    // A cold tab can take longer than a frame to initialize. Do not spend
    // the reveal interval on setup before any of it has been painted.
    auto sample = frame;
    sample.delta_time = std::min(frame.delta_time, 1.0 / 30.0);
    elapsed_ += sample.delta_time;
    sample.timestamp = elapsed_;
    const auto step = motion_.Advance(sample);
    if (step.changed) EmitEvent<SidebarReveal::Progress>(motion_.Value());
    return {.needs_frame = step.needs_frame};
  }
private:
  MotionController motion_;
  double elapsed_ = 0.0;
};

// Keep sidebar content at its settled width. The viewport follows the
// divider while its child slides out toward the nearest window edge.
struct SidebarSize {
  struct Value {
    float width;
    bool left;
    bool operator==(const Value&) const = default;
  };
};

class SidebarViewport final : public Layout<SidebarViewport> {
public:
  using Layout::Layout;
  static LayoutResult Measure(LayoutContext& context, ViewNode& node, Constraints constraints) {
    auto& child = node.ChildAt(0);
    auto inner = constraints;
    const auto size = child.LayoutValueOr<SidebarSize>({});
    if (size.width > 0.0F) inner.min_width = inner.max_width = size.width;
    const auto measured = context.Measure(child, inner);
    const auto viewport = constraints.Constrain(measured);
    return LayoutResult{}.SetSize(viewport).Place(child, {size.left ? viewport.width - measured.width : 0.0F, 0.0F});
  }
};

View SidebarSlot(View content, const ariamist::SidebarMotion& motion, bool shown, bool left,
                 float width, float minimum, float maximum) {
  const bool moving = motion.running.Get();
  const float progress = moving ? motion.progress.Get() : 1.0F;
  width = std::clamp(width, minimum, maximum);
  View slot = SidebarViewport {
    std::move(content).LayoutValue<SidebarSize>({moving ? width : 0.0F, left}),
  }.With(Frame{.width = width * progress, .min_width = moving ? 0.0F : minimum, .max_width = maximum});
  if (!moving) return slot;
  return std::move(slot).With(ClipChildren(), SidebarReveal{progress, shown})
      .On<SidebarReveal::Progress>([motion, shown](float value) {
        motion.progress = value;
        if (value == (shown ? 1.0F : 0.0F)) motion.running = false;
      });
}

[[huxerui::composable]]
View ChatSplit(View main, View tools_content, std::shared_ptr<ariamist::ToolPane> tools) {
  const bool mounted = static_cast<bool>(tools_content);
  Lifecycle([tools, mounted] {
    return [tools, mounted] { if (mounted) tools->motion.running = false; };
  }, tools, mounted);
  View right;
  if (mounted) {
    right = SidebarSlot(Row {
      Divider(Axis::Vertical),
      View(tools_content).With(Grow(1.0F)),
    }.With(CrossAlign(CrossAxisAlignment::Stretch)), tools->motion, tools->shown.Get(), false,
        tools->width.Get(), 220.0F, 580.0F).Key("split-right");
  }
  return SplitLayout {
    View(main).With(Frame{.min_width = 280.0F}, Grow(1.0F)).Key("split-main"),
    std::move(right),
  }.Orientation(Axis::Horizontal).ShowSeparators(false)
      .OnChanged([tools](const std::vector<SplitChange>& changes) {
        for (const auto& change : changes) {
          if (change.index == 1 && change.frame.width && !tools->motion.running)
            tools->width = std::clamp(*change.frame.width, 220.0F, 580.0F);
        }
      });
}

[[huxerui::composable]]
View WorkspaceSplit(View nav, View card, bool shown, bool settings) {
  auto workspace = UseService<ariamist::Workspace>();
  const auto& motion = workspace->left_motion;
  Lifecycle([workspace] {
    return [workspace] { workspace->left_motion.running = false; };
  }, settings);
  const bool mounted = static_cast<bool>(nav);
  View left;
  if (mounted) {
    left = SidebarSlot(View(nav), motion, shown, true, workspace->left_sidebar_width.Get(), 180.0F, 440.0F)
        .Key(settings ? "settings-nav-pane" : "sidebar-pane");
  }
  // Introduce the collapsed gutter gradually so removing the sidebar
  // doesn't move the card another eight pixels after the last frame.
  const float progress = motion.running.Get() ? motion.progress.Get() : (mounted ? 1.0F : 0.0F);
  return SplitLayout {
    std::move(left),
    View(card).With(Frame{.min_width = 320.0F}, Grow(1.0F)).Key("split-card"),
  }.Orientation(Axis::Horizontal).ShowSeparators(false)
      .OnChanged([workspace, mounted](const std::vector<SplitChange>& changes) {
        if (!mounted || workspace->left_motion.running) return;
        for (const auto& change : changes) {
          if (change.index == 0 && change.frame.width)
            workspace->left_sidebar_width = std::clamp(*change.frame.width, 180.0F, 440.0F);
        }
      }).With(Padding(EdgeInsets{.right = 8.0F, .bottom = 8.0F, .left = 8.0F * (1.0F - progress)}))
      .Key("workspace-split");
}

#if ARIAMIST_DESKTOP
struct ResizingChat {
  using Value = bool;
};

// Reuse the last settled line width while the native window is resizing. Height
// stays live so the composer remains anchored and the transcript can still scroll.
class ChatViewport final : public Layout<ChatViewport> {
public:
  using Layout::Layout;

  static LayoutResult Measure(LayoutContext& context, ViewNode& node, Constraints constraints) {
    auto& child = node.ChildAt(0);
    auto& width = node.Cache<float>();
    const auto* resizing = child.LayoutValue<ResizingChat>();
    if (!resizing || !*resizing || width <= 0.0F) width = constraints.max_width;
    auto inner = constraints;
    if (std::isfinite(width)) inner.min_width = inner.max_width = width;
    const auto measured = context.Measure(child, inner);
    const auto size = constraints.Constrain(measured);
    return LayoutResult{}.SetSize(size).Place(child, {std::max(0.0F, (size.width - measured.width) / 2), 0.0F});
  }
};

[[huxerui::composable]]
View SettledChat(View body) {
  const auto width = UseWindow().ClientSize().width;
  auto settled = UseState(width);
  auto tasks = UseTaskScope();
  Lifecycle([width, settled, tasks] {
    if (settled.Get() == width) return std::function<void()>{[] {}};
    auto worker = tasks.Launch([width, settled]() -> Task<void> {
      co_await Delay(std::chrono::milliseconds(100));
      settled = width;
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, width);
  return ChatViewport { View(body).LayoutValue<ResizingChat>(settled.Get() != width) }
      .With(ClipChildren()).Key("chat-viewport");
}
#endif

struct EdgeSwipe {
  std::int64_t pointer;
  Point origin;
  float direction;
  CompactPane target;
};

// PointerIntercept reports window coordinates. Use the actual content edges after
// SafeAreaPadding, including a landscape cutout or a side navigation bar.
struct SwipeRegion {
  class Extension;
  std::shared_ptr<Rect> bounds;
};

class SwipeRegion::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const SwipeRegion& value) : region_(value) {}
  void Update(ViewNode&, const SwipeRegion& value) { region_ = value; }

  PaintInvalidation PrepareGeometry(ViewNode& node, TextMeasurer&) override {
    *region_.bounds = node.LocalToWindowBounds(node.ContentBounds());
    return PaintInvalidation::None;
  }

private:
  SwipeRegion region_;
};

[[huxerui::composable]]
View SwipeablePane(View content, State<CompactPane> pane, bool enabled) {
  if (!enabled) return content;
  const auto bounds = UseState(std::make_shared<Rect>()).Get();
  const auto swipe = UseState(std::optional<EdgeSwipe>{});
  return View(content).With(SwipeRegion{bounds}).On<ViewEvents::PointerIntercept>([bounds, swipe, pane](const PointerEvent& event) {
    using enum PointerEventType;
    if (event.type == Down) {
      if (swipe.Get() || (event.device_kind == PointerDeviceKind::Mouse &&
                          event.changed_button != PointerButton::Primary)) return false;
      if (bounds->width <= 0 || event.position.y < bounds->y ||
          event.position.y >= bounds->y + bounds->height) return false;
      const bool left = event.position.x <= bounds->x + 36.0F;
      const bool right = event.position.x >= bounds->x + bounds->width - 36.0F;
      const auto current = pane.Get();
      if ((!left && !right) || (left && current == CompactPane::Sessions) ||
          (right && current == CompactPane::Tools)) return false;
      const auto target = current != CompactPane::Chat ? CompactPane::Chat :
                          left ? CompactPane::Sessions : CompactPane::Tools;
      swipe = EdgeSwipe{event.pointer_id, event.position, left ? 1.0F : -1.0F, target};
      return false;
    }
    const auto pending = swipe.Get();
    if (!pending || pending->pointer != event.pointer_id) return false;
    const auto travel = pending->direction * (event.position.x - pending->origin.x);
    const auto vertical = std::abs(event.position.y - pending->origin.y);
    // Leave vertical scrolling and short taps to the control under the pointer.
    if (event.type == Cancel || travel < -8.0F || (vertical > 10.0F && travel < 1.5F * vertical)) {
      swipe = std::nullopt;
      return false;
    }
    if (event.type == Up) {
      swipe = std::nullopt;
      if (travel >= 52.0F) pane = pending->target;
    }
    return travel >= 12.0F;
  });
}

[[huxerui::composable]]
View AnimatedPane(View child, float slide_from, bool fade) {
  auto entered = UseState(false);
  Lifecycle([entered] { entered = true; });
  const bool on = entered.Get();
  const TweenSpec spec{0.20, Easing::EaseOut};
  View view = View(child).With(
      Offset(AnimateTo(on ? Point{0.0F, 0.0F} : Point{slide_from, 0.0F}, spec))
  );
  if (fade) {
    view = std::move(view).With(Opacity(AnimateTo(on ? 1.0F : 0.0F, spec)));
  }
  return view;
}

// Keep permission retries subscribed to host operations without rebuilding the whole chat
// on every busy transition. Access belongs to a model revision as well as a session.
[[huxerui::composable]]
View FolderAccessObserver() {
  const auto state = UseService<ariamist::AgentAppState>();
  const auto folder = state->Folder();
  Lifecycle([state] { state->AutoGrantFolder(); },
            state->phase.Get(), state->busy.Get(), state->active.Get(), state->next->model,
            folder ? folder->id.value : std::string{}, folder && folder->granted,
            folder && folder->supported, folder && folder->other_grant);
  return {};
}

[[huxerui::composable]]
View AgentWorkspace() {
  using ariamist::Phase;
  const auto state = UseService<ariamist::AgentAppState>();
  Lifecycle([state] { state->Start(); });
  const auto completed = UseString(app::strings::task_completed);
  Lifecycle([state, window = UseWindow(), notifications = UseApplication().LocalNotifications(),
             tasks = UseApplicationTaskScope(), completed] {
    state->on_task_completed = [window, notifications, tasks, completed] {
      if (window.LifecycleState() == WindowLifecycleState::Active) return;
      tasks.Launch([notifications, completed]() -> Task<void> {
        try {
          co_await ariamist::ShowTaskNotification(notifications, completed);
        } catch (const std::exception&) {
          // A revoked permission or a stopped notification service must not fail the run.
        }
      });
    };
    return [state] { state->on_task_completed = {}; };
  }, completed);

  const auto workspace = UseService<ariamist::Workspace>();
  const auto composer_focus = UseViewHandle();
  workspace->composer_focus = composer_focus;
  // Keep the popup anchored across normal, credential and blocked composer layouts.
  const auto model_anchor = UseViewHandle();
  const bool compact = ariamist::UseCompactWorkspace();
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
    const auto& type = theme.typography;
    const auto greeting = Font::FromFamily(type.family, type.headline_small).WithWeight(type.title_weight);
    options.empty_history = [greeting, color = theme.colors.on_surface] {
      return Text(app::strings::chat_greeting).Align(TextAlign::Center)
          .Style({greeting, color})
          .With(Padding(EdgeInsets::Symmetric(20.0F, 0.0F))).Key("main-chat-greeting");
    };
    options.composer.focus = composer_focus;
    options.renderers.block = ariamist::ChatContentBlock;
    options.renderers.form = [collaborative = state->Collaborative()](const kit::InteractionSnapshot& item,
                                                                       std::shared_ptr<kit::Conversation> chat) {
      if (auto card = ariamist::AskUserCard(item, chat)) return card;
      return collaborative ? ariamist::ReviewReply(item, std::move(chat)) : std::nullopt;
    };
    const auto analyst = UseString(app::strings::agent_analyst);
    const auto reviewer = UseString(app::strings::agent_reviewer);
    options.labels.tool = ariamist::WorkspaceAccess::ToolName;
    options.labels.agent = [state, analyst, reviewer](const kit::AgentRef& ref) {
      if (ref.id.value == "ariamist.analyst") return analyst;
      if (ref.id.value == "ariamist.reviewer") return reviewer;
      return state->AgentLabel(ref);
    };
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
    options.renderers.message_actions = [](const kit::Message& message, std::shared_ptr<kit::Conversation> chat) {
      return ariamist::MessageHoverActions(message, std::move(chat));
    };
    options.composer.decorate_editor = ariamist::PredictiveEditor;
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
    options.composer.run_controls = kit::AgentChatRunControls{
        .next = state->next,
        .describe = [state, echo](const kit::RunStartBinding& binding) {
          return binding.model.id.value == "ariamist.echo" ? echo : state->Describe(binding.model, false);
        },
    };
    ariamist::EnableQueueReordering(*options.composer.run_controls, conversation);
    if (!state->Models().empty()) {
      options.composer.run_controls->render = [model_anchor](const kit::SessionSummary&,
                                                             std::optional<kit::RunStartBinding>) -> View {
        return ariamist::ModelPicker(model_anchor);
      };
      options.feedback = [state](const kit::SessionSummary& summary) -> std::optional<View> {
        if (state->UsingPreset() && summary.workspace && summary.pending_interactions) {
          auto folder = state->Folder();
          if (!folder || !folder->granted)
            return Text(app::strings::agent_expired, TextRole::Label).Align(TextAlign::Center);
        }
        if (summary.run_state == kit::RunState::Failed) return ariamist::RunFeedback();
        if (summary.workspace && !summary.active_run) return ariamist::ToolFeedback();
        return {};
      };
    }
    auto folder = state->Folder();
    std::optional<StringVariant> blocked_skill;
    for (const auto& ref : draft.skills.Get()) {
      const auto& id = ref.id.value;
      if (id.starts_with(ariamist::WorkspaceAccess::PersonalPrefix)) {
        if (!state->SkillEnabled({}, id.substr(ariamist::WorkspaceAccess::PersonalPrefix.size())))
          blocked_skill = app::strings::skill_disabled;
        else if (!state->CanUsePersonalSkills()) blocked_skill = app::strings::select_tool_model;
      } else if (!folder || !folder->granted) blocked_skill = app::strings::skill_permission;
      else if (!state->SkillEnabled(folder->id, id)) blocked_skill = app::strings::skill_disabled;
      if (blocked_skill) break;
    }
    const bool blocked_image = !draft.sources->attachments.empty() && !state->CanUseImages();
    if (state->MissingSelection() || state->MissingKey()) {
      body = Column {
        kit::AgentChatMessages(std::move(conversation), {}, {.block = ariamist::ChatContentBlock}).With(Grow()),
        Divider(),
        Column {
          state->MissingSelection()
              ? ariamist::StatusBanner(ariamist::BannerTone::Warning, app::strings::unavailable)
              : ariamist::CredentialPrompt(),
          ariamist::ModelPicker(model_anchor),
        }.With(Padding(EdgeInsets::Symmetric(14.0F, 10.0F)), Spacing(8.0F),
               CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface)),
      }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else if (blocked_skill || blocked_image) {
      // Keep the intact draft and selection until access returns or the user removes the skill.
      body = Column {
        kit::AgentChatMessages(std::move(conversation), {}, {.block = ariamist::ChatContentBlock}).With(Grow()),
        Divider(),
        Column {
          ariamist::StatusBanner(ariamist::BannerTone::Warning,
              blocked_skill.value_or(app::strings::image_permission)),
          !draft.sources->attachments.empty() ? kit::AgentChatAttachmentChips(draft.sources) : View{},
          TextField(draft.text).Variant(TextFieldVariant::Outlined)
              .LineLimits(TextFieldLineLimits::MultiLine(1, 3))
              .OnChanged([text = draft.text](const TextEditingValue& value) { text = value; }),
          Row {
            blocked_skill ? ariamist::CompactPillButton(app::strings::skill_remove, [skills = draft.skills] {
              skills = std::vector<kit::SkillRef>{};
            }, app::images::ic_skill, false, true, "remove-blocked-skill") : View{},
            Spacer(),
            ariamist::ModelPicker(model_anchor),
          }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
        }.With(Padding(EdgeInsets::Symmetric(14.0F, 10.0F)), Spacing(8.0F),
               CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface)),
      }.With(CrossAlign(CrossAxisAlignment::Stretch)).Key(id);
    } else {
      if (folder && folder->granted) {
        body = ariamist::ReviewableChat(std::move(conversation), std::move(options), draft.review).Key(id);
      } else {
        body = kit::AgentChat(std::move(conversation), std::move(options)).Key(id);
      }
    }
#if ARIAMIST_DESKTOP
    body = SettledChat(std::move(body));
#endif
    body = ariamist::ChatMedia(std::move(body)).Key("chat-media-" + id);
  }

  const bool show_settings = phase == Phase::Ready && workspace->show_settings.Get();
  const auto pane = workspace->compact_pane.Get();
  const auto tools = workspace->Pane(*state);
  const bool show_cloud = phase == Phase::Ready && !show_settings && workspace->show_cloud.Get();
  Lifecycle([workspace, compact] {
    workspace->compact_browser = compact;
    workspace->browser_scope = kit::NewCommandId().value;
    return [workspace] { workspace->browser_scope.clear(); };
  }, state->active->value, compact, show_settings, show_cloud, state->Preference("browser_control"));
  const bool show_right = phase == Phase::Ready && !show_settings && !show_cloud &&
      (compact ? pane == CompactPane::Tools : tools->shown.Get() || tools->motion.running.Get());
  const bool show_sidebar = phase == Phase::Ready &&
      (compact ? pane == CompactPane::Sessions : state->Preference("sidebar") != "hidden");
  std::vector<View> banners;
  if (!show_settings && workspace->sharing.Get()) banners.push_back(ariamist::DeviceShareBanner());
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
  if (!show_settings && phase == Phase::Ready && state->rewind_failed_count->has_value()) {
    banners.push_back(ariamist::StatusBanner(
        ariamist::BannerTone::Warning,
        StringVariant::Format(app::strings::rewind_revert_failed, state->rewind_failed_count->value())));
  }
  const float radius = theme.shapes.extra_large;
  const float inner_radius = std::max(0.0F, radius - 1.0F);
  const float right_inset = radius * 0.3F;
  const bool right_shown = !compact && show_right;

  View main_pane = show_cloud ? ariamist::CloudPage() : show_settings
      ? Column { ariamist::SettingsPage().With(Grow(1.0F)) }
            .With(CrossAlign(CrossAxisAlignment::Stretch))
      : Column {
          ariamist::MainTitleHeader(),
          banners.empty() ? View{} : Column {
            Column(std::move(banners)).With(
                Padding(EdgeInsets::Symmetric(compact ? 10.0F : 16.0F, 8.0F)),
                Spacing(6.0F),
                CrossAlign(CrossAxisAlignment::Center)
            ),
            Divider(),
          }.With(CrossAlign(CrossAxisAlignment::Stretch)),
          ProvideEnvironment(
              kit::AgentChatLayoutStyle{
                  .content_width = ariamist::kChatContentWidth,
                  .chat_bubbles = false,
                  .show_run_activity = true,
                  .default_queue = state->Preference("send_mode") == "queue",
                  .show_context_usage = state->Preference("show_context_usage") != "off",
              },
              std::move(body).With(Grow(1.0F))
          ),
        }.With(CrossAlign(CrossAxisAlignment::Stretch));
  main_pane = std::move(main_pane).With(Background(theme.colors.surface));
  if (!compact) {
    main_pane = std::move(main_pane).With(
        CornerRadius(CornerRadii{
            inner_radius,
            right_shown ? 0.0F : inner_radius,
            right_shown ? 0.0F : inner_radius,
            inner_radius,
        }),
        ClipChildren()
    );
  }

  View content;
  if (compact && show_settings) {
    content = std::move(main_pane);
  } else if (compact && show_sidebar) {
    content = AnimatedPane(ariamist::Sidebar(), -32.0F, true).Key("compact-sessions");
  } else if (compact && show_right) {
    content = AnimatedPane(ariamist::RightSidebar().With(ClipChildren()), 32.0F, false).Key("compact-tools");
  } else if (compact) {
    content = std::move(main_pane);
  } else {
    // Keep the outer card unclipped so PlatformViews (WebView/Terminal)
    // inside the right sidebar stay out of rounded path clips.
    View tools_content;
    if (right_shown) {
      // Chat already insets its composer. Other tabs need the bottom inset for native views.
      const auto active = tools->active.Get();
      const bool side_chat = std::ranges::any_of(tools->tabs.Get(), [active](const auto& tab) {
        return tab.id == active && tab.kind == ariamist::RightTabKind::SideChat;
      });
      tools_content = Column {
        ariamist::RightSidebarHeader(),
        Divider().Key("right-header-divider"),
        Column { ariamist::RightSidebarBody().With(ClipChildren(), Grow(1.0F)) }.With(
            Grow(1.0F),
            Padding(EdgeInsets{.right = right_inset, .bottom = side_chat ? 0.0F : right_inset}),
            CrossAlign(CrossAxisAlignment::Stretch)
        ).Key("tools/" + tools->session),
      }.With(
          CrossAlign(CrossAxisAlignment::Stretch),
          Background(theme.colors.surface),
          CornerRadius(CornerRadii{0.0F, inner_radius, inner_radius, 0.0F})
      ).Key("right-sidebar-pane");
    }
    auto card_body = ChatSplit(std::move(main_pane), std::move(tools_content), tools);
    View main_card = Stack {
      Row{}.With(Border{theme.colors.outline, 1.0F}, CornerRadius(radius)),
      std::move(card_body).With(Padding(1.0F)),
    }.With(Align{HorizontalAlignment::Stretch, VerticalAlignment::Stretch});

    View nav;
    if (show_settings) nav = ariamist::SettingsNav();
    else if (show_sidebar || workspace->left_motion.running.Get()) nav = ariamist::Sidebar();
    content = WorkspaceSplit(std::move(nav), std::move(main_card), show_sidebar || show_settings, show_settings);
  }
  const bool compact_content = compact && (show_settings || !show_sidebar);
  const auto background = compact_content ? theme.colors.surface : theme.colors.surface_container_low;
  View root = Column {
    FolderAccessObserver(),
    ariamist::WorkspaceTitleBar(),
#if ARIAMIST_DESKTOP
    ariamist::ComputerBanner().Key("computer-banner"),
#endif
    std::move(content).With(Grow(1.0F)),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background{background}, SafeAreaPadding{},
         SystemBarsAppearance{.status_bar_background = background, .navigation_bar_background = background});
  return SwipeablePane(std::move(root), workspace->compact_pane, compact && !show_settings && !show_cloud && phase == Phase::Ready);
}

[[huxerui::composable]]
View ThemedWorkspace() {
  const auto system = UseSystemThemeBrightness();
  const auto state = UseService<ariamist::AgentAppState>();
  const auto appearance = state->Preference("appearance");
  const auto language = state->Preference("language");
  ariamist::BindPanes();
  ariamist::BindDeviceShare();
  const auto system_locale = UseEnvironment<Locale>();
  const auto locale = language == "zh" || language == "en" ? Locale::FromLanguageTag(language) : system_locale;
  const bool dark = appearance == "dark" || (appearance != "light" && system == ThemeBrightness::Dark);
  const auto theme = ariamist::AriamistTheme(dark);
  return HuxerTheme {
    theme,
    ProvideEnvironment(locale, Scope([] { return ariamist::ApplyWorkbenchStyles(Scope([] { return AgentWorkspace(); })); })),
  };
}

} // namespace

View App() { return ThemedWorkspace(); }

void InstallAgent(ApplicationContext& context) {
  context.Provide(std::make_shared<ariamist::ProviderClient>());
  ariamist::HostOptions options;
  options.browser = ariamist::EmbeddedBrowser();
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
