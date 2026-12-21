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
} // namespace ariamist
