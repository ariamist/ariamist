#include "workspace/access.h"
#include "workspace/arguments.h"

#include <charconv>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using namespace workspace;
const auto denied = kit::AgentError{kit::ErrorCode::PermissionDenied, "Command unavailable or permission revoked."};

int IntField(const Json& json, std::string_view name, int fallback) {
  const auto* object = std::get_if<Json::Object>(&json.value);
  if (!object) return fallback;
  auto item = object->find(name);
  if (item == object->end()) return fallback;
  if (const auto* value = std::get_if<std::int64_t>(&item->second.value)) return static_cast<int>(*value);
  return fallback;
}

std::string SanitizeUtf8(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(input[i]); };
  const auto cont = [&](std::size_t i) { return i < input.size() && (byte(i) & 0xC0) == 0x80; };
  std::size_t i = 0;
  while (i < input.size()) {
    const unsigned char c = byte(i);
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
      ++i;
    } else if ((c & 0xE0) == 0xC0 && cont(i + 1) && c >= 0xC2) {
      out.append(input.data() + i, 2);
      i += 2;
    } else if ((c & 0xF0) == 0xE0 && cont(i + 1) && cont(i + 2)) {
      const unsigned char c1 = byte(i + 1);
      const bool overlong = (c == 0xE0 && c1 < 0xA0);
      const bool surrogate = (c == 0xED && c1 >= 0xA0);
      if (!overlong && !surrogate) {
        out.append(input.data() + i, 3);
        i += 3;
      } else {
        out.append("\xEF\xBF\xBD", 3);
        ++i;
      }
    } else if ((c & 0xF8) == 0xF0 && cont(i + 1) && cont(i + 2) && cont(i + 3)) {
      const unsigned char c1 = byte(i + 1);
      const bool overlong = (c == 0xF0 && c1 < 0x90);
      const bool too_high = (c == 0xF4 && c1 >= 0x90) || c > 0xF4;
      if (!overlong && !too_high) {
        out.append(input.data() + i, 4);
        i += 4;
      } else {
        out.append("\xEF\xBF\xBD", 3);
        ++i;
      }
    } else {
      out.append("\xEF\xBF\xBD", 3);
      ++i;
    }
  }
  return out;
}

kit::ToolExecutionResult Completed(const FileReceipt& record, std::string alias = {}) {
  if (alias.empty()) alias = record.workspace;
  if (record.operation == "shell") {
    int exit_code = 0;
    const auto begin = record.after.data();
    std::from_chars(begin, begin + record.after.size(), exit_code);
    const bool truncated = record.before == "1";
    Json output{Json::Object{{"folder", Json{alias}}, {"command", Json{record.path}},
        {"exit_code", Json{exit_code}}, {"output", Json{SanitizeUtf8(record.output)}}, {"truncated", Json{truncated}}}};
    return {.outcome = kit::ToolOutcome::Succeeded, .model_value = std::move(output),
            .blocks = {{{}, kit::TextBlock{"Command exited with code " + std::to_string(exit_code), false}}}};
  }
  const bool mkdir = record.operation == "mkdir";
  Json output{Json::Object{{"folder", Json{alias}}, {"version", Json{record.after}}, {"command", Json{record.operation}}, {"path", Json{record.path}},
                           {"output", Json{record.output}}, {"call_id", Json{record.call}}}};
  kit::ToolExecutionResult result{.outcome = kit::ToolOutcome::Succeeded, .model_value = std::move(output)};
  if (mkdir) {
    kit::ResourceId target{record.workspace + "/" + record.path};
    result.effects.push_back({.resource = target, .state = kit::ResourceEffectState::Applied,
                              .after = kit::ResourceRef{target, record.after}});
  }
  return result;
}

