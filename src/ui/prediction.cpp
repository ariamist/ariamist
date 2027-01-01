#include "ui/workspace.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stop_token>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace {
namespace kit = huxerui::agentkit;

struct HistoryCursor {
  std::string session;
  kit::Sequence sequence = 0;
  std::string text;
  bool operator==(const HistoryCursor&) const = default;
};

bool RecallInput(const std::shared_ptr<kit::Conversation>& chat, const std::string& session,
                 State<HistoryCursor> cursor, State<TextEditingValue> draft, bool older) {
  const auto& value = draft.Get();
  if (value.composition || !value.selection.IsCollapsed()) return false;
  const bool browsing = !value.text.empty() && cursor->session == session && cursor->text == value.text;
  if (!browsing && (!older || !value.text.empty())) return false;
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.id.value != session) return false;

  // Use message sequence rather than an index. Streaming and loading earlier pages
  // can change the visible list while the user is browsing.
  auto recall = [&](const kit::Message& message) {
    if (message.author != kit::MessageAuthor::User || message.state != kit::MessageState::Complete ||
        (browsing && (older ? message.sequence >= cursor->sequence : message.sequence <= cursor->sequence)))
      return false;
    std::string text;
    for (const auto& block : message.blocks)
      if (auto part = std::get_if<kit::TextBlock>(&block.body)) text += part->text;
    if (text.empty()) return false;
    cursor = HistoryCursor{session, message.sequence, text};
    draft = TextEditingValue::FromText(std::move(text));
    return true;
  };
  if (older) {
    for (auto it = snapshot->messages.rbegin(); it != snapshot->messages.rend(); ++it)
      if (recall(*it)) return true;
    return browsing;
  }
  for (const auto& message : snapshot->messages)
    if (recall(message)) return true;
  cursor = HistoryCursor{};
  draft = TextEditingValue{};
  return true;
}

struct Query {
  std::string session;
  std::string mode;
  std::optional<kit::ModelProviderRef> model;
  std::string prefix;
  bool operator==(const Query&) const = default;
};

struct Suggestion {
  Query query;
  std::string suffix;
  std::shared_ptr<bool> placed;
  bool operator==(const Suggestion&) const = default;
};

// Record the actual editor width before the asynchronous prediction arrives.
struct EditorWidth {
  using Value = std::shared_ptr<float>;
};

struct InlineHint {
  struct Value {
    float editor_width;
    float gutter;
    float paragraph_height;
    Point origin;
    std::shared_ptr<bool> placed;
    bool operator==(const Value&) const = default;
  };
};

// Keep the hint out of the editable value. Tab follows layout, even before the next paint.
class PredictionLayout final : public Layout<PredictionLayout> {
public:
  using Layout::Layout;

  static LayoutResult Measure(LayoutContext& context, ViewNode& node, Constraints constraints) {
    auto& field = node.ChildAt(0);
    if (std::isfinite(constraints.max_width)) constraints.min_width = constraints.max_width;
    const auto size = context.Measure(field, constraints);
    **field.LayoutValue<EditorWidth>() = size.width;
    LayoutResult result;
    result.SetSize(size).Place(field, {});
    if (node.ChildCount() < 2) return result;
    auto& label = node.ChildAt(1);
    const auto& hint = *label.LayoutValue<InlineHint>();
    *hint.placed = false;
    // Never use stale caret coordinates after the editor reflows.
    if (size.width != hint.editor_width || hint.paragraph_height > size.height + 0.5F) return result;
    const auto suffix = context.Measure(label, {});
    if (hint.origin.x + suffix.width > size.width - hint.gutter || suffix.height > size.height) return result;
    const float y = std::clamp(hint.origin.y, 0.0F, size.height - suffix.height);
    result.Place(label, {hint.origin.x, y});
    *hint.placed = true;
    return result;
  }
};

bool CanPredict(const TextEditingValue& value) {
  if (value.composition || !value.selection.IsCollapsed() || value.text.empty() ||
      value.text.size() > 1024 || value.text.front() == '/' ||
      value.text.find_first_not_of(" \t\r\n") == std::string::npos) return false;
  return value.selection.active >= 2 && value.selection.active == AttributedText(value.text).Length();
}
} // namespace

