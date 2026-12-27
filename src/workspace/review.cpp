#include "workspace/access.h"
#include "workspace/arguments.h"

#if ARIAMIST_DESKTOP
#include <huxerui/desktopupdater.h>
#endif
#include <huxerui/resource.h>
#include <algorithm>
#include <charconv>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using workspace::Json;
const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "Review access is unavailable or revoked."};
const auto stale = kit::AgentError{kit::ErrorCode::Conflict, "Open the latest edit and check the file before continuing."};

kit::ArtifactId FileId(const FileReceipt& edit) {
  const auto key = edit.session + "\n" + edit.workspace + "\n" + edit.path;
#if ARIAMIST_DESKTOP
  return {"edit-" + huxerui::desktopupdater::ComputeSha256Hex(std::as_bytes(std::span(key)))};
#else
  return {}; // No local edit tools.
#endif
}

std::string Type(std::string_view path) {
  if (path.ends_with(".csv") || path.ends_with(".tsv") || path.ends_with(".log")) return "ariamist.report";
  if (path.ends_with(".md") || path.ends_with(".txt") || path.ends_with(".rst")) return "ariamist.document";
  return "ariamist.diff";
}

kit::Revision Version(const FileReceipt& edit) {
  kit::Revision version{};
  const auto end = edit.output.data() + edit.output.size();
  const auto [ptr, ec] = std::from_chars(edit.output.data(), end, version);
  return ec == std::errc{} && ptr == end ? version : 0;
}

std::string Whole(const FileReceipt& edit) {
  return edit.removed + "\n" + edit.inserted;
}
} // namespace

kit::Async<void> WorkspaceAccess::VersionEdit(FileReceipt& edit) {
  using Result = kit::AgentResult<void>;
  auto runtime = runtime_.lock();
  if (!runtime) co_return Result::Failure(denied);
  const auto id = FileId(edit);
  auto chat = co_await runtime->Sessions().OpenAsync({edit.session});
  if (!chat.Succeeded()) co_return Result::Failure(chat.Error());
  auto snapshot = chat.Value()->Snapshot();
  if (!snapshot || !HasGrant(snapshot->summary.id, {edit.workspace})) co_return Result::Failure(denied);
  kit::Revision latest = 0;
  for (const auto& ref : snapshot->artifacts)
    if (ref.id == id) latest = std::max(latest, ref.version);
  // Bind the stored hunk to the exact version that AgentKit is about to publish.
  edit.output = std::to_string(latest + 1);
  co_return Result::Success();
}

void WorkspaceAccess::PublishEdit(kit::ToolExecutionResult& result, const FileReceipt& edit) {
  const auto version = Version(edit);
  if (!version) return; // Pre-review receipts remain valid for undo.
  kit::ArtifactDraft draft{.id = FileId(edit), .type = Type(edit.path), .name = edit.path,
      .storage_handle = edit.call, .size_bytes = Whole(edit).size(),
      .parts = {{{"before"}, "Before"}, {{"after"}, "After"}},
      .dependencies = {{{}, {*result.effects.front().before}}}};
  if (version > 1) draft.expected_latest = version - 1;
  result.new_artifacts.push_back(std::move(draft));
}

kit::Async<FileReceipt> WorkspaceAccess::LoadEdit(kit::ArtifactResolveRequest request) {
  using Result = kit::AgentResult<FileReceipt>;
  if (!journal_.find || request.actor.principal.value != "local-user" ||
      !request.artifact.id.value.starts_with("edit-")) co_return Result::Failure(denied);
  auto record = co_await journal_.find(request.storage_handle);
  if (!record.Succeeded()) co_return Result::Failure(record.Error());
  if (!record.Value()) co_return Result::Failure(stale);
  auto& edit = *record.Value();
  const SessionId session{edit.session};
  if (edit.operation != "edit" || edit.call != request.storage_handle ||
      FileId(edit) != request.artifact.id || Version(edit) != request.artifact.version ||
      (request.actor.session && request.actor.session != session) || !grants_.contains(session) ||
      !Granted(session, {edit.workspace}, grants_.at(session).model)) co_return Result::Failure(denied);
  co_return Result::Success(std::move(edit));
}

