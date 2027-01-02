#include "storage/diagnostics.h"
#include "agent/runtime.h"
#include <algorithm>
#if ARIAMIST_USE_MODULES
import ariamist.workspace;
#else
#include "workspace/access.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
const kit::AgentError denied{kit::ErrorCode::PermissionDenied, "Reauthorize this workspace to review the edit."};
const kit::AgentError missing{kit::ErrorCode::NotFound, "The approved edit is unavailable."};
}

kit::Async<EditReview> AgentAppState::ReadReview(kit::ArtifactRef ref) {
  using Result = kit::AgentResult<EditReview>;
  const auto folder = Folder();
  const auto chat = conversation.Get();
  if (!runtime_ || !folder || !folder->granted || !chat || !ref.id.value.starts_with("edit-"))
    co_return Result::Failure(denied);
  auto artifacts = runtime_->Artifacts();
  auto record = co_await artifacts.ReadAsync(ref);
  if (!record.Succeeded()) co_return Result::Failure(record.Error());
  if (record->session != folder->session || !record->call) co_return Result::Failure(denied);
  auto stream = co_await artifacts.OpenAsync(ref);
  if (!stream.Succeeded()) co_return Result::Failure(stream.Error());
  std::string text;
  for (;;) {
    auto chunk = co_await stream->ReadAsync(8193);
    if (!chunk.Succeeded() || text.size() + chunk->size() > 8193) co_return Result::Failure(missing);
    if (chunk->empty()) break;
    text.append(reinterpret_cast<const char*>(chunk->data()), chunk->size());
  }
  kit::SourceSlice source{ref, {{"before"}}};
  auto removed = co_await chat->ReadSelectionAsync(std::move(source));
  // Undoing a deletion reinserts a fragment at an empty baseline. AgentKit
  // treats an empty part as unselectable, so validate against the other part.
  if (!removed.Succeeded() && removed.Error().code == kit::ErrorCode::Unsupported && text.starts_with("\n")) {
    kit::SourceSlice after{ref, {{"after"}}};
    auto restored = co_await chat->ReadSelectionAsync(std::move(after));
    if (!restored.Succeeded() || restored.Value() != text.substr(1)) co_return Result::Failure(missing);
    removed = kit::AgentResult<std::string>::Success({});
  }
  if (!removed.Succeeded()) co_return Result::Failure(removed.Error());
  if (!text.starts_with(removed.Value() + "\n")) co_return Result::Failure(missing);
  auto current = Folder();
  if (!current || !current->granted || current->model != folder->model || current->session != folder->session ||
      chat != conversation.Get()) co_return Result::Failure(denied);
  auto snapshot = chat->Snapshot();
  if (!snapshot) co_return Result::Failure(denied);
  const auto tool = std::ranges::find(snapshot->tools, *record->call, &kit::ToolCallSnapshot::id);
  if (tool == snapshot->tools.end() || tool->run != record->run || !tool->plan ||
      tool->state != kit::ToolCallState::Succeeded || tool->effects.size() != 1 ||
      !tool->effects.front().before || !tool->effects.front().after ||
      std::ranges::find(tool->artifacts, ref) == tool->artifacts.end()) co_return Result::Failure(missing);
  for (const auto& item : snapshot->interactions) {
    const auto* approval = std::get_if<kit::ToolApproval>(&item.body);
    if (!approval || approval->call != tool->id || approval->plan != tool->plan ||
        item.run != record->run || item.state != kit::InteractionState::Approved) continue;
    const bool latest = std::ranges::none_of(snapshot->artifacts, [&](const auto& version) {
      return version.id == ref.id && version.version > ref.version;
    });
    auto inserted = text.substr(removed->size() + 1);
    co_return Result::Success({std::move(record).Value(), item.id, approval->plan, tool->reverts,
        tool->effects.front().before->version, tool->effects.front().after->version,
        std::move(removed).Value(), std::move(inserted), latest});
  }
  co_return Result::Failure(missing);
}

kit::Async<void> AgentAppState::PrepareReview(kit::ArtifactRef ref, std::optional<std::string> replacement) {
  auto folder = Folder();
  if (!folder || !folder->granted || !folders_ || busy)
    co_return kit::AgentResult<void>::Failure(denied);
  auto folders = folders_;
  co_return co_await folders->PrepareReview(folder->session, std::move(ref), std::move(replacement));
}

namespace {

std::string MessagePlainText(const kit::Message& message) {
  std::string out;
  for (const auto& block : message.blocks) {
    if (const auto* text = std::get_if<kit::TextBlock>(&block.body)) {
      if (!out.empty() && !text->text.empty()) out += "\n";
      out += text->text;
    }
  }
  return out;
}

std::vector<kit::ToolCallId> CollectRevertibleEdits(
    const kit::SessionSnapshot& snapshot, const kit::Message& message) {
  std::vector<kit::ToolCallId> result;
  for (const auto& tool : snapshot.tools) {
    // Receipts outlive a rewind. AgentKit clears the output reference for
    // calls whose messages are no longer part of the transcript.
    if (!tool.output_message || !tool.registered_sequence || *tool.registered_sequence <= message.sequence ||
        tool.state != kit::ToolCallState::Succeeded) continue;
    if (tool.effects.size() == 1 && tool.effects.front().undo.has_value()) {
      result.push_back(tool.id);
    }
  }
  return result;
}

} // namespace

