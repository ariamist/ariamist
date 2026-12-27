#include "workspace/access.h"
#include "workspace/arguments.h"

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using namespace workspace;
const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "File is outside the authorized scope or unavailable."};

} // namespace

kit::ToolDefinition WorkspaceAccess::ReadFile(bool search) {
  const std::string key = search ? "query" : "path";
  return {
      .id = {search ? "search_files" : "read_file"}, .version = 1,
      .description = search ? "Search authorized UTF-8 files for a literal single-line query (up to 256 bytes). Returns relative paths and first matching line numbers."
                            : "Read one UTF-8 file (64 KiB maximum). Supply a workspace-relative path. Use include_hidden for project dotfiles. Links are excluded.",
      .input_schema = Fields({key}, !search), .effect = kit::ToolEffect::Read, .concurrency = kit::ToolConcurrency::ReadOnly,
      .prepare = [self = shared_from_this(), search, key](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        auto path = Field(request.arguments, key);
        if (!search && !ValidPath(path, IncludeHidden(request.arguments)))
          co_return Result::Failure({kit::ErrorCode::InvalidArgument,
              "Use a relative file path with / separators. Project dotfiles require include_hidden=true."});
        if ((search && (path.empty() || path.size() > 256 || !Previewable(path))) ||
            !context.actor.session || !context.actor.run ||
            !self->grants_.contains(*context.actor.session)) co_return Result::Failure(denied);
        const auto& grant = self->grants_.at(*context.actor.session);
        const auto alias = Field(request.arguments, "folder");
        const bool all = search && alias.empty();
        auto selected = self->Resolve(*context.actor.session, alias);
        if (!all && !selected) co_return Result::Failure(denied);
        std::vector<kit::ToolResourceClaim> claims;
        for (const auto& [name, root] : grant.roots)
          if (all || root == selected->workspace) claims.push_back({{root.value + "/" + path}, kit::ResourceAccessMode::Read});
        Json::Object plan{{"session", Json{context.actor.session->value}}, {"grant", Json{grant.nonce}},
                          {"folder", Json{alias}}, {"run", Json{context.actor.run->value}}, {key, Json{path}}};
        co_return Result::Success({.preview = {.title = search ? "Search files" : "Read file", .summary = path},
            .conflict_keys = std::move(claims),
            .execution_data = Json{std::move(plan)}, .undo_support = kit::UndoSupport::None});
      },
      .execute = [self = shared_from_this(), search, key](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const SessionId session{Field(plan, "session")};
        const kit::RunId run{Field(plan, "run")};
        const auto nonce = Field(plan, "grant");
        const auto path = Field(plan, key);
        auto permitted = [&] { return self->Permitted(session, run, nonce); };
        if (!permitted() || (!search && !ValidPath(path, IncludeHidden(call.request.arguments))) || Field(call.request.arguments, key) != path)
          co_return Result::Failure(denied);
        const auto grant = self->grants_.at(session);
        const auto alias = Field(plan, "folder");
        auto selected = self->Resolve(session, alias);
        if ((!search || !alias.empty()) && !selected) co_return Result::Failure(denied);
        std::string result;
        for (const auto& [name, id] : grant.roots) {
          if (selected && id != selected->workspace) continue;
          if (!permitted() || !self->Granted(session, id, grant.model)) co_return Result::Failure(denied);
          const auto directory = self->directories_.at(id);
          std::optional<std::string> text;
          if (search)
            text = co_await huxerui::RunWorker(self->backend_.search, directory, path, context.StopToken(), grant.revocation.get_token());
          else text = co_await huxerui::RunWorker(self->backend_.read, directory, path, context.StopToken());
          if (context.StopToken().stop_requested()) co_return Result::Success({.outcome = kit::ToolOutcome::Cancelled});
          if (!permitted() || !text) co_return Result::Failure(denied);
          if (!search) self->turns_[run].pending.emplace(name, path);
          if (grant.roots.size() > 1) result += "\n[" + name + "]\n";
          result += *text;
        }
        Json value{Json::Object{{key, Json{path}}, {search ? "matches" : "text", Json{std::move(result)}}}};
        co_return Result::Success({.outcome = kit::ToolOutcome::Succeeded, .model_value = std::move(value)});
      },
  };
}

} // namespace ariamist
