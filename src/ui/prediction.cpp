#include "ui/workspace.h"

#include <chrono>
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
  bool operator==(const Suggestion&) const = default;
};

// Paint outside the editor's value so copying, sending and IME edits see only the real draft.
struct InlineHint {
  class Extension;
  TextStyle style;
  TextLayoutOptions options;
  float gutter;
  TextPosition end;
  std::string prefix, suffix;
  std::shared_ptr<bool> visible;
  bool operator==(const InlineHint&) const = default;
};

class InlineHint::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const InlineHint& hint) : hint_(hint) {}
  void Update(ViewNode&, const InlineHint& hint) {
    if (hint_ == hint) return;
    hint_ = hint;
    width_ = -1;
    InvalidatePaint();
  }
  PaintInvalidation PrepareGeometry(ViewNode& node, TextMeasurer& measurer) override {
    const auto bounds = node.ContentBounds();
    if (width_ == bounds.width && height_ == bounds.height) return PaintInvalidation::None;
    width_ = bounds.width;
    height_ = bounds.height;
    layout_.reset();
    *hint_.visible = false;
    const float width = width_ - hint_.gutter;
    if (hint_.suffix.empty() || width <= 0) return PaintInvalidation::None;
    const auto prefix = measurer.CreateTextLayout(AttributedText(hint_.prefix), hint_.style, width, hint_.options);
    if (prefix.Lines().empty()) return PaintInvalidation::None;
    const auto caret = prefix.CaretRect(hint_.end);
    const auto line = prefix.Lines().back();
    // Avoid covering text in scrolled or bidirectional paragraphs.
    if (prefix.Metrics().size.height > height_ + 0.5F ||
        caret.x + 1 < line.bounds.x + line.bounds.width) return PaintInvalidation::None;
    const float available = width - caret.x - 1;
    if (available <= 0) return PaintInvalidation::None;
    auto suffix = measurer.CreateTextLayout(AttributedText(hint_.suffix), hint_.style, available, hint_.options);
    const float y = line.baseline - suffix.Metrics().first_baseline;
    if (suffix.Lines().size() != 1 || suffix.Lines().front().bounds.width > available + 0.5F ||
        y + suffix.Metrics().size.height > height_ + 0.5F) return PaintInvalidation::None;
    origin_ = {bounds.x + caret.x + 1, bounds.y + y};
    layout_ = std::move(suffix);
    *hint_.visible = true;
    return PaintInvalidation::Content;
  }
  void PaintAboveContent(const ViewNode&, PaintContext& paint) const override {
    if (layout_) paint.DrawText(origin_, *layout_);
  }
private:
  InlineHint hint_;
  float width_ = -1, height_ = -1;
  Point origin_{};
  std::optional<TextLayout> layout_;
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
  auto previous = UseState(std::make_shared<Query>()).Get();
  auto visible = UseState(std::make_shared<bool>(false)).Get();
  const bool enabled = focused && mode != "off" && CanPredict(value);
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
        suggestion = Suggestion{query, std::move(suffix)};
    });
    return [cancel, worker]() mutable { cancel.request_stop(); worker.Cancel(); };
  }, query);
  const auto suffix = enabled && suggestion->query == query ? suggestion->suffix : std::string{};
  ink.foreground = UseTheme().colors.on_surface_variant;
  ink.foreground.alpha *= 0.62F;
  const TextPosition end{value.selection.active, value.selection.affinity};
  const TextLayoutOptions options{.shaping = {.locale = std::string(UseEnvironment<Locale>().LanguageTag())}};
  return Row {
    std::move(field).With(InlineHint{ink, options, gutter, end, query.prefix, suffix, visible}),
  }.With(Grow()).On<ViewEvents::KeyIntercept>([=](const KeyEvent& event) {
    if (event.type != KeyEventType::Down || event.repeat || event.modifiers != KeyModifiers{} ||
        (event.key != Key::Tab && event.key != Key::Escape) || suffix.empty() || !*visible ||
        suggestion->query != query || !CanPredict(draft.Get()) || draft->text != query.prefix ||
        state->active->value != session || state->next->model != query.model) return false;
    suggestion = Suggestion{};
    if (event.key == Key::Tab) {
      previous->prefix = query.prefix + suffix;
      draft = TextEditingValue::FromText(previous->prefix);
    }
    return true;
  }).Key("predictive-editor");
}
} // namespace ariamist