std::vector<kit::ToolCallId> AgentAppState::RevertibleEditsFrom(const kit::Message& message) const {
  const auto chat = conversation.Get();
  const auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot) return {};
  return CollectRevertibleEdits(*snapshot, message);
}

void AgentAppState::ForkFrom(kit::MessageRef ref, kit::Sequence sequence) {
  if (busy || phase.Get() != Phase::Ready || !runtime_) return;
  const auto chat = conversation.Get();
  const auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot) return;
  const auto source_session = snapshot->summary.id;
#if ARIAMIST_DESKTOP
  diagnostics::Action("fork", source_session.value, sequence);
#endif
  const auto project = projects_.Of(source_session.value).project;
  const auto agent = snapshot->summary.agent.id;
  const auto workspace = snapshot->summary.workspace;
  busy = true;
  error = std::nullopt;
  tasks_.Launch([self = shared_from_this(), source_session, ref, sequence, project, agent, workspace]()
      -> huxerui::Task<void> {
    kit::ForkSessionRequest request{
        .from = kit::HistoryBoundary{source_session, ref.message, sequence},
        .options = {.agent = agent,
                    .retention = self->profile_ ? kit::SessionRetention::Stored : kit::SessionRetention::Ephemeral},
    };
    if (workspace) request.workspace = kit::WorkspaceChoice{kit::WorkspaceChoice::Kind::Existing, *workspace};
    auto forked = co_await self->runtime_->Sessions().ForkAsync(kit::NewCommandId(), std::move(request));
    if (!forked.Succeeded()) {
      self->error = forked.Error();
      self->FinishOperation();
      co_return;
    }
    const auto* created = std::get_if<kit::SessionCreated>(&forked.Value().outcome);
    if (!created) {
      self->error = kit::AgentError{.code = kit::ErrorCode::InvalidState, .message = "Fork is awaiting approval.",
                                    .provider_code = "awaiting_approval"};
      self->FinishOperation();
      co_return;
    }
    if (workspace || !project.empty()) {
      auto tree = self->projects_;
      auto target_project = project;
      if (target_project.empty() && workspace) {
        auto dir = self->folders_->Lookup(*workspace);
        auto path = dir ? dir->path : workspace->value;
        target_project = tree.ForFolder(workspace->value, path.substr(path.find_last_of("/\\") + 1));
      }
      tree.Assign(created->session.value, target_project, workspace ? workspace->value : "");
      auto saved = co_await self->StoreProjects(std::move(tree));
      if (!saved.Succeeded()) self->error = saved.Error();
    }
    auto opened = co_await self->OpenAsync(created->session, source_session.value);
    if (!opened.Succeeded()) self->error = opened.Error();
    else if (self->phase.Get() == Phase::Ready && !self->pending_open_) self->conversation = opened.Value();
    self->FinishOperation();
  });
}

void AgentAppState::RewindTo(kit::Message message, bool revert_files,
                             std::function<void(std::string)> restore_draft) {
  if (busy || phase.Get() != Phase::Ready || !runtime_) return;
  const auto chat = conversation.Get();
  const auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.id != active.Get() || message.author != kit::MessageAuthor::User ||
      message.state != kit::MessageState::Complete) return;
  const auto source_session = snapshot->summary.id;
#if ARIAMIST_DESKTOP
  diagnostics::Action("rewind", source_session.value, message.sequence);
#endif
  const auto edits = revert_files ? CollectRevertibleEdits(*snapshot, message) : std::vector<kit::ToolCallId>{};
  busy = true;
  error = std::nullopt;
  rewind_failed_count = std::nullopt;
  tasks_.Launch([self = shared_from_this(), chat, source_session, expected = snapshot->through_sequence,
                 message = std::move(message), edits, model = next->model, restore_draft = std::move(restore_draft)]()
      -> huxerui::Task<void> {
    auto rewound = co_await chat->RewindAsync(message.ref, expected);
    if (!rewound.Succeeded()) {
      self->error = rewound.Error();
      self->FinishOperation();
      co_return;
    }
    if (!edits.empty() && model && self->folders_) {
      const auto [reverted, failed] = co_await self->folders_->RevertEdits(source_session, *model, edits);
      (void)reverted;
      if (failed > 0) self->rewind_failed_count = failed;
    }
    if (self->phase.Get() == Phase::Ready && self->active.Get() == source_session && restore_draft)
      restore_draft(MessagePlainText(message));
    self->FinishOperation();
  });
}
} // namespace ariamist
