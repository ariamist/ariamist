#include "workspace/access.h"
#include "workspace/arguments.h"

#include <algorithm>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using namespace workspace;

const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "Edit access is unavailable or revoked."};
const auto changed = kit::AgentError{kit::ErrorCode::Conflict, "The file changed. Read it again and request a new preview."};

kit::ResourceId Target(std::string_view workspace, std::string_view path) {
  return {std::string(workspace) + "/" + std::string(path)};
}

kit::ToolExecutionResult Confirmed(const FileReceipt& edit, std::string alias = {}) {
  const auto resource = Target(edit.workspace, edit.path);
  kit::ResourceEffect effect{.resource = resource, .state = kit::ResourceEffectState::Applied,
      .before = kit::ResourceRef{resource, edit.before}, .after = kit::ResourceRef{resource, edit.after},
      .undo = kit::UndoRef{edit.call, kit::UndoSupport::Compensate}};
  if (alias.empty()) alias = edit.workspace;
  Json value{Json::Object{{"folder", Json{alias}}, {"version", Json{edit.after}}, {"path", Json{edit.path}}, {"call_id", Json{edit.call}}, {"applied", Json{true}}}};
  return {.outcome = kit::ToolOutcome::Succeeded, .model_value = std::move(value),
          .blocks = {{{}, kit::TextBlock{"Applied " + alias + "/" + edit.path + " · " + edit.after + " · " + edit.call, false}}},
          .effects = {std::move(effect)}};
}

std::string Hunk(std::string_view text, std::string_view marker) {
  std::string output(marker);
  for (char ch : text) {
    if (ch == '\\') output += "\\\\";
    else if (ch == '\r') output += "\\r";
    else if (ch == '\t') output += "\\t";
    else if (ch == '\n') { output += '\n'; output += marker; }
    else output += ch;
  }
  return output;
}
} // namespace

kit::ToolResourceResolver WorkspaceAccess::Resources() {
  return [self = shared_from_this()](kit::ToolInvocation invocation) -> kit::Async<std::vector<kit::ResourceAccess>> {
    using Result = kit::AgentResult<std::vector<kit::ResourceAccess>>;
    if (invocation.effect == kit::ToolEffect::Read) co_return Result::Success({});
    auto path = Field(invocation.arguments, "path");
    auto root = self->Resolve(invocation.session, Field(invocation.arguments, "folder"));
    if (invocation.tool.id.value == "agentkit/revert" || invocation.tool.id.value == "agentkit/rework-write") {
      if (invocation.prepared_targets.size() != 1 || !self->HasGrant(invocation.session)) co_return Result::Failure(denied);
      const auto& target = invocation.prepared_targets.front().target.value;
      const auto slash = target.find('/');
      if (slash == std::string::npos) co_return Result::Failure(denied);
      root = self->grants_.at(invocation.session);
      root->workspace = WorkspaceId{target.substr(0, slash)};
      if (!self->Granted(invocation.session, root->workspace, root->model)) co_return Result::Failure(denied);
      path = target.substr(slash + 1);
    }
    if (!root || !self->backend_.snapshot || !ValidPath(path) ||
        !self->reading_.contains(invocation.run)) co_return Result::Failure(denied);
    auto nonce = self->reading_.at(invocation.run);
    if (nonce.empty()) co_return Result::Failure(changed);
    if (!self->Permitted(invocation.session, invocation.run, nonce) ||
        root->anchor != invocation.workspace)
      co_return Result::Failure(denied);
    if (invocation.phase == kit::ToolAccessPhase::Execute) {
      const bool review = invocation.tool.id.value == "agentkit/revert" || invocation.tool.id.value == "agentkit/rework-write";
      if (!(co_await self->CheckRules(invocation.session, invocation.run, *root, invocation.call.value, path, true, review)))
        co_return Result::Failure({kit::ErrorCode::Conflict, "Workspace rules changed. Request a fresh preview."});
    }
    auto directory = self->directories_.at(root->workspace);
    auto stop = self->grants_.at(invocation.session).revocation.get_token();
    if (invocation.tool.id.value == "run_command") {
      if (!self->process_ || !self->process_()) co_return Result::Failure(denied);
      const auto command = Field(invocation.arguments, "command");
      if (command == "mkdir") {
        if (path.contains('/') || !(co_await huxerui::RunWorker(self->backend_.absent, directory, path)))
          co_return Result::Failure(changed);
        const auto mode = invocation.phase == kit::ToolAccessPhase::Prepare ? kit::ResourceAccessMode::Read :
                                                                            kit::ResourceAccessMode::Write;
        co_return Result::Success({{Target(root->workspace.value, path), std::nullopt, mode}});
      }
      if (command != "wc_lines") co_return Result::Failure(denied);
      if (invocation.phase == kit::ToolAccessPhase::Execute) co_return Result::Success({});
    }
    auto file = co_await huxerui::RunWorker(self->backend_.snapshot, directory, path, stop);
    if (!file || !self->Permitted(invocation.session, invocation.run, nonce)) co_return Result::Failure(denied);
    const auto id = Target(root->workspace.value, path);
    const auto mode = invocation.phase == kit::ToolAccessPhase::Prepare ? kit::ResourceAccessMode::Read :
                                                                        kit::ResourceAccessMode::Write;
    co_return Result::Success({{id, kit::ResourceRef{id, file->version}, mode}});
  };
}