[[huxerui::composable]]
View PredictiveEditor(View editor, TextStyle style, float gutter, bool focused) {
  auto field = editor;
  auto ink = style;
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  auto session = state->active->value;
  auto draft = workspace->drafts[session].text;
  const auto& value = draft.Get();
  auto mode = state->Preference("draft_prediction");
  auto suggestion = UseState(Suggestion{});
  auto editor_width = UseState(std::make_shared<float>(0.0F)).Get();
  auto previous = UseState(std::make_shared<Query>()).Get();
  auto history = UseState(HistoryCursor{});
  const bool browsing = !history->text.empty() && history->session == session && history->text == value.text;
  // Clear on the first edit, even if a later undo restores the recalled text.
  Lifecycle([history, browsing] {
    if (!browsing && !history->text.empty()) history = HistoryCursor{};
  }, browsing);
  const bool enabled = focused && !browsing && mode != "off" && CanPredict(value);
  Query query{session, mode, state->next->model, enabled ? value.text : std::string{}};
  Lifecycle([=]() -> std::function<void()> {
    suggestion = Suggestion{};
    const auto& current = draft.Get();
    if (current.composition) return [] {};
    const bool changed = previous->session == session && previous->mode == mode &&
                         previous->model == query.model && previous->prefix != current.text;
    *previous = query;
    if (current.text.size() <= 1024) previous->prefix = current.text;
    if (!enabled || (mode == "model" && !changed)) return [] {};
    std::stop_source cancel;
    auto worker = tasks.Launch([state, draft, query, suggestion, stop = cancel.get_token()]() -> Task<void> {
      co_await Delay(std::chrono::milliseconds(query.mode == "model" ? 800 : 90));
      if (stop.stop_requested() || state->active->value != query.session || state->next->model != query.model ||
          state->Preference("draft_prediction") != query.mode || draft->text != query.prefix ||
          !CanPredict(draft.Get())) co_return;
      auto suffix = co_await state->PredictDraft(query.prefix, stop);
      if (!stop.stop_requested() && !suffix.empty() && draft->text == query.prefix &&
          state->active->value == query.session && state->next->model == query.model)
        suggestion = Suggestion{query, std::move(suffix), std::make_shared<bool>(false)};
    });
    return [cancel, worker]() mutable { cancel.request_stop(); worker.Cancel(); };
  }, query);
  const auto suffix = enabled && suggestion->query == query ? suggestion->suffix : std::string{};
  ink.foreground = UseTheme().colors.on_surface_variant;
  ink.foreground.alpha *= 0.62F;
  const TextPosition end{value.selection.active, value.selection.affinity};
  const TextLayoutOptions options{.shaping = {.locale = std::string(UseEnvironment<Locale>().LanguageTag())}};
  auto& measurer = UseTextMeasurer();
  Views hints;
  if (!suffix.empty() && *editor_width > gutter) {
    const auto prefix = measurer.CreateTextLayout(AttributedText(query.prefix), ink, *editor_width - gutter, options);
    if (!prefix.Lines().empty()) {
      const auto& line = prefix.Lines().back();
      const auto caret = prefix.CaretRect(end);
      // Avoid covering bidirectional text without relying on the platform's full line box.
      const auto runs = prefix.RangeRects(line.range);
      if (std::ranges::none_of(runs, [&](const Rect& run) { return run.x + run.width > caret.x + 1; })) {
        const auto baseline = measurer.MeasureText(suffix, ink).first_baseline;
        hints.Add(Text(suffix).Style(ink).LineLimit(1).Key("inline-completion")
            .LayoutValue<InlineHint>({*editor_width, gutter, prefix.Metrics().size.height,
                                      {caret.x + 1, line.baseline - baseline}, suggestion->placed}));
      }
    }
  }
  const bool has_hint = hints.Size() != 0;
  return PredictionLayout {
    std::move(field).LayoutValue<EditorWidth>(editor_width), std::move(hints),
  }.With(Grow()).On<ViewEvents::KeyIntercept>([=](const KeyEvent& event) {
    if (event.type != KeyEventType::Down || event.modifiers != KeyModifiers{} ||
        state->active->value != session) return false;
    if (event.key == Key::ArrowUp || event.key == Key::ArrowDown)
      return RecallInput(state->conversation.Get(), session, history, draft, event.key == Key::ArrowUp);
    if (event.repeat || (event.key != Key::Tab && event.key != Key::Escape) || !has_hint ||
        suggestion->query != query || !suggestion->placed || !*suggestion->placed ||
        !CanPredict(draft.Get()) || draft->text != query.prefix ||
        state->next->model != query.model) return false;
    suggestion = Suggestion{};
    if (event.key == Key::Tab) {
      previous->prefix = query.prefix + suffix;
      draft = TextEditingValue::FromText(previous->prefix);
    }
    return true;
  }).Key("predictive-editor");
}
} // namespace ariamist
