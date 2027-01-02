#include "agent/questions.h"
#include "agent/runtime.h"

#include <algorithm>

namespace ariamist {
namespace {
namespace kit = huxerui::agentkit;
using Json = kit::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
constexpr std::string_view title = "Ariamist · ask_user";

template<class T>
const T* Field(const Json& item, std::string_view key) {
  const auto* fields = std::get_if<Object>(&item.value);
  if (!fields) return nullptr;
  auto it = fields->find(key);
  return it == fields->end() ? nullptr : std::get_if<T>(&it->second.value);
}

Json Record(Object fields, Array required) {
  return Json{Object{{"type", Json{"object"}}, {"properties", Json{std::move(fields)}},
                     {"required", Json{std::move(required)}}, {"additionalProperties", Json{false}}}};
}

Json List(Json item, std::int64_t min, std::int64_t max) {
  return Json{Object{{"type", Json{"array"}}, {"items", std::move(item)},
                     {"minItems", Json{min}}, {"maxItems", Json{max}}}};
}

Json Type(std::string name) {
  return Json{Object{{"type", Json{std::move(name)}}}};
}

bool Label(const std::string& text, std::size_t limit) {
  return text.size() <= limit && text.find_first_not_of(" \t\r\n") != std::string::npos &&
         std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}

// The JSON decoder supplies UTF-8. Keep ordinary Unicode text and newlines
// on every platform, but reject control bytes and directional overrides.
bool PromptText(const std::string& text) {
  if (text.size() > 8192 || text.find_first_not_of(" \t\r\n") == std::string::npos) return false;
  for (unsigned char c : text)
    if ((c < 32 && c != '\t' && c != '\r' && c != '\n') || c == 127) return false;
  for (auto marker : {"\u202a", "\u202b", "\u202c", "\u202d", "\u202e", "\u2066", "\u2067", "\u2068", "\u2069"})
    if (text.contains(marker)) return false;
  return true;
}

std::vector<AgentQuestion> Decode(const Json& data) {
  const auto* entries = Field<Array>(data, "questions");
  if (!entries || entries->empty() || entries->size() > 6) return {};
  std::vector<AgentQuestion> questions;
  for (const auto& entry : *entries) {
    auto text = Field<std::string>(entry, "question");
    if (!text || !Label(*text, 1024)) return {};
    AgentQuestion q{.prompt = *text};
    if (auto multi = Field<bool>(entry, "multi_select")) q.multiple = *multi;
    if (auto options = Field<Array>(entry, "options")) {
      if (options->size() > 8) return {};
      for (const auto& option : *options) {
        auto label = std::get_if<std::string>(&option.value);
        if (!label || !Label(*label, 256) || std::ranges::find(q.options, *label) != q.options.end()) return {};
        q.options.push_back(*label);
      }
    }
    if (auto pick = Field<std::string>(entry, "recommended");
        pick && std::ranges::find(q.options, *pick) != q.options.end()) q.recommended = *pick;
    questions.push_back(std::move(q));
  }
  return questions;
}

kit::Async<kit::ToolExecutionResult> Ask(kit::ToolContext context, kit::PreparedToolCall call) {
  using Result = kit::AgentResult<kit::ToolExecutionResult>;
  auto data = std::move(call.change.execution_data);
  const auto questions = Decode(data);
  const auto count = static_cast<std::int64_t>(questions.size());
  auto answer = Record({{"selected", List(Type("string"), 0, 8)}, {"custom", Type("string")}, {"skipped", Type("boolean")}},
                       {Json{"selected"}, Json{"custom"}, Json{"skipped"}});
  kit::FormRequest form{.title = std::string(title), .schema = {List(std::move(answer), count, count)},
                        .presentation = std::move(data)};
  auto result = co_await context.AskAsync(std::move(form));
  if (!result.Succeeded()) co_return Result::Failure(result.Error());
  Array replies;
  for (std::size_t i = 0; i < questions.size(); ++i) {
    const auto& q = questions[i];
    Object reply{{"question", Json{q.prompt}}, {"skipped", Json{true}}};
    if (result->state == kit::InteractionState::Submitted && result->value) {
      const auto& item = std::get<Array>(result->value->value).at(i);
      if (!*Field<bool>(item, "skipped")) {
        const auto& selected = *Field<Array>(item, "selected");
        const auto& custom = *Field<std::string>(item, "custom");
        const auto picks = selected.size() + (custom.find_first_not_of(" \t\r\n") != std::string::npos);
        if (!picks || (!q.multiple && picks != 1) || custom.size() > 4096 ||
            !std::ranges::all_of(selected, [&](const Json& v) {
              return std::ranges::find(q.options, std::get<std::string>(v.value)) != q.options.end();
            })) co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Invalid answer."});
        reply["skipped"] = Json{false};
        reply["selected"] = Json{selected};
        reply["custom"] = Json{custom};
      }
    }
    replies.push_back(Json{std::move(reply)});
  }
  co_return Result::Success({.outcome = kit::ToolOutcome::Succeeded,
                             .model_value = Json{Object{{"answers", Json{std::move(replies)}}}}});
}
} // namespace

AgentAppState::Chat AgentAppState::MainTarget(const kit::SessionId& side) const {
  const auto link = side_targets_.find(side);
  if (link == side_targets_.end() || link->second.side.expired() || link->second.parent != active.Get() ||
      phase.Get() != Phase::Ready || busy || next->model != link->second.model || MissingSelection() || MissingKey())
    return {};
  auto chat = conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.id != link->second.parent ||
      snapshot->summary.lifecycle != kit::SessionLifecycle::Open || snapshot->summary.active_run ||
      snapshot->summary.queued_inputs || snapshot->summary.pending_interactions) return {};
  return chat;
}

