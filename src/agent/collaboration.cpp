#include "agent/runtime.h"
#include "agent/exchange.h"
#include <algorithm>

namespace ariamist {
namespace kit = huxerui::agentkit;

bool AgentAppState::Collaborative() const {
  return current_preset_ && presets_.at(*current_preset_).exchange;
}

AgentAppState::Rows AgentAppState::Recipients() const {
  Rows choices;
  if (!Collaborative()) return choices;
  const auto& targets = presets_.at(*current_preset_).targets;
  for (auto& row : sessions.Get()) {
    if (row.id == active.Get() || row.workspace || row.lifecycle != kit::SessionLifecycle::Open ||
        std::ranges::find(targets, row.agent.id) == targets.end()) continue;
    if (!Disabled(presets_.at(row.agent.id).model)) choices.push_back(row);
  }
  return choices;
}

kit::Async<kit::CollaborationRecord> AgentAppState::ReadRequest(kit::CollaborationMessageId id) {
  using Result = kit::AgentResult<kit::CollaborationRecord>;
  auto session = active.Get();
  if (phase.Get() != Phase::Ready || !Collaborative())
    co_return Result::Failure({kit::ErrorCode::InvalidState, "Inactive conversation."});
  auto record = co_await runtime_->Collaboration().ReadMessageAsync(id);
  if (!record.Succeeded()) co_return record;
  if (session != active.Get() || (record->summary.to != session && record->summary.from.session != session))
    co_return Result::Failure({kit::ErrorCode::PermissionDenied, "Message outside active conversation."});
  co_return record;
}

void AgentAppState::ChangeRequest(kit::Async<void> operation) {
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), operation = std::move(operation)]() mutable -> huxerui::Task<void> {
    auto result = co_await std::move(operation);
    if (!result.Succeeded()) self->error = result.Error();
    ++self->settings_revision;
    self->FinishOperation();
  });
}

void AgentAppState::Share(kit::SessionId to, std::string text, kit::Duration duration) {
  if (busy || phase.Get() != Phase::Ready || !Collaborative()) return;
  auto choices = Recipients();
  if (std::ranges::none_of(choices, [&](const auto& row) { return row.id == to; })) {
    error = kit::AgentError{kit::ErrorCode::PermissionDenied, "Recipient unavailable."};
    return;
  }
  ChangeRequest(exchange_->Send(conversation.Get(), to, std::move(text), duration));
}

namespace {
kit::Async<void> Withdraw(kit::SessionCollaboration service, kit::SessionId session, kit::CollaborationMessageId id) {
  using Result = kit::AgentResult<void>;
  auto record = co_await service.ReadMessageAsync(id);
  if (!record.Succeeded()) co_return Result::Failure(record.Error());
  if (record->summary.from.session != session || record->summary.delivery != kit::DeliveryState::Queued)
    co_return Result::Failure({kit::ErrorCode::Conflict, "The request is no longer queued."});
  auto removed = co_await service.WithdrawMessageAsync(kit::NewCommandId(), id);
  if (!removed.Succeeded()) co_return Result::Failure(removed.Error());
  co_return Result::Success();
}
} // namespace

void AgentAppState::WithdrawRequest(kit::CollaborationMessageId id) {
  if (busy || phase.Get() != Phase::Ready || !Collaborative()) return;
  ChangeRequest(Withdraw(runtime_->Collaboration(), active.Get(), id));
}

void AgentAppState::DecideRequest(kit::CollaborationMessageId id, bool accept) {
  if (busy || phase.Get() != Phase::Ready || !Collaborative()) return;
  const auto& model = presets_.at(*current_preset_).model;
  if (accept && (Disabled(model) || MissingKey() || !next->model || next->model->id != model)) {
    error = kit::AgentError{kit::ErrorCode::PermissionDenied, "Restore the receiving model first."};
    return;
  }
  ChangeRequest(exchange_->Decide(runtime_->Collaboration(), id, active.Get(), accept));
}

} // namespace ariamist