kit::ArtifactStore WorkspaceAccess::Artifacts(kit::ArtifactStore fallback) {
  if (!backend_.replace || !journal_.find) return fallback;
  const auto self = shared_from_this();
  fallback.preview = [self, other = std::move(fallback.preview)](kit::ArtifactResolveRequest request)
      -> kit::Async<kit::ArtifactPreview> {
    using Result = kit::AgentResult<kit::ArtifactPreview>;
    if (!request.artifact.id.value.starts_with("edit-") && other) co_return co_await other(std::move(request));
    auto loaded = co_await self->LoadEdit(request);
    if (!loaded.Succeeded()) co_return Result::Failure(loaded.Error());
    const auto& edit = loaded.Value();
    co_return Result::Success({.artifact = request.artifact,
        .summary = edit.path + " · v" + std::to_string(request.artifact.version),
        .type = Type(edit.path), .name = edit.path});
  };
  fallback.selection = [self](kit::ArtifactSelectionRequest request) -> kit::Async<std::string> {
    using Result = kit::AgentResult<std::string>;
    auto loaded = co_await self->LoadEdit(std::move(request.resource));
    if (!loaded.Succeeded()) co_return Result::Failure(loaded.Error());
    const auto& edit = loaded.Value();
    std::string text;
    if (request.parts.empty()) text = Whole(edit);
    for (std::size_t i = 0; i < request.parts.size(); ++i) {
      if (i) text += '\n';
      if (request.parts[i].value == "before") text += edit.removed;
      else if (request.parts[i].value == "after") text += edit.inserted;
      else co_return Result::Failure(stale);
      if (text.size() > request.byte_limit) break;
    }
    if (text.size() > request.byte_limit)
      co_return Result::Failure({kit::ErrorCode::BudgetExceeded, "Selection is too large."});
    co_return Result::Success(std::move(text));
  };
  fallback.open = [self, other = std::move(fallback.open)](kit::ArtifactResolveRequest request)
      -> kit::Async<huxerui::AsyncInputStream> {
    using Result = kit::AgentResult<huxerui::AsyncInputStream>;
    if (!request.artifact.id.value.starts_with("edit-") && other) co_return co_await other(std::move(request));
    auto loaded = co_await self->LoadEdit(std::move(request));
    if (!loaded.Succeeded()) co_return Result::Failure(loaded.Error());
    const auto text = Whole(loaded.Value());
    auto asset = huxerui::RawAsset::CopyBytes(std::as_bytes(std::span(text)), "text/plain");
    co_return Result::Success(co_await asset.OpenReadAsync());
  };
  return fallback;
}

