#include "workspace/access.h"
#include "workspace/arguments.h"
#include "workspace/office.h"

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
  kit::ResourceEffect effect{.resource = resource, .state = kit::ResourceEffectState::Applied, .after = kit::ResourceRef{resource, edit.after}};
  if (!edit.before.empty()) effect.before = kit::ResourceRef{resource, edit.before};
  if (edit.operation == "edit") effect.undo = kit::UndoRef{edit.call, kit::UndoSupport::Compensate};
  if (alias.empty()) alias = edit.workspace;
  Json value{Json::Object{{"folder", Json{alias}}, {"version", Json{edit.after}}, {"path", Json{edit.path}}, {"call_id", Json{edit.call}}, {"applied", Json{true}}}};
  const auto text = edit.operation == "create"
      ? "Created " + alias + "/" + edit.path
      : "Applied " + alias + "/" + edit.path + " · " + edit.after + " · " + edit.call;
  return {.outcome = kit::ToolOutcome::Succeeded, .model_value = std::move(value),
          .blocks = {{{}, kit::TextBlock{text, false}}}, .effects = {std::move(effect)}};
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

struct HunkRequest {
  std::string old_text;
  std::string new_text;
};

bool ReadHunks(const Json& arguments, std::vector<HunkRequest>& hunks) {
  const auto* fields = std::get_if<Json::Object>(&arguments.value);
  if (!fields) return false;
  auto edits = fields->find("edits");
  if (edits == fields->end()) {
    auto old_text = Field(arguments, "old_text");
    auto new_text = Field(arguments, "new_text");
    if (old_text.empty()) return false;
    hunks.push_back({std::move(old_text), std::move(new_text)});
    return true;
  }
  const auto* list = std::get_if<Json::Array>(&edits->second.value);
  if (!list || list->empty() || list->size() > 64) return false;
  for (const auto& item : *list) {
    if (!std::holds_alternative<Json::Object>(item.value)) return false;
    auto old_text = Field(item, "old_text");
    auto new_text = Field(item, "new_text");
    if (old_text.empty()) return false;
    hunks.push_back({std::move(old_text), std::move(new_text)});
  }
  return true;
}

Json StringSchema() {
  return Json{Json::Object{{"type", Json{std::string("string")}}}};
}

kit::JsonSchema EditSchema() {
  Json::Object properties;
  properties.emplace("folder", Json{Json::Object{{"type", Json{std::string("string")}},
      {"description", Json{std::string("Authorized folder alias. Required for multiple roots except search across all.")}}}});
  properties.emplace("path", StringSchema());
  AddHiddenOption(properties);
  properties.emplace("old_text", StringSchema());
  properties.emplace("new_text", StringSchema());
  Json::Object item_properties;
  item_properties.emplace("old_text", StringSchema());
  item_properties.emplace("new_text", StringSchema());
  Json::Array required_hunks;
  required_hunks.push_back(Json{std::string("old_text")});
  required_hunks.push_back(Json{std::string("new_text")});
  Json::Object item_schema;
  item_schema.emplace("type", Json{std::string("object")});
  item_schema.emplace("properties", Json{std::move(item_properties)});
  item_schema.emplace("required", Json{std::move(required_hunks)});
  item_schema.emplace("additionalProperties", Json{false});
  Json::Object items_schema;
  items_schema.emplace("type", Json{std::string("array")});
  items_schema.emplace("items", Json{std::move(item_schema)});
  properties.emplace("edits", Json{std::move(items_schema)});
  Json::Array required;
  required.push_back(Json{std::string("path")});
  Json::Object schema;
  schema.emplace("type", Json{std::string("object")});
  schema.emplace("properties", Json{std::move(properties)});
  schema.emplace("required", Json{std::move(required)});
  schema.emplace("additionalProperties", Json{false});
  return {Json{std::move(schema)}};
}
} // namespace

