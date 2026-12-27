#include "storage/diagnostics.h"
#include "agent/runtime.h"

#include <set>

#if ARIAMIST_USE_MODULES
import ariamist.workspace;
import ariamist.storage;
import ariamist.mcp;
#else
#include "storage/profile.h"
#include "mcp/catalog.h"
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

kit::Async<void> AgentAppState::ObserveDirectoryAsync() {
  kit::SessionFilter filter{.include_archived = true, .include_ephemeral = !profile_};
  auto subscription = co_await runtime_->Sessions().ObserveListAsync(filter, [weak = weak_from_this()](auto page) {
    auto self = weak.lock();
    if (!self || self->phase.Get() == Phase::Closing || self->phase.Get() == Phase::Closed) return;
    if (!page.Succeeded()) {
      self->error = page.Error();
      return;
    }
    // Directory snapshots also arrive on startup, navigation and metadata edits.
    // Only a root run observed in progress may produce a completion.
    for (const auto& row : page.Value()->sessions) {
      if (row.active_run) {
        self->running_sessions_.insert(row.id);
      } else if (self->running_sessions_.erase(row.id) && row.run_state == kit::RunState::Succeeded &&
                 !row.queued_inputs && self->phase.Get() == Phase::Ready && self->on_task_completed &&
                 self->Preference("task_notifications") == "on") {
        self->on_task_completed();
      }
    }
    if (self->directory_limit_ > 50 || self->refreshing_) {
      self->RefreshDirectory();
    } else {
      self->sessions = page.Value()->sessions;
      self->has_more = page.Value()->next.has_value();
    }
  });
  if (!subscription.Succeeded()) co_return kit::AgentResult<void>::Failure(subscription.Error());
  if (phase.Get() != Phase::Closing) directory_ = std::move(subscription).Value();
  co_return kit::AgentResult<void>::Success();
}

huxerui::Task<bool> AgentAppState::CanRestartAsync() const {
  if (busy || phase.Get() != Phase::Ready || !runtime_) co_return false;
  auto runtime = runtime_;
  kit::SessionFilter filter{.include_archived = true, .include_ephemeral = true};
  std::optional<kit::PageCursor> cursor;
  do {
    auto page = co_await runtime->Sessions().ListAsync(filter, std::move(cursor));
    if (!page.Succeeded() || busy || phase.Get() != Phase::Ready) co_return false;
    for (const auto& row : page.Value().sessions)
      if (row.active_run || row.queued_inputs) co_return false;
    cursor = std::move(page.Value().next);
  } while (cursor);
  co_return true;
}

void AgentAppState::LoadMore() {
  if (phase.Get() != Phase::Ready || !has_more || refreshing_) return;
  directory_limit_ += 50;
  RefreshDirectory();
}

void AgentAppState::RefreshDirectory() {
  if (phase.Get() != Phase::Ready) return;
  dirty_ = true;
  if (refreshing_) return;
  refreshing_ = true;
  tasks_.Launch([self = shared_from_this()] { return self->RefreshDirectoryAsync(); });
}

huxerui::Task<void> AgentAppState::RefreshDirectoryAsync() {
  kit::SessionFilter filter{.include_archived = true, .include_ephemeral = !profile_};
  // Refresh all loaded pages together. Mixing cursors across ordering changes
  // can duplicate a moved session or drop the first row of the following page.
  while (dirty_ && phase.Get() == Phase::Ready) {
    dirty_ = false;
    std::set<kit::SessionId> ids;
    Rows rows;
    std::optional<kit::PageCursor> cursor;
    bool failed = false;
    do {
      auto page = co_await runtime_->Sessions().ListAsync(filter, std::move(cursor));
      if (phase.Get() != Phase::Ready || dirty_) break;
      if (!page.Succeeded()) {
        if (page.Error().code == kit::ErrorCode::CursorExpired) dirty_ = true;
        else error = page.Error();
        failed = true;
        break;
      }
      for (auto& row : page.Value().sessions) {
        if (ids.insert(row.id).second) rows.push_back(std::move(row));
      }
      cursor = std::move(page.Value().next);
    } while (cursor && rows.size() < directory_limit_);
    if (!failed && !dirty_ && phase.Get() == Phase::Ready) {
      sessions = std::move(rows);
      has_more = cursor.has_value();
    }
  }
  refreshing_ = false;
  if (phase.Get() == Phase::Closing && !busy) FinishOperation();
}

void AgentAppState::Update(const kit::SessionSummary& session, kit::SessionMetadataChange change) {
  if (phase.Get() != Phase::Ready || busy) return;
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), id = session.id, expected = session.metadata_revision,
                 change = std::move(change)]() -> huxerui::Task<void> {
    const bool removes = std::holds_alternative<kit::DeleteSession>(change) ||
                         std::holds_alternative<kit::ArchiveSession>(change);
#if ARIAMIST_DESKTOP
    if (removes) diagnostics::Action(std::holds_alternative<kit::DeleteSession>(change) ? "delete" : "archive", id.value);
#endif
    auto result = co_await self->runtime_->Sessions().UpdateMetadataAsync(kit::NewCommandId(), id, expected, change);
    if (removes && result.Succeeded() && self->profile_ && std::holds_alternative<std::monostate>(result.Value().outcome)) {
      self->folders_->Revoke(id);
      const bool deleted = std::holds_alternative<kit::DeleteSession>(change);
      auto revoked = co_await self->mcp_->Revoke(id, {}, deleted);
      if (!revoked.Succeeded()) self->error = revoked.Error();
      if (deleted) {
        if (self->projects_.chats.contains(id.value)) {
          auto tree = self->projects_;
          tree.chats.erase(id.value);
          auto saved = co_await self->StoreProjects(std::move(tree));
          if (!saved.Succeeded()) self->error = saved.Error();
        }
        self->images_->Forget(id);
        auto removed = co_await self->profile_->erase_receipts(id);
        if (!removed.Succeeded()) self->error = removed.Error();
      }
    }
    if (self->phase.Get() == Phase::Ready) {
      if (!result.Succeeded()) {
        self->error = result.Error();
        self->RefreshDirectory();
      } else if (std::holds_alternative<kit::PendingApproval>(result.Value().outcome)) {
        self->error = kit::AgentError{.code = kit::ErrorCode::InvalidState, .message = "Session change is awaiting approval.",
                                      .provider_code = "awaiting_approval"};
      } else if (removes) {
        self->folders_->Revoke(id);
        if (id != self->active.Get()) {
          self->FinishOperation();
          co_return;
        }
        self->conversation = nullptr;
        auto next = co_await self->RestoreAsync();
        if (self->phase.Get() == Phase::Ready && !self->pending_open_) {
          if (next.Succeeded()) self->conversation = next.Value();
          else self->error = next.Error();
        }
      }
    }
    self->FinishOperation();
  });
}

} // namespace ariamist