kit::Async<void> WorkspaceAccess::PrepareReview(SessionId session, kit::ArtifactRef ref,
                                               std::optional<std::string> replacement) {
  using Result = kit::AgentResult<void>;
  auto runtime = runtime_.lock();
  if (!runtime || !grants_.contains(session) || !ref.id.value.starts_with("edit-"))
    co_return Result::Failure(denied);
  auto nonce = grants_.at(session).nonce;
  auto service = runtime->Artifacts();
  auto record = co_await service.ReadAsync(ref);
  if (!record.Succeeded()) co_return Result::Failure(record.Error());
  if (record->session != session || !record->call || record->dependencies.size() != 1)
    co_return Result::Failure(denied);
  auto loaded = co_await LoadEdit({{.kind = kit::ActionParty::Kind::User, .principal = {"local-user"},
      .session = session}, ref, record->call->value});
  if (!loaded.Succeeded()) co_return Result::Failure(loaded.Error());
  const auto& edit = loaded.Value();
  auto chat = co_await runtime->Sessions().OpenAsync(session);
  auto snapshot = chat.Succeeded() ? chat.Value()->Snapshot() : nullptr;
  if (!snapshot || snapshot->summary.active_run || pending_.contains(session) ||
      std::ranges::any_of(snapshot->artifacts, [&](const auto& item) {
        return item.id == ref.id && item.version > ref.version;
      })) co_return Result::Failure(stale);
  if (!grants_.contains(session) || grants_.at(session).nonce != nonce) co_return Result::Failure(denied);
  const kit::ResourceRef current{{edit.workspace + "/" + edit.path}, edit.after};
  const kit::TargetBaseline target{current.id, current};
  const auto command = kit::NewCommandId();
  pending_.emplace(session, ReviewIntent{command, *record->call, nonce, {edit.workspace}, edit.path, std::move(replacement)});
  // The transient replacement only exists until AgentKit has frozen the approval plan.
  if (pending_.at(session).replacement) {
    kit::ReworkRequest request{.session = session, .baseline = ref, .targets = {target},
        .replacements = {{record->dependencies.front().input, {current}}}, .accept_whole_artifact_scope = true};
    auto accepted = co_await service.PrepareReworkAsync(command, std::move(request));
    pending_.erase(session);
    if (!accepted.Succeeded()) co_return Result::Failure(accepted.Error());
  } else {
    kit::RevertRequest request{session, *record->call, {target}};
    auto accepted = co_await service.PrepareRevertAsync(command, std::move(request));
    pending_.erase(session);
    if (!accepted.Succeeded()) co_return Result::Failure(accepted.Error());
  }
  co_return Result::Success();
}

kit::AccessDecision WorkspaceAccess::CheckReview(const kit::PolicyRequest& request) {
  using enum kit::AccessDecision;
  if (!request.target.session || request.actor.kind != kit::ActionParty::Kind::User ||
      request.actor.principal.value != "local-user" || !grants_.contains(*request.target.session)) return Deny;
  const auto& session = *request.target.session;
  const auto& grant = grants_.at(session);
  if (!Anchored(session, request.workspace, grant.model)) return Deny;
  if (request.capability == kit::Capability::ReadArtifact || request.capability == kit::Capability::ReadContext)
    return Allow;
  if (!request.agent) return Deny;
  if (request.agent->id != Assistant() && request.agent->id.value != "ariamist.assistant") {
    const auto entry = presets_.find(request.agent->id);
    if (entry == presets_.end() || entry->second.ref != request.agent ||
        std::ranges::find(entry->second.tools, kit::ToolId{"edit_file"}) == entry->second.tools.end()) return Deny;
  }
  if (request.capability == kit::Capability::RevertChange || request.capability == kit::Capability::ReworkArtifact)
    return Allow;
  if (!request.invocation || !request.tool || request.tool->version != 1 || request.tool->catalog) return Deny;
  const auto& invocation = *request.invocation;
  if (invocation.session != session || invocation.workspace != grant.anchor ||
      invocation.tool != *request.tool || invocation.effect != kit::ToolEffect::WriteResource ||
      invocation.actor.kind != kit::ActionParty::Kind::User || invocation.actor.principal != request.actor.principal ||
      invocation.prepared_targets.size() != 1 || !invocation.prepared_targets.front().expected) return Deny;
  if (request.capability == kit::Capability::PrepareTool && invocation.phase == kit::ToolAccessPhase::Prepare) {
    const auto* command = std::get_if<std::string>(&invocation.arguments.value);
    auto found = pending_.find(session);
    if (found != pending_.end() && command && found->second.command.value == *command) {
      auto& intent = found->second;
      if (intent.nonce != grant.nonce || (intent.replacement.has_value() != (request.tool->id.value == "agentkit/rework-write")) ||
          invocation.prepared_targets.front().target.value != intent.workspace.value + "/" + intent.path) return Deny;
      intent.run = invocation.run;
      intent.call = invocation.call;
      reading_.try_emplace(invocation.run, grant.nonce);
    }
    return Permitted(session, invocation.run, grant.nonce) ? Allow : Deny;
  }
  return request.capability == kit::Capability::ExecuteTool && request.plan &&
         invocation.phase == kit::ToolAccessPhase::Execute && Permitted(session, invocation.run, grant.nonce)
      ? RequireConfirmation : Deny;
}