Json ShellSchema() {
  Json::Object properties;
  properties.emplace("folder", Json{Json::Object{{"type", Json{std::string("string")}},
      {"description", Json{std::string("Authorized folder alias. Required for multiple roots.")}}}});
  properties.emplace("command", Json{Json::Object{{"type", Json{std::string("string")}}}});
  properties.emplace("timeout_ms", Json{Json::Object{{"type", Json{std::string("integer")}},
      {"minimum", Json{std::int64_t{1000}}}, {"maximum", Json{std::int64_t{300000}}}}});
  return {Json{Json::Object{{"type", Json{std::string("object")}}, {"properties", Json{std::move(properties)}},
      {"required", Json{Json::Array{Json{std::string("command")}}}}, {"additionalProperties", Json{false}}}}};
}
} // namespace

kit::ToolDefinition WorkspaceAccess::Command() {
  auto schema = Fields({"command", "path"});
  return {
      .id = {"run_command"}, .version = 1,
      .description = "Request approval for one fixed command. mkdir creates a new private directory directly "
                     "under the workspace root. wc_lines counts newlines in an existing relative UTF-8 file. "
                     "Only command and path are accepted. No shell syntax.",
      .input_schema = std::move(schema), .effect = kit::ToolEffect::ExternalSubmit,
      .prepare = [self = shared_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        const auto command = Field(request.arguments, "command");
        const auto path = Field(request.arguments, "path");
        const bool mkdir = command == "mkdir";
        if ((!mkdir && command != "wc_lines") || !ValidPath(path) || (mkdir && path.contains('/')) ||
            !context.actor.run || !context.actor.session || !self->process_ || !self->process_() ||
            !self->grants_.contains(*context.actor.session) || context.readable.size() != 1)
          co_return Result::Failure(denied);
        auto selected = self->Resolve(*context.actor.session, Field(request.arguments, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        if (!(co_await self->CheckRules(*context.actor.session, *context.actor.run, grant, context.call.value, path, false, false)))
          co_return Result::Failure({kit::ErrorCode::Conflict, "Workspace rules changed or unavailable. Request a fresh preview."});
        const auto& resource = context.readable.front();
        if (!self->Permitted(*context.actor.session, *context.actor.run, grant.nonce) ||
            resource.resource.value != grant.workspace.value + "/" + path || mkdir == resource.current.has_value())
          co_return Result::Failure(denied);
        auto summary = grant.Alias() + " · " + (resource.current ? resource.current->version : "new") + "\n" +
                       self->directories_.at(grant.workspace).path + "\n" +
#if ARIAMIST_LINUX_WORKSPACE
            (mkdir ? "/usr/bin/mkdir -m 0700 -- " : "/usr/bin/wc -l · input ") + path;
#else
            (mkdir ? "mkdir · " : "wc_lines · ") + path;
#endif
        kit::PreparedChange plan{
            .preview = {.title = mkdir ? "Ariamist · Create directory" : "Ariamist · Count newlines",
                        .summary = std::move(summary)},
            .execution_data = Json{Json::Object{{"session", Json{context.actor.session->value}},
                {"run", Json{context.actor.run->value}}, {"grant", Json{grant.nonce}}, {"folder", Json{grant.Alias()}},
                {"command", Json{command}}, {"path", Json{path}},
                {"baseline", Json{resource.current ? resource.current->version : std::string{}}}}},
            .undo_support = kit::UndoSupport::None};
        if (mkdir) plan.targets.push_back({resource.resource, std::nullopt});
        co_return Result::Success(std::move(plan));
      },
      .execute = [self = shared_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const SessionId session{Field(plan, "session")};
        const kit::RunId run{Field(plan, "run")};
        const auto nonce = Field(plan, "grant");
        const auto path = Field(plan, "path");
        const auto command = Field(plan, "command");
        if (!self->process_ || !self->process_() || !self->Permitted(session, run, nonce) ||
            call.call != context.CallId() || Field(call.request.arguments, "command") != command ||
            Field(call.request.arguments, "path") != path || !ValidPath(path)) co_return Result::Failure(denied);
        auto selected = self->Resolve(session, Field(plan, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        if (!(co_await self->CheckRules(session, run, grant, call.call.value, path, true, false)))
          co_return Result::Success({.outcome = kit::ToolOutcome::Failed,
              .reason = kit::AgentError{kit::ErrorCode::Conflict, "Workspace rules changed. Request a fresh preview."}});
        self->plans_.erase({run, call.call.value});
        if (command == "mkdir") {
          const auto grants = context.Resources();
          if (grants.size() != 1 || grants.front().mode != kit::ResourceAccessMode::Write ||
              grants.front().resource.value != grant.workspace.value + "/" + path || grants.front().current)
            co_return Result::Failure(denied);
        } else if (command != "wc_lines") co_return Result::Failure(denied);
        auto prior = co_await self->journal_.find(call.call.value);
        if (!prior.Succeeded() || prior.Value() || !self->process_() || !self->Permitted(session, run, nonce))
          co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        CommandPlan approved{command, path, Field(plan, "baseline"), false, std::chrono::milliseconds{3000}, grant.revocation.get_token()};
        auto result = co_await huxerui::RunWorker(self->backend_.command, directory, approved, context.StopToken());
        if (!result.Succeeded()) {
          if (result.Error().code == kit::ErrorCode::ResultUnknown)
            co_return Result::Success({.outcome = kit::ToolOutcome::ResultUnknown, .reason = result.Error()});
          if (result.Error().code == kit::ErrorCode::AlreadyClosed)
            co_return Result::Success({.outcome = kit::ToolOutcome::Cancelled});
          co_return Result::Failure(result.Error());
        }
        FileReceipt receipt{.call = call.call.value, .session = session.value, .workspace = grant.workspace.value,
            .path = path, .before = approved.baseline, .after = command == "mkdir" ? result.Value().output : approved.baseline,
            .removed = "", .inserted = "", .offset = 0, .operation = command,
            .output = command == "mkdir" ? "created" : result.Value().output};
        auto saved = co_await self->journal_.save(receipt);
        auto observed = Completed(receipt, grant.Alias());
        if (!saved.Succeeded())
          observed.blocks.push_back({{}, kit::TextBlock{"Command finished. Receipt could not be saved.", false}});
        co_return Result::Success(std::move(observed));
      },
      .lookup_result = [self = shared_from_this()](kit::ToolCallId call) -> kit::Async<std::optional<kit::ToolExecutionResult>> {
        using Result = kit::AgentResult<std::optional<kit::ToolExecutionResult>>;
        auto receipt = co_await self->journal_.find(call.value);
        if (!receipt.Succeeded()) co_return Result::Failure(receipt.Error());
        if (!receipt.Value() || (receipt.Value()->operation != "mkdir" && receipt.Value()->operation != "wc_lines"))
          co_return Result::Success({});
        co_return Result::Success(Completed(*receipt.Value()));
      },
  };
}

kit::ToolDefinition WorkspaceAccess::Shell() {
  return {
      .id = {"shell"}, .version = 1,
      .description = "Request approval to run one non-interactive shell command in an authorized folder. "
                     "Stdout and stderr are combined, truncated at 128 KiB, and the command is killed after timeout_ms "
                     "(default 30000, maximum 300000). Do not use for interactive programs or secrets. "
                     "Use create/edit for file contents. Do not write files with echo, redirection or heredocs.",
      .input_schema = ShellSchema(), .effect = kit::ToolEffect::ExternalSubmit,
      .prepare = [self = shared_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        if (!context.actor.session || !context.actor.run || !self->process_ || !self->process_() ||
            !self->grants_.contains(*context.actor.session)) co_return Result::Failure(denied);
        auto selected = self->Resolve(*context.actor.session, Field(request.arguments, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        const auto command = Field(request.arguments, "command");
        const int timeout = IntField(request.arguments, "timeout_ms", 30000);
        if (command.empty() || command.size() > 4096 || !Previewable(command) || timeout < 1000 || timeout > 300000 ||
            !self->Permitted(*context.actor.session, *context.actor.run, grant.nonce))
          co_return Result::Failure(denied);
        auto summary = grant.Alias() + " · " + self->directories_.at(grant.workspace).path +
                       (self->shell_.empty() ? std::string{} : " · " + self->shell_) + "\n$ " + command +
                       "\nTimeout: " + std::to_string(timeout / 1000) + "s";
        Json plan{Json::Object{{"session", Json{context.actor.session->value}}, {"run", Json{context.actor.run->value}},
            {"grant", Json{grant.nonce}}, {"folder", Json{grant.Alias()}}, {"command", Json{command}}, {"shell", Json{self->shell_}},
            {"timeout_ms", Json{std::int64_t{timeout}}}}};
        co_return Result::Success({.preview = {.title = "Ariamist · Run command", .summary = std::move(summary)},
            .execution_data = std::move(plan), .undo_support = kit::UndoSupport::None});
      },
      .execute = [self = shared_from_this()](kit::ToolContext context, kit::PreparedToolCall call)
          -> kit::Async<kit::ToolExecutionResult> {
        using Result = kit::AgentResult<kit::ToolExecutionResult>;
        const auto& plan = call.change.execution_data;
        const SessionId session{Field(plan, "session")};
        const kit::RunId run{Field(plan, "run")};
        const auto nonce = Field(plan, "grant");
        const auto command = Field(plan, "command");
        const int timeout = IntField(plan, "timeout_ms", 30000);
        if (!self->process_ || !self->process_() || !self->Permitted(session, run, nonce) ||
            context.CallId() != call.call || Field(call.request.arguments, "command") != command ||
            IntField(call.request.arguments, "timeout_ms", 30000) != timeout) co_return Result::Failure(denied);
        const auto executable = Field(plan, "shell");
        if (executable != self->shell_)
          co_return Result::Failure({kit::ErrorCode::Conflict, "The selected shell changed. Request a new preview."});
        auto selected = self->Resolve(session, Field(plan, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        self->plans_.erase({run, call.call.value});
        auto prior = co_await self->journal_.find(call.call.value);
        if (!prior.Succeeded() || prior.Value() || !self->process_() || !self->Permitted(session, run, nonce))
          co_return Result::Failure(denied);
        auto directory = self->directories_.at(grant.workspace);
        CommandPlan approved{command, "", "", true, std::chrono::milliseconds{timeout}, grant.revocation.get_token(),
                             executable};
        auto result = co_await huxerui::RunWorker(self->backend_.command, directory, approved, context.StopToken());
        if (!result.Succeeded()) {
          if (result.Error().code == kit::ErrorCode::ResultUnknown)
            co_return Result::Success({.outcome = kit::ToolOutcome::ResultUnknown, .reason = result.Error()});
          if (result.Error().code == kit::ErrorCode::AlreadyClosed)
            co_return Result::Success({.outcome = kit::ToolOutcome::Cancelled});
          co_return Result::Failure(result.Error());
        }
        const auto& output = result.Value();
        FileReceipt receipt{.call = call.call.value, .session = session.value, .workspace = grant.workspace.value,
            .path = command, .before = output.truncated ? "1" : "0", .after = std::to_string(output.exit_code),
            .removed = "", .inserted = "", .offset = 0, .operation = "shell", .output = SanitizeUtf8(output.output)};
        auto saved = co_await self->journal_.save(receipt);
        auto observed = Completed(receipt, grant.Alias());
        if (!saved.Succeeded())
          observed.blocks.push_back({{}, kit::TextBlock{"Command finished. Receipt could not be saved.", false}});
        co_return Result::Success(std::move(observed));
      },
      .lookup_result = [self = shared_from_this()](kit::ToolCallId call) -> kit::Async<std::optional<kit::ToolExecutionResult>> {
        using Result = kit::AgentResult<std::optional<kit::ToolExecutionResult>>;
        auto receipt = co_await self->journal_.find(call.value);
        if (!receipt.Succeeded()) co_return Result::Failure(receipt.Error());
        if (!receipt.Value() || receipt.Value()->operation != "shell") co_return Result::Success({});
        co_return Result::Success(Completed(*receipt.Value()));
      },
  };
}

} // namespace ariamist