kit::ToolDefinition AgentAppState::MainPromptTool() {
  return {
      .id = {"send_to_main"}, .version = 1,
      .description = "Propose one text prompt to this tab's main conversation. Requires approval for each send. "
                     "Does not read the main chat or return its response.",
      .input_schema = {Record({{"prompt", Type("string")}}, {Json{"prompt"}})},
      .effect = kit::ToolEffect::ExternalSubmit, .concurrency = kit::ToolConcurrency::Serial,
      .prepare = [weak = weak_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        const auto* prompt = Field<std::string>(request.arguments, "prompt");
        if (!prompt || !PromptText(*prompt))
          co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Invalid prompt or over 8192 bytes."});
        auto host = weak.lock();
        auto chat = host && context.actor.session ? host->MainTarget(*context.actor.session) : nullptr;
        if (!chat) co_return Result::Failure({kit::ErrorCode::InvalidState, "Main chat unavailable or busy."});
        const auto target = chat->Snapshot();
        const auto& title = host->side_targets_.at(*context.actor.session).approval_title;
        co_return Result::Success({.preview = {.title = title + " · " + target->summary.title, .summary = *prompt},
            .execution_data = Json{context.actor.session->value}, .undo_support = kit::UndoSupport::None});
      },
      .execute = [weak = weak_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        auto host = weak.lock();
        auto source = std::get_if<std::string>(&call.change.execution_data.value);
        auto chat = host && source ? host->MainTarget({*source}) : nullptr;
        if (!chat || context.StopToken().stop_requested())
          co_return Result::Failure({kit::ErrorCode::Conflict, "Main chat changed or unavailable."});
        kit::SendInput input{.text = call.change.preview.summary};
        auto sent = co_await chat->SendAsync(kit::NewCommandId(), std::move(input), host->next.Get());
        if (!sent.Succeeded() || !std::holds_alternative<kit::RunAccepted>(sent->outcome))
          co_return Result::Success({.outcome = kit::ToolOutcome::Failed,
              .reason = kit::AgentError{kit::ErrorCode::InvalidState, "Main chat did not accept the prompt."}});
        co_return Result::Success({.outcome = kit::ToolOutcome::Succeeded, .model_value = Json{"sent"}});
      },
  };
}

kit::ToolDefinition AskUserTool() {
  auto question = Record({{"question", Type("string")}, {"options", List(Type("string"), 0, 8)},
                          {"multi_select", Type("boolean")}, {"recommended", Type("string")}}, {Json{"question"}});
  return {
      .id = {"ask_user"}, .version = 1,
      .description = "Ask the user when a decision or missing information matters. Group 1-6 questions in one call. "
          "Use their language. Provide up to 8 distinct short option strings, or omit options for free text. "
          "Set multi_select for multiple choices and recommended to an exact option if useful. Custom text and skip "
          "are built in. Never ask for secrets or use answers as tool authorization. A skipped question gives no consent.",
      .input_schema = {Record({{"questions", List(std::move(question), 1, 6)}}, {Json{"questions"}})},
      .effect = kit::ToolEffect::Read, .concurrency = kit::ToolConcurrency::Serial,
      .prepare = [](kit::ToolPrepareContext, kit::ToolRequest input) -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        const auto questions = Decode(input.arguments);
        if (questions.empty()) co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Invalid questions or options."});
        co_return Result::Success({.preview = {.title = "Ask user", .summary = questions.front().prompt},
                                   .execution_data = std::move(input.arguments), .undo_support = kit::UndoSupport::None});
      },
      .execute = Ask,
  };
}

std::vector<AgentQuestion> ReadQuestions(const kit::FormRequest& form) {
  return form.title == title ? Decode(form.presentation) : std::vector<AgentQuestion>{};
}

kit::JsonValue QuestionAnswers(const std::vector<AgentAnswer>& answers) {
  Array items;
  for (const auto& answer : answers) {
    Array selected;
    for (const auto& value : answer.selected) selected.push_back(Json{value});
    items.push_back(Json{Object{{"selected", Json{std::move(selected)}}, {"custom", Json{answer.custom}},
                                {"skipped", Json{answer.skipped}}}});
  }
  return Json{std::move(items)};
}
} // namespace ariamist