kit::ToolDefinition WorkspaceAccess::EditFile(bool revert, std::optional<std::string> replacement) {
  return {
      .id = {revert ? "revert_edit" : "edit_file"}, .version = 1,
      .description = revert ? "Request approval to reverse a prior edit_file using its relative path and returned call_id."
          : "Request approval to replace exactly one unique old_text with new_text in an existing UTF-8 file. "
            "Each hunk is at most 4096 bytes. Supply the relative path. On conflict, reread before proposing again.",
      .input_schema = revert ? Fields({"path", "call_id"}) : Fields({"path", "old_text", "new_text"}),
      .effect = kit::ToolEffect::WriteResource,
      .prepare = [self = shared_from_this(), revert, replacement = std::move(replacement)](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        if (!context.actor.session || !context.actor.run || context.readable.size() != 1 ||
            !self->grants_.contains(*context.actor.session)) co_return Result::Failure(denied);
        const auto session = *context.actor.session;
        const auto run = *context.actor.run;
        auto selected = self->Resolve(session, Field(request.arguments, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        const auto path = Field(request.arguments, "path");
        if (!(co_await self->CheckRules(session, run, grant, context.call.value, path, false, self->pending_.contains(session))))
          co_return Result::Failure({kit::ErrorCode::Conflict, "Workspace rules changed or unavailable. Request a fresh preview."});
        const auto id = Target(grant.workspace.value, path);
        const auto& current = context.readable.front().current;
        if (!ValidPath(path) || !current || current->id != id || !self->Permitted(session, run, grant.nonce))
          co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        auto file = co_await huxerui::RunWorker(self->backend_.snapshot, directory, path, context.stop);
        if (!file || file->version != current->version) co_return Result::Failure(changed);
        auto old_text = Field(request.arguments, "old_text");
        auto new_text = Field(request.arguments, "new_text");
        std::size_t offset;
        if (revert) {
          auto receipt = co_await self->journal_.find(Field(request.arguments, "call_id"));
          if (!receipt.Succeeded() || !receipt.Value()) co_return Result::Failure(denied);
          const auto& original = *receipt.Value();
          if (original.operation != "edit" || original.path != path || original.session != session.value || original.workspace != grant.workspace.value)
            co_return Result::Failure(denied);
          if (original.after != file->version || original.offset < 0) co_return Result::Failure(changed);
          offset = original.offset;
          old_text = original.inserted;
          new_text = replacement.value_or(original.removed);
        } else {
          offset = file->text.find(old_text);
          if (old_text.empty() || offset == std::string::npos || file->text.find(old_text, offset + 1) != std::string::npos)
            co_return Result::Failure({kit::ErrorCode::InvalidArgument, "The old text must match exactly once."});
        }
        if (offset > file->text.size() || file->text.compare(offset, old_text.size(), old_text) != 0)
          co_return Result::Failure(changed);
        if (old_text == new_text || old_text.size() > 4096 || new_text.size() > 4096 ||
            !Previewable(old_text, true) || !Previewable(new_text, true) ||
            file->text.size() - old_text.size() + new_text.size() > 65536 || !self->Permitted(session, run, grant.nonce))
          co_return Result::Failure(denied);
        const auto line = 1 + std::count(file->text.begin(), file->text.begin() + offset, '\n');
        auto summary = grant.Alias() + " · " + current->version + "\n" + directory.path + "/" + path + " · line " + std::to_string(line) + "\n" +
                       Hunk(old_text, "− ") + "\n" + Hunk(new_text, "+ ");
        Json plan{Json::Object{{"session", Json{session.value}}, {"run", Json{run.value}}, {"grant", Json{grant.nonce}}, {"folder", Json{grant.Alias()}},
            {"path", Json{path}}, {"old", Json{old_text}}, {"new", Json{new_text}},
            {"offset", Json{static_cast<std::int64_t>(offset)}}}};
        co_return Result::Success({.preview = {.title = replacement ? "Ariamist · Rework edit" :
                                               revert ? "Ariamist · Revert edit" : "Ariamist · Replace text",
                                               .summary = std::move(summary)},
            .targets = {{id, current}}, .execution_data = std::move(plan), .undo_support = kit::UndoSupport::Compensate});
      },
      .execute = [self = shared_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const SessionId session{Field(plan, "session")};
        const kit::RunId run{Field(plan, "run")};
        const auto nonce = Field(plan, "grant");
        const auto path = Field(plan, "path");
        const auto resources = context.Resources();
        const bool review = call.tool.id.value == "agentkit/revert" || call.tool.id.value == "agentkit/rework-write";
        if (!self->Permitted(session, run, nonce) || context.CallId() != call.call ||
            !ValidPath(path) || (!review && Field(call.request.arguments, "path") != path) || resources.size() != 1 ||
            resources.front().mode != kit::ResourceAccessMode::Write || !resources.front().current ||
            call.change.targets.size() != 1 || call.change.targets.front().expected != resources.front().current)
          co_return Result::Failure(denied);
        auto selected = self->Resolve(session, Field(plan, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        if (!(co_await self->CheckRules(session, run, grant, call.call.value, path, true, review)))
          co_return Result::Success({.outcome = kit::ToolOutcome::Failed,
              .reason = kit::AgentError{kit::ErrorCode::Conflict, "Workspace rules changed. Request a fresh preview."}});
        self->plans_.erase({run, call.call.value});
        const auto current = *resources.front().current;
        if (current.id != Target(grant.workspace.value, path)) co_return Result::Failure(denied);
        const auto* fields = std::get_if<Json::Object>(&plan.value);
        if (!fields || !fields->contains("offset")) co_return Result::Failure(denied);
        auto offset = std::get_if<std::int64_t>(&fields->at("offset").value);
        if (!offset || *offset < 0) co_return Result::Failure(denied);
        auto edit = FileReceipt{call.call.value, session.value, grant.workspace.value, path, current.version, "",
                                Field(plan, "old"), Field(plan, "new"), *offset};
        auto prior = co_await self->journal_.find(edit.call);
        if (!prior.Succeeded() || prior.Value() || !self->Permitted(session, run, nonce))
          co_return Result::Failure(denied);
        auto versioned = co_await self->VersionEdit(edit);
        if (!versioned.Succeeded()) co_return Result::Failure(versioned.Error());
        if (!self->Permitted(session, run, nonce)) co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        auto file = co_await huxerui::RunWorker(self->backend_.snapshot, directory, path, context.StopToken());
        const auto start = static_cast<std::size_t>(*offset);
        if (!file || file->version != current.version || start > file->text.size() ||
            file->text.compare(start, edit.removed.size(), edit.removed) != 0) co_return Result::Failure(changed);
        if (!self->Permitted(session, run, nonce)) co_return Result::Failure(denied);
        file->text.replace(start, edit.removed.size(), edit.inserted);
        Replacement patch{path, current.version, std::move(file->text), grant.revocation.get_token()};
        auto result = co_await huxerui::RunWorker(self->backend_.replace, directory, std::move(patch), context.StopToken());
        if (!result.Succeeded()) {
          if (result.Error().code == kit::ErrorCode::ResultUnknown)
            co_return Result::Success({.outcome = kit::ToolOutcome::ResultUnknown, .reason = result.Error()});
          co_return Result::Failure(result.Error());
        }
        edit.after = std::move(result).Value();
        auto saved = co_await self->journal_.save(edit);
        auto observed = Confirmed(edit, grant.Alias());
        if (saved.Succeeded()) {
          PublishEdit(observed, edit);
        } else {
          observed.effects.front().undo.reset();
          observed.blocks.push_back({{}, kit::TextBlock{"Edit applied. No undo record was saved.", false}});
        }
        co_return Result::Success(std::move(observed));
      },
      .lookup_result = [self = shared_from_this()](kit::ToolCallId call) -> kit::Async<std::optional<kit::ToolExecutionResult>> {
        using Result = kit::AgentResult<std::optional<kit::ToolExecutionResult>>;
        auto receipt = co_await self->journal_.find(call.value);
        if (!receipt.Succeeded()) co_return Result::Failure(receipt.Error());
        if (!receipt.Value() || receipt.Value()->operation != "edit") co_return Result::Success({});
        // Recovery accepts only evidence of the issued effect, never new publications.
        co_return Result::Success(Confirmed(*receipt.Value()));
      },
  };
}

} // namespace ariamist
