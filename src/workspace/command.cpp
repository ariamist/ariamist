#include "workspace/access.h"
#include "workspace/arguments.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <mutex>
#include <system_error>
#include <thread>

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
      if (c == 0) out += "\xEF\xBF\xBD";
      else out.push_back(static_cast<char>(c));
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
  if (record.operation == "shell_background" || record.operation == "shell_logs" || record.operation == "shell_stop") {
    const auto job = record.operation == "shell_background" ? record.call : record.inserted;
    Json::Object data{{"job_id", Json{job}}, {"command", Json{record.path}}, {"status", Json{record.after}},
                      {"output", Json{record.output}}, {"truncated", Json{record.before == "1"}}};
    return {.outcome = kit::ToolOutcome::Succeeded, .model_value = Json{std::move(data)},
            .blocks = {{{}, kit::TextBlock{"Background shell · " + record.after, false}}}};
  }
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

bool Background(const Json& value) {
  const auto* object = std::get_if<Json::Object>(&value.value);
  if (!object || !object->contains("background")) return false;
  auto flag = std::get_if<bool>(&object->at("background").value);
  return flag && *flag;
}

Json ShellSchema() {
  Json::Object properties;
  properties.emplace("folder", Json{Json::Object{{"type", Json{std::string("string")}},
      {"description", Json{std::string("Authorized folder alias. Required for multiple roots.")}}}});
  properties.emplace("command", Json{Json::Object{{"type", Json{std::string("string")}}}});
  properties.emplace("background", Json{Json::Object{{"type", Json{std::string("boolean")}},
      {"description", Json{std::string("Run a server or watcher as a managed job without a timeout.")}}}});
  properties.emplace("job_id", Json{Json::Object{{"type", Json{std::string("string")}}}});
  properties.emplace("action", Json{Json::Object{{"type", Json{std::string("string")}},
      {"enum", Json{Json::Array{Json{std::string("logs")}, Json{std::string("stop")}}}}}});
  properties.emplace("timeout_ms", Json{Json::Object{{"type", Json{std::string("integer")}},
      {"minimum", Json{std::int64_t{1000}}}, {"maximum", Json{std::int64_t{300000}}}}});
  return {Json{Json::Object{{"type", Json{std::string("object")}}, {"properties", Json{std::move(properties)}},
      {"additionalProperties", Json{false}}}}};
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

// The registry belongs to the runtime executor. Only the pipe reader and the process
// waiter touch this buffer from other threads. The thread joins before its state dies.
struct WorkspaceAccess::ShellTask {
  SessionId session;
  std::string nonce, folder;
  std::mutex mutex;
  ShellLog log;
  std::atomic<bool> ready = false;
  std::atomic<bool> finished = false;
  std::chrono::steady_clock::time_point created = std::chrono::steady_clock::now();
#if ARIAMIST_DESKTOP
  std::jthread worker;
#endif

  void Append(std::string_view chunk) {
    ready = true;
    if (chunk.empty()) return;
    constexpr std::size_t limit = 128 * 1024;
    std::lock_guard lock(mutex);
    log.output.append(chunk);
    if (log.output.size() > limit) {
      log.truncated = true;
      if (log.background) log.output.erase(0, log.output.size() - limit);
      else log.output.resize(limit);
    }
  }

  void Finish(const kit::AgentResult<CommandOutput>& result) {
    std::lock_guard lock(mutex);
    log.running = false;
    if (result.Succeeded()) {
      const auto& output = result.Value();
      log.exit_code = output.exit_code;
      if (!log.background || !log.truncated) log.output = output.output;
      log.truncated |= output.truncated;
      log.status = "exited " + std::to_string(output.exit_code);
    } else {
      log.status = result.Error().message;
    }
    finished = true;
  }

  ShellLog Snapshot() {
    ShellLog copy;
    {
      std::lock_guard lock(mutex);
      copy = log;
    }
    copy.output = SanitizeUtf8(copy.output);
    return copy;
  }
};

huxerui::Task<std::optional<ShellLog>> WorkspaceAccess::CommandLog(SessionId session, std::string call) const {
  if (auto it = commands_.find(call); it != commands_.end() && it->second->session == session)
    co_return it->second->Snapshot();
  if (!journal_.find) co_return std::nullopt;
  auto saved = co_await journal_.find(std::move(call));
  if (!saved.Succeeded() || !saved.Value() || saved.Value()->session != session.value) co_return std::nullopt;
  const auto& record = *saved.Value();
  if (record.operation != "shell" && !record.operation.starts_with("shell_")) co_return std::nullopt;
  ShellLog log{.command = record.path, .output = record.output, .status = record.after,
               .background = record.operation == "shell_background", .truncated = record.before == "1"};
  if (record.operation == "shell") {
    int code = 0;
    const auto begin = record.after.data();
    if (std::from_chars(begin, begin + record.after.size(), code).ec == std::errc{}) log.exit_code = code;
  }
  // A persisted launch receipt never implies that a process survived a restart.
  if (log.background) log.status.clear();
  co_return log;
}

std::vector<std::string> WorkspaceAccess::BackgroundCommands(const SessionId& session) const {
  std::vector<std::string> ids;
  for (const auto& [id, task] : commands_)
    if (task->session == session && task->log.background && !task->finished) ids.push_back(id);
  return ids;
}

bool WorkspaceAccess::StopCommand(const SessionId& session, const std::string& call) {
#if ARIAMIST_DESKTOP
  auto it = commands_.find(call);
  if (it != commands_.end() && it->second->session == session && it->second->log.background && !it->second->finished)
    return it->second->worker.request_stop();
#endif
  return false;
}

huxerui::Task<void> WorkspaceAccess::ShutdownCommands() {
  closing_commands_ = true;
#if ARIAMIST_DESKTOP
  for (auto& [_, task] : commands_) task->worker.request_stop();
  if (!commands_.empty()) {
    co_await huxerui::RunWorker([](decltype(commands_) tasks) {
      for (auto& [_, task] : tasks) if (task->worker.joinable()) task->worker.join();
    }, std::move(commands_));
  }
#endif
  co_return;
}

kit::ToolDefinition WorkspaceAccess::Shell() {
  return {
      .id = {"shell"}, .version = 1,
      .description = "Run a non-interactive command in an authorized folder. Supply command, optionally timeout_ms "
                     "(default 30000, maximum 300000). For a server or watcher use background:true without timeout_ms, "
                     "run it in the foreground of that shell (no & or daemonization). Returns job_id, not a readiness "
                     "guarantee. With job_id and action:'logs' or 'stop', omit command to inspect or stop that job. "
                     "Jobs end on access revocation or app exit. Combined stdout/stderr is capped at 128 KiB. "
#if ARIAMIST_LINUX_WORKSPACE
                     "For Linux admin work start one foreground command with sudo or pkexec. The desktop handles "
                     "authentication. Never request a password, use sudo -S, or retry a declined prompt. "
#endif
                     "No secrets. Use create/edit for file contents, not shell redirects, echo or heredocs.",
      .input_schema = ShellSchema(), .effect = kit::ToolEffect::ExternalSubmit,
      .prepare = [self = shared_from_this()](kit::ToolPrepareContext context, kit::ToolRequest request)
          -> kit::Async<kit::PreparedChange> {
        using Result = kit::AgentResult<kit::PreparedChange>;
        if (!context.actor.session || !context.actor.run || !self->process_ || !self->process_() ||
            !self->grants_.contains(*context.actor.session) || self->closing_commands_) co_return Result::Failure(denied);
        const auto session = *context.actor.session;
        const auto& args = request.arguments;
        const auto action = Field(args, "action");
        const auto job = Field(args, "job_id");
        auto folder = Field(args, "folder");
        auto command = Field(args, "command");
        const bool background = Background(args);
        const auto* fields = std::get_if<Json::Object>(&args.value);
        if (!fields || ((background || !action.empty()) && fields->contains("timeout_ms")))
          co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Use timeout_ms only for foreground commands."});
        if (!action.empty() || !job.empty()) {
          auto it = self->commands_.find(job);
          if ((action != "logs" && action != "stop") || !command.empty() || background ||
              it == self->commands_.end() || it->second->session != session || !it->second->log.background ||
              it->second->nonce != self->grants_.at(session).nonce || (!folder.empty() && folder != it->second->folder))
            co_return Result::Failure(denied);
          folder = it->second->folder;
          command = it->second->log.command;
        }
        auto selected = self->Resolve(session, folder);
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        const bool admin = RequestsElevation(command);
        if (admin && background)
          co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Desktop authentication requires a foreground command."});
        const int timeout = IntField(args, "timeout_ms", admin ? 120000 : 30000);
        if (command.empty() || command.size() > 4096 || !Previewable(command) || timeout < 1000 || timeout > 300000 ||
            !self->Permitted(session, *context.actor.run, grant.nonce)) co_return Result::Failure(denied);
        const auto mode = !action.empty() ? action + " · " + job :
            background ? "Background · until stopped, access revoked or app closed" :
            "Timeout: " + std::to_string(timeout / 1000) + "s";
        auto summary = grant.Alias() + " · " + self->directories_.at(grant.workspace).path +
                       (self->shell_.empty() ? std::string{} : " · " + self->shell_) + "\n$ " + command + "\n" + mode;
        if (admin) summary = "Administrator access · authenticate only in the system dialog\n" + summary;
        Json plan{Json::Object{{"session", Json{session.value}}, {"run", Json{context.actor.run->value}},
            {"grant", Json{grant.nonce}}, {"folder", Json{grant.Alias()}}, {"command", Json{command}}, {"shell", Json{self->shell_}},
            {"action", Json{action}}, {"job_id", Json{job}}, {"background", Json{background}},
            {"timeout_ms", Json{std::int64_t{timeout}}}}};
        co_return Result::Success({.preview = {.title = "Ariamist · Shell", .summary = std::move(summary)},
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
        const auto action = Field(plan, "action");
        const auto job = Field(plan, "job_id");
        const bool background = Background(plan);
        const int timeout = IntField(plan, "timeout_ms", 30000);
        const auto& args = call.request.arguments;
        if (!self->process_ || !self->process_() || !self->Permitted(session, run, nonce) ||
            context.CallId() != call.call || Field(args, "command") != (action.empty() ? command : "") ||
            Field(args, "action") != action || Field(args, "job_id") != job || Background(args) != background ||
            IntField(args, "timeout_ms", RequestsElevation(command) ? 120000 : 30000) != timeout) co_return Result::Failure(denied);
        const auto executable = Field(plan, "shell");
        if (executable != self->shell_)
          co_return Result::Failure({kit::ErrorCode::Conflict, "The selected shell changed. Request a new preview."});
        auto selected = self->Resolve(session, Field(plan, "folder"));
        if (!selected) co_return Result::Failure(denied);
        const auto grant = *selected;
        self->plans_.erase({run, call.call.value});
        auto prior = co_await self->journal_.find(call.call.value);
        if (!prior.Succeeded() || prior.Value() || !self->process_() || !self->Permitted(session, run, nonce) ||
            context.StopToken().stop_requested() || self->closing_commands_ || self->commands_.contains(call.call.value))
          co_return Result::Failure(denied);
        FileReceipt receipt{.call = call.call.value, .session = session.value, .workspace = grant.workspace.value,
                            .path = command, .operation = "shell"};
#if ARIAMIST_DESKTOP
        // A cancelled launch must not leave an unreported job. Detach from this
        // turn only once we have handed the launch receipt back to AgentKit.
        std::optional<std::stop_callback<std::function<void()>>> cancel_launch;
#endif
        if (!action.empty()) {
          auto it = self->commands_.find(job);
          if (it == self->commands_.end() || it->second->session != session || it->second->nonce != nonce ||
              !it->second->log.background || it->second->log.command != command) co_return Result::Failure(denied);
          auto task = it->second;
          if (action == "stop") self->StopCommand(session, job);
          auto snapshot = task->Snapshot();
          receipt.operation = "shell_" + action;
          receipt.inserted = job;
          receipt.after = action == "stop" && snapshot.running ? "stopping" : snapshot.status;
          receipt.before = snapshot.truncated ? "1" : "0";
          receipt.output = std::move(snapshot.output);
        } else {
          // Keep recent finished logs for follow-up queries, never evict a running job.
          while (self->commands_.size() >= 16) {
            auto oldest = self->commands_.end();
            for (auto it = self->commands_.begin(); it != self->commands_.end(); ++it)
              if (it->second->finished && (oldest == self->commands_.end() || it->second->created < oldest->second->created))
                oldest = it;
            if (oldest == self->commands_.end()) co_return Result::Failure({kit::ErrorCode::Busy, "Too many commands."});
            self->commands_.erase(oldest);
          }
          auto task = std::make_shared<ShellTask>();
          task->session = session;
          task->nonce = nonce;
          task->folder = grant.Alias();
          task->log = {.command = command, .status = "running", .background = background, .running = true};
          auto directory = self->directories_.at(grant.workspace);
          CommandPlan approved{command, "", "", true, std::chrono::milliseconds{background ? 0 : timeout},
              grant.revocation.get_token(), executable};
          if (background) {
#if ARIAMIST_DESKTOP
            if (std::ranges::count_if(self->commands_, [](const auto& entry) {
                  return entry.second->log.background && !entry.second->finished;
                }) >= 4) co_return Result::Failure({kit::ErrorCode::Busy, "Stop a background job first (limit 4)."});
            auto* ptr = task.get();
            approved.stream = [ptr](std::string_view chunk) { ptr->Append(chunk); };
            try {
              task->worker = std::jthread([ptr, run_command = self->backend_.command, directory, approved](std::stop_token stop) {
                try {
                  ptr->Finish(run_command(directory, approved, stop));
                } catch (...) {
                  ptr->Finish(kit::AgentResult<CommandOutput>::Failure(
                      {kit::ErrorCode::InvalidState, "Background shell failed."}));
                }
              });
            } catch (const std::system_error&) {
              co_return Result::Failure({kit::ErrorCode::Busy, "Cannot start a background worker."});
            }
            cancel_launch.emplace(context.StopToken(), [source = task->worker.get_stop_source()]() mutable {
              source.request_stop();
            });
            self->commands_.emplace(call.call.value, task);
            while (!task->ready && !task->finished)
              co_await huxerui::Delay(std::chrono::milliseconds(15));
            if (context.StopToken().stop_requested() || approved.revoked.stop_requested())
              co_return Result::Success({.outcome = kit::ToolOutcome::Cancelled});
            if (!task->ready) co_return Result::Failure({kit::ErrorCode::InvalidState, task->Snapshot().status});
            receipt.operation = "shell_background";
            receipt.after = "started";
#else
            co_return Result::Failure(denied);
#endif
          } else {
            approved.stream = [task](std::string_view chunk) { task->Append(chunk); };
            self->commands_.emplace(call.call.value, task);
            auto result = co_await huxerui::RunWorker(self->backend_.command, directory, approved, context.StopToken());
            task->Finish(result);
            if (!result.Succeeded()) {
              if (result.Error().code == kit::ErrorCode::ResultUnknown)
                co_return Result::Success({.outcome = kit::ToolOutcome::ResultUnknown, .reason = result.Error()});
              if (result.Error().code == kit::ErrorCode::AlreadyClosed)
                co_return Result::Success({.outcome = kit::ToolOutcome::Cancelled});
              co_return Result::Failure(result.Error());
            }
            receipt.before = result.Value().truncated ? "1" : "0";
            receipt.after = std::to_string(result.Value().exit_code);
            receipt.output = SanitizeUtf8(result.Value().output);
          }
        }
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
        if (!receipt.Value() || (receipt.Value()->operation != "shell" && !receipt.Value()->operation.starts_with("shell_")))
          co_return Result::Success({});
        co_return Result::Success(Completed(*receipt.Value()));
      },
  };
}

} // namespace ariamist
