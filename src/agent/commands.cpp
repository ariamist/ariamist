#include "agent/runtime.h"
#include <huxerui/agentkit/goals.h>
#include <algorithm>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {

kit::Async<void> CompactAsync(kit::Conversation& chat, kit::UserRunOptions start) {
  auto result = co_await chat.CompactAsync(kit::NewCommandId(), std::move(start));
  if (!result.Succeeded()) co_return kit::AgentResult<void>::Failure(result.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<void> StartGoalAsync(kit::Conversation& chat, std::string objective) {
  using Result = kit::AgentResult<void>;
  auto goals = chat.Goals();
  auto current = co_await goals.ReadAsync();
  if (!current.Succeeded()) co_return Result::Failure(current.Error());
  if (current.Value()) {
    const auto& snapshot = *current.Value();
    if (snapshot.state != kit::GoalState::Completed && snapshot.state != kit::GoalState::Cancelled) {
      auto cancelled = co_await goals.UpdateAsync(kit::NewCommandId(),
          kit::ChangeGoal{snapshot.ref.id, snapshot.revision, kit::CancelGoal{}});
      if (!cancelled.Succeeded()) co_return Result::Failure(cancelled.Error());
    }
  }
  kit::GoalSpec spec{
      .definition = {
          .objective = std::move(objective),
          .completion_conditions = kit::JsonValue{.value = true},
          .completion = kit::GoalCompletionPolicy::Verified,
      },
      .budget = {.tokens = 65536, .model_turns = 8, .tool_calls = 32},
  };
  auto proposed = co_await goals.UpdateAsync(kit::NewCommandId(), kit::ProposeGoal{std::move(spec)});
  if (!proposed.Succeeded()) co_return Result::Failure(proposed.Error());
  const auto* updated = std::get_if<kit::GoalUpdated>(&proposed.Value().outcome);
  if (!updated) co_return Result::Failure({kit::ErrorCode::InvalidState, "Goal proposal was not accepted."});
  auto enabled = co_await goals.UpdateAsync(kit::NewCommandId(),
      kit::ChangeGoal{updated->goal.id, updated->revision, kit::EnableGoal{}});
  if (!enabled.Succeeded()) co_return Result::Failure(enabled.Error());
  co_return Result::Success();
}

} // namespace

void AgentAppState::CompactContext() {
  if (phase.Get() != Phase::Ready || busy || !conversation.Get()) return;
  auto chat = conversation.Get();
  auto start = next.Get();
  ChangeRequest(CompactAsync(*chat, std::move(start)));
}

void AgentAppState::StartGoal(std::string objective) {
  if (phase.Get() != Phase::Ready || busy || !conversation.Get() || objective.empty()) return;
  auto chat = conversation.Get();
  ChangeRequest(StartGoalAsync(*chat, std::move(objective)));
}

} // namespace ariamist