kit::Async<kit::PreparedChange> WorkspaceAccess::ReviewPlan(kit::ChangePrepareContext context, SessionId session,
                                                          kit::ToolCallId original, bool rework) {
  using Result = kit::AgentResult<kit::PreparedChange>;
  if (!pending_.contains(session)) co_return Result::Failure(denied);
  auto intent = pending_.at(session);
  if (intent.call != context.access.call || original != intent.original || rework != intent.replacement.has_value() ||
      !Permitted(session, intent.run, intent.nonce)) co_return Result::Failure(denied);
  context.access.actor.session = session;
  context.access.actor.run = intent.run;
  auto tool = EditFile(true, std::move(intent.replacement));
  auto selected = grants_.at(session);
  selected.workspace = intent.workspace;
  if (selected.Alias().empty()) co_return Result::Failure(denied);
  kit::ToolRequest request{tool.id, Json{Json::Object{
      {"folder", Json{selected.Alias()}}, {"include_hidden", Json{true}},
      {"path", Json{intent.path}}, {"call_id", Json{original.value}}}}};
  co_return co_await tool.prepare(std::move(context.access), std::move(request));
}

kit::ChangeAdapters WorkspaceAccess::Changes() {
  if (!backend_.replace || !journal_.find || !journal_.save) return {};
  auto self = shared_from_this();
  auto execute = EditFile(true).execute;
  return {
      .prepare_rework = [self](kit::ChangePrepareContext context, kit::ReworkRequest request)
          -> kit::Async<kit::PreparedChange> {
        if (!context.artifact || !context.artifact->call || context.artifact->metadata.ref != request.baseline)
          co_return kit::AgentResult<kit::PreparedChange>::Failure(denied);
        auto original = *context.artifact->call;
        co_return co_await self->ReviewPlan(std::move(context), request.session, original, true);
      },
      .execute_rework = execute,
      .prepare_revert = [self](kit::ChangePrepareContext context, kit::RevertRequest request) {
        return self->ReviewPlan(std::move(context), request.session, request.original_call, false);
      },
      .execute_revert = std::move(execute),
  };
}

huxerui::Task<std::pair<int, int>> WorkspaceAccess::RevertEdits(
    SessionId session, Model model, std::vector<kit::ToolCallId> calls) {
  int reverted = 0;
  int failed = 0;
  if (!backend_.snapshot || !backend_.replace || !journal_.find || !HasGrant(session)) {
    co_return std::pair{0, static_cast<int>(calls.size())};
  }
  for (auto it = calls.rbegin(); it != calls.rend(); ++it) {
    auto found = co_await journal_.find(it->value);
    if (!found.Succeeded() || !found.Value()) {
      ++failed;
      continue;
    }
    const auto& original = *found.Value();
    const WorkspaceId wid{original.workspace};
    if (original.operation != "edit" || original.session != session.value ||
        original.offset < 0 || !Granted(session, wid, model) || !directories_.contains(wid)) {
      ++failed;
      continue;
    }
    const auto directory = directories_.at(wid);
    const auto token = grants_.at(session).revocation.get_token();
    auto file = co_await huxerui::RunWorker(backend_.snapshot, directory, original.path, token);
    const auto offset = static_cast<std::size_t>(original.offset);
    if (!file || file->version != original.after ||
        offset > file->text.size() ||
        file->text.compare(offset, original.inserted.size(), original.inserted) != 0) {
      ++failed;
      continue;
    }
    std::string next = file->text;
    next.replace(offset, original.inserted.size(), original.removed);
    auto replaced = co_await huxerui::RunWorker(
        backend_.replace, directory,
        Replacement{original.path, original.after, std::move(next), token}, token);
    if (replaced.Succeeded()) ++reverted;
    else ++failed;
  }
  co_return std::pair{reverted, failed};
}
} // namespace ariamist