kit::ToolResourceResolver WorkspaceAccess::Resources() {
  return [self = shared_from_this()](kit::ToolInvocation invocation) -> kit::Async<std::vector<kit::ResourceAccess>> {
    using Result = kit::AgentResult<std::vector<kit::ResourceAccess>>;
    if (invocation.effect == kit::ToolEffect::Read ||
        (!invocation.tool.catalog && (invocation.tool.id.value == "browser_control" || invocation.tool.id.value == "computer_use" ||
                                      invocation.tool.id.value == "send_to_main"))) co_return Result::Success({});
    auto path = Field(invocation.arguments, "path");
    const bool shell = invocation.tool.id.value == "shell";
    const bool office = invocation.tool.id.value == "write_office";
    const bool create = invocation.tool.id.value == "create_file" ||
                        (office && Field(invocation.arguments, "mode") == "create");
#if ARIAMIST_DESKTOP
    if (office && (!self->backend_.office_snapshot || !self->backend_.office_write ||
                   FileFormat(path).kind != PreviewKind::Office || !ValidPath(path))) co_return Result::Failure(denied);
    if (!office && create && FileFormat(path).kind == PreviewKind::Office)
      co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Use write_office for DOCX, XLSX and PPTX."});
#endif
    auto root = self->Resolve(invocation.session, Field(invocation.arguments, "folder"));
    const bool review = invocation.tool.id.value == "agentkit/revert" || invocation.tool.id.value == "agentkit/rework-write";
    if (review) {
      if (invocation.prepared_targets.size() != 1 || !self->HasGrant(invocation.session)) co_return Result::Failure(denied);
      const auto& target = invocation.prepared_targets.front().target.value;
      const auto slash = target.find('/');
      if (slash == std::string::npos) co_return Result::Failure(denied);
      root = self->grants_.at(invocation.session);
      root->workspace = WorkspaceId{target.substr(0, slash)};
      path = target.substr(slash + 1);
      if (!self->Granted(invocation.session, root->workspace, root->model)) co_return Result::Failure(denied);
    }
    if (!root || !self->reading_.contains(invocation.run)) co_return Result::Failure(denied);
    const auto nonce = self->reading_.at(invocation.run);
    if (nonce.empty()) co_return Result::Failure(changed);
    if (!self->Permitted(invocation.session, invocation.run, nonce)) co_return Result::Failure(denied);
    if (shell) {
      if (!self->process_ || !self->process_()) co_return Result::Failure(denied);
      co_return Result::Success({});
    }
    const bool file_tool = create || invocation.tool.id.value == "edit_file" || invocation.tool.id.value == "revert_edit";
    if (!ValidPath(path, review || (file_tool && IncludeHidden(invocation.arguments))))
      co_return Result::Failure({kit::ErrorCode::InvalidArgument,
          "Use a relative path with / separators. Set include_hidden=true for project dotfiles. "
          "Absolute paths, private dotfiles and traversal are excluded."});
    if ((!create && !self->backend_.snapshot) ||
        (create && (!self->backend_.create || !self->backend_.absent)) ||
        root->anchor != invocation.workspace) co_return Result::Failure(denied);
    auto directory = self->directories_.at(root->workspace);
    auto stop = self->grants_.at(invocation.session).revocation.get_token();
    if (invocation.phase == kit::ToolAccessPhase::Execute) {
      if (!(co_await self->CheckRules(invocation.session, invocation.run, *root, invocation.call.value, path, true, review)))
        co_return Result::Failure({kit::ErrorCode::Conflict, "Workspace rules changed. Request a fresh preview."});
    }
    if (create) {
      if (!(co_await huxerui::RunWorker(self->backend_.absent, directory, path)))
        co_return Result::Failure({kit::ErrorCode::Conflict,
            "Cannot create this path. Check that the parent directory exists and is accessible. "
            "For an existing file use read and edit. Do not overwrite it with shell."});
      const auto mode = invocation.phase == kit::ToolAccessPhase::Prepare ? kit::ResourceAccessMode::Read :
                                                                          kit::ResourceAccessMode::Write;
      co_return Result::Success({{Target(root->workspace.value, path), std::nullopt, mode}});
    }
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
    auto snapshot = self->backend_.snapshot;
#if ARIAMIST_DESKTOP
    if (office) snapshot = self->backend_.office_snapshot;
#endif
    auto file = co_await huxerui::RunWorker(snapshot, directory, path, stop);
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
      .description = revert ? "Request approval to reverse a prior edit using its relative path and returned call_id."
          : "Request approval to replace one or more unique old_text fragments with new_text in an existing UTF-8 file. "
            "Supply path and either old_text/new_text or an edits array of {old_text,new_text}. Each hunk side and the resulting file may be up to 65536 UTF-8 bytes. "
            "On conflict, reread before proposing again.",
      .input_schema = revert ? Fields({"path", "call_id"}, true) : EditSchema(),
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
        if (!ValidPath(path, IncludeHidden(request.arguments)) || !current || current->id != id || !self->Permitted(session, run, grant.nonce))
          co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        auto file = co_await huxerui::RunWorker(self->backend_.snapshot, directory, path, context.stop);
        if (!file || file->version != current->version) co_return Result::Failure(changed);
        std::string removed, inserted, summary;
        std::int64_t offset = 0;
        if (revert) {
          auto receipt = co_await self->journal_.find(Field(request.arguments, "call_id"));
          if (!receipt.Succeeded() || !receipt.Value()) co_return Result::Failure(denied);
          const auto& original = *receipt.Value();
          if (original.operation != "edit" || original.path != path || original.session != session.value || original.workspace != grant.workspace.value)
            co_return Result::Failure(denied);
          if (original.after != file->version || original.offset < 0) co_return Result::Failure(changed);
          offset = original.offset;
          removed = original.inserted;
          inserted = replacement.value_or(original.removed);
          if (removed.size() > kTextLimit || inserted.size() > kTextLimit || removed == inserted ||
              !Previewable(removed, true) || !Previewable(inserted, true) ||
              file->text.size() - removed.size() + inserted.size() > kTextLimit ||
              !self->Permitted(session, run, grant.nonce))
            co_return Result::Failure(denied);
          if (static_cast<std::size_t>(offset) > file->text.size() ||
              file->text.compare(static_cast<std::size_t>(offset), removed.size(), removed) != 0)
            co_return Result::Failure(changed);
          const auto line = 1 + std::count(file->text.begin(), file->text.begin() + offset, '\n');
          summary = grant.Alias() + " · " + current->version + "\n" + directory.path + "/" + path + " · line " + std::to_string(line) + "\n" +
                    Hunk(removed, "− ") + "\n" + Hunk(inserted, "+ ");
        } else {
          std::vector<HunkRequest> hunks;
          if (!ReadHunks(request.arguments, hunks))
            co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Supply old_text/new_text or a non-empty edits array."});
          struct Span { std::size_t offset; std::size_t length; std::string text; };
          std::vector<Span> spans;
          spans.reserve(hunks.size());
          for (const auto& hunk : hunks) {
            if (hunk.old_text.size() > kTextLimit || hunk.new_text.size() > kTextLimit)
              co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Each edit side must fit in 65536 UTF-8 bytes."});
            if (hunk.old_text == hunk.new_text || !Previewable(hunk.old_text, true) || !Previewable(hunk.new_text, true))
              co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Supply distinct, printable UTF-8 edit fragments."});
            const auto pos = file->text.find(hunk.old_text);
            if (pos == std::string::npos || file->text.find(hunk.old_text, pos + 1) != std::string::npos)
              co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Each old_text must match exactly once."});
            spans.push_back({pos, hunk.old_text.size(), hunk.new_text});
          }
          std::ranges::sort(spans, [](const Span& a, const Span& b) { return a.offset < b.offset; });
          for (std::size_t i = 1; i < spans.size(); ++i)
            if (spans[i - 1].offset + spans[i - 1].length > spans[i].offset)
              co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Edit hunks must not overlap."});
          const auto first = spans.front().offset;
          const auto last = spans.back().offset + spans.back().length;
          auto next = file->text;
          for (auto it = spans.rbegin(); it != spans.rend(); ++it) next.replace(it->offset, it->length, it->text);
          if (next.size() > kTextLimit)
            co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Edited file would exceed 65536 UTF-8 bytes."});
          if (!self->Permitted(session, run, grant.nonce)) co_return Result::Failure(denied);
          offset = static_cast<std::int64_t>(first);
          removed = file->text.substr(first, last - first);
          const auto tail = file->text.size() - last;
          inserted = next.substr(first, next.size() - tail - first);
          if (removed == inserted) co_return Result::Failure(denied);
          summary = grant.Alias() + " · " + current->version + "\n" + directory.path + "/" + path + "\n";
          for (const auto& span : spans) {
            const auto line = 1 + std::count(file->text.begin(), file->text.begin() + span.offset, '\n');
            summary += "line " + std::to_string(line) + "\n" + Hunk(file->text.substr(span.offset, span.length), "− ") + "\n" +
                       Hunk(span.text, "+ ") + "\n";
          }
        }
        Json plan{Json::Object{{"session", Json{session.value}}, {"run", Json{run.value}}, {"grant", Json{grant.nonce}}, {"folder", Json{grant.Alias()}},
            {"path", Json{path}}, {"old", Json{removed}}, {"new", Json{inserted}}, {"offset", Json{offset}}}};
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
            !ValidPath(path, review || IncludeHidden(call.request.arguments)) ||
            (!review && Field(call.request.arguments, "path") != path) || resources.size() != 1 ||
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

kit::ToolDefinition WorkspaceAccess::CreateFile() {
  return {
      .id = {"create_file"}, .version = 1,
      .description = "Request approval to create a new UTF-8 file under an authorized folder. "
                     "Supply path and full content (up to 65536 bytes). The parent must exist and the target must be new. Use edit for existing files.",
      .input_schema = Fields({"path", "content"}, true),
      .effect = kit::ToolEffect::WriteResource,
      .prepare = [self = shared_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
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
        const auto content = Field(request.arguments, "content");
        const auto resource = Target(grant.workspace.value, path);
        if (content.size() > kTextLimit)
          co_return Result::Failure({kit::ErrorCode::InvalidArgument, "New file exceeds 65536 UTF-8 bytes."});
        if (!Previewable(content, true))
          co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Supply UTF-8 content without unsafe control characters."});
        if (!ValidPath(path, IncludeHidden(request.arguments)) || context.readable.front().current.has_value() ||
            context.readable.front().resource.value != resource.value ||
            !self->Permitted(session, run, grant.nonce)) co_return Result::Failure(denied);
        if (!(co_await self->CheckRules(session, run, grant, context.call.value, path, false, self->pending_.contains(session))))
          co_return Result::Failure({kit::ErrorCode::Conflict, "Workspace rules changed or unavailable. Request a fresh preview."});
        auto directory = self->directories_.at(grant.workspace);
        if (!(co_await huxerui::RunWorker(self->backend_.absent, directory, path)) || !self->Permitted(session, run, grant.nonce))
          co_return Result::Failure(changed);
        auto end = std::min<std::size_t>(4096, content.size());
        while (end > 0 && end < content.size() && (static_cast<unsigned char>(content[end]) & 0xc0) == 0x80) --end;
        auto preview_content = content.substr(0, end);
        if (end < content.size()) preview_content += "\n… (" + std::to_string(content.size()) + " bytes total)";
        auto summary = grant.Alias() + " · new\n" + directory.path + "/" + path + "\n" + Hunk(preview_content, "+ ");
        Json plan{Json::Object{{"session", Json{session.value}}, {"run", Json{run.value}}, {"grant", Json{grant.nonce}},
            {"folder", Json{grant.Alias()}}, {"path", Json{path}}, {"content", Json{content}}}};
        co_return Result::Success({.preview = {.title = "Ariamist · Create file", .summary = std::move(summary)},
            .targets = {{resource, std::nullopt}}, .execution_data = std::move(plan), .undo_support = kit::UndoSupport::None});
      },
      .execute = [self = shared_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const SessionId session{Field(plan, "session")};
        const kit::RunId run{Field(plan, "run")};
        const auto nonce = Field(plan, "grant");
        const auto path = Field(plan, "path");
        const auto content = Field(plan, "content");
        const auto resources = context.Resources();
        if (!self->Permitted(session, run, nonce) || context.CallId() != call.call ||
            !ValidPath(path, IncludeHidden(call.request.arguments)) ||
            Field(call.request.arguments, "path") != path || Field(call.request.arguments, "content") != content ||
            resources.size() != 1 || resources.front().mode != kit::ResourceAccessMode::Write ||
            resources.front().current.has_value()) co_return Result::Failure(denied);
        auto selected = self->Resolve(session, Field(plan, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        if (!(co_await self->CheckRules(session, run, grant, call.call.value, path, true, false)))
          co_return Result::Success({.outcome = kit::ToolOutcome::Failed,
              .reason = kit::AgentError{kit::ErrorCode::Conflict, "Workspace rules changed. Request a fresh preview."}});
        self->plans_.erase({run, call.call.value});
        const auto resource = Target(grant.workspace.value, path);
        if (resources.front().resource.value != resource.value) co_return Result::Failure(denied);
        auto prior = co_await self->journal_.find(call.call.value);
        if (!prior.Succeeded() || prior.Value() || !self->Permitted(session, run, nonce))
          co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        auto result = co_await huxerui::RunWorker(self->backend_.create, directory, path, content, context.StopToken());
        if (!result.Succeeded()) {
          if (result.Error().code == kit::ErrorCode::ResultUnknown)
            co_return Result::Success({.outcome = kit::ToolOutcome::ResultUnknown, .reason = result.Error()});
          co_return Result::Failure(result.Error());
        }
        FileReceipt edit{.call = call.call.value, .session = session.value, .workspace = grant.workspace.value,
                         .path = path, .before = "", .after = std::move(result).Value(), .removed = "",
                         .inserted = content, .offset = 0, .operation = "create", .output = "created"};
        auto saved = co_await self->journal_.save(edit);
        auto observed = Confirmed(edit, grant.Alias());
        if (!saved.Succeeded()) observed.blocks.push_back({{}, kit::TextBlock{"File created. Receipt could not be saved.", false}});
        co_return Result::Success(std::move(observed));
      },
      .lookup_result = [self = shared_from_this()](kit::ToolCallId call) -> kit::Async<std::optional<kit::ToolExecutionResult>> {
        using Result = kit::AgentResult<std::optional<kit::ToolExecutionResult>>;
        auto receipt = co_await self->journal_.find(call.value);
        if (!receipt.Succeeded()) co_return Result::Failure(receipt.Error());
        if (!receipt.Value() || receipt.Value()->operation != "create") co_return Result::Success({});
        co_return Result::Success(Confirmed(*receipt.Value()));
      },
  };
}

#if ARIAMIST_DESKTOP
kit::ToolDefinition WorkspaceAccess::WriteOffice() {
  return {
      .id = {"write_office"}, .version = 1,
      .description = "Create or edit a DOCX, XLSX or PPTX file in an authorized folder. Use a relative path. "
          "mode=create never overwrites. mode=edit requires version from read. Supply changes in order, up to 1024, "
          "all indices 1-based. DOCX: {text,heading?:1..6} appends, {block,text} replaces a paragraph. "
          "XLSX: {sheet?:1,row,column,input} sets a string, number or =formula. {add_sheet:name} adds a sheet. "
          "PPTX: {title,body,notes} appends a slide, or include slide to edit selected fields. "
          "Formatting and unsupported features may change when resaving. Do not use shell for Office files.",
      .input_schema = OfficeSchema(), .effect = kit::ToolEffect::WriteResource,
      .concurrency = kit::ToolConcurrency::Serial,
      .prepare = [self = shared_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        if (!context.actor.session || !context.actor.run || context.readable.size() != 1)
          co_return Result::Failure(denied);
        const auto session = *context.actor.session;
        const auto run = *context.actor.run;
        auto grant = self->Resolve(session, Field(request.arguments, "folder"));
        const auto path = Field(request.arguments, "path");
        if (!grant || !ValidPath(path) || !self->Permitted(session, run, grant->nonce)) co_return Result::Failure(denied);
        auto resource = Target(grant->workspace.value, path);
        const auto& current = context.readable.front().current;
        if (context.readable.front().resource != resource ||
            (current ? current->version : "") != Field(request.arguments, "version")) co_return Result::Failure(changed);
        if (!(co_await self->CheckRules(session, run, *grant, context.call.value, path, false, self->pending_.contains(session))))
          co_return Result::Failure(changed);
        auto directory = self->directories_.at(grant->workspace);
        auto update = co_await huxerui::RunWorker(BuildOffice, self->backend_, directory,
            Field(request.arguments, "version"), request.arguments, grant->revocation.get_token());
        if (!self->Permitted(session, run, grant->nonce)) co_return Result::Failure(denied);
        if (!update) co_return Result::Failure({kit::ErrorCode::InvalidArgument,
            "Invalid Office changes, unsupported document or stale version. Read the file before editing."});
        auto summary = grant->Alias() + " · " + directory.path + "/" + path + "\n" + update->summary;
        if (summary.size() > 4096) {
          auto end = std::size_t{4096};
          while ((summary[end] & 0xc0) == 0x80) --end;
          summary.resize(end);
          summary += "\n… (truncated)";
        }
        Json plan{Json::Object{{"session", Json{session.value}}, {"run", Json{run.value}},
            {"grant", Json{grant->nonce}}, {"args", request.arguments}}};
        co_return Result::Success({.preview = {.title = current ? "Office · Edit" : "Office · Create", .summary = std::move(summary)},
            .targets = {{resource, current}}, .execution_data = std::move(plan), .undo_support = kit::UndoSupport::None});
      },
      .execute = [self = shared_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const auto* fields = std::get_if<Json::Object>(&plan.value);
        const auto& args = call.request.arguments;
        SessionId session{Field(plan, "session")};
        kit::RunId run{Field(plan, "run")};
        auto nonce = Field(plan, "grant");
        auto path = Field(args, "path");
        auto version = Field(args, "version");
        auto grant = self->Resolve(session, Field(args, "folder"));
        auto resources = context.Resources();
        if (!fields || !fields->contains("args") || fields->at("args") != args || context.CallId() != call.call ||
            !grant || !self->Permitted(session, run, nonce) || resources.size() != 1 ||
            resources.front().mode != kit::ResourceAccessMode::Write ||
            resources.front().resource != Target(grant->workspace.value, path)) co_return Result::Failure(denied);
        const auto& current = resources.front().current;
        if ((current ? current->version : "") != version) co_return Result::Failure(changed);
        const bool rules = co_await self->CheckRules(session, run, *grant, call.call.value, path, true, false);
        if (!rules)
          co_return Result::Failure(changed);
        self->plans_.erase({run, call.call.value});
        auto prior = co_await self->journal_.find(call.call.value);
        if (!prior.Succeeded() || prior.Value() || !self->Permitted(session, run, nonce)) co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant->workspace);
        auto update = co_await huxerui::RunWorker(BuildOffice, self->backend_, directory, version, args, context.StopToken());
        if (!update || !self->Permitted(session, run, nonce)) co_return Result::Failure(changed);
        Replacement patch{path, version, std::move(update->bytes), grant->revocation.get_token()};
        auto result = co_await huxerui::RunWorker(self->backend_.office_write, directory, std::move(patch), context.StopToken());
        if (!result.Succeeded())
          co_return Result::Success({.outcome = result.Error().code == kit::ErrorCode::ResultUnknown
              ? kit::ToolOutcome::ResultUnknown : kit::ToolOutcome::Failed, .reason = result.Error()});
        FileReceipt receipt{.call = call.call.value, .session = session.value, .workspace = grant->workspace.value,
                            .path = path, .before = version, .after = std::move(result).Value(), .operation = "office"};
        auto saved = co_await self->journal_.save(receipt);
        auto observed = Confirmed(receipt, grant->Alias());
        if (!saved.Succeeded()) observed.blocks.push_back({{}, kit::TextBlock{"Office file saved without receipt.", false}});
        co_return Result::Success(std::move(observed));
      },
      .lookup_result = [self = shared_from_this()](kit::ToolCallId call) -> kit::Async<std::optional<kit::ToolExecutionResult>> {
        using Result = kit::AgentResult<std::optional<kit::ToolExecutionResult>>;
        auto receipt = co_await self->journal_.find(call.value);
        if (!receipt.Succeeded()) co_return Result::Failure(receipt.Error());
        if (!receipt.Value() || receipt.Value()->operation != "office") co_return Result::Success({});
        co_return Result::Success(Confirmed(*receipt.Value()));
      },
  };
}
#endif

} // namespace ariamist
