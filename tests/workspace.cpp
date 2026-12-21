#include "agent/runtime.h"
#include "workspace/access.h"

#include <huxerui/app.h>

#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace ariamist {
int CommandLaunches();
bool TestCommandTermination(std::string path);
} // namespace ariamist

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;

void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);

bool TestReadLimits(std::string path) {
  auto backend = ariamist::DesktopDirectories();
  auto root = backend.inspect(path);
  if (!root || backend.inspect(path + "/link") || backend.inspect("relative")) return false;
  for (const auto* path : {"f\u202etest", "f\u2028test", "f\x1btest", "f\xff"})
    if (ariamist::WorkspaceAccess::ValidPath(path)) return false;
  if (!ariamist::WorkspaceAccess::ValidPath("文档/例子.txt")) return false;
  for (const auto* denied : {"", "../outside.txt", "/outside.txt", "escape.txt", "hard.txt", "link/outside.txt",
                             ".env", "docs", "pipe", "oversize", "binary", "invalid", "docs//example.txt"}) {
    if (backend.read(*root, denied, {})) return false;
  }
  std::stop_source cancelled;
  cancelled.request_stop();
  if (backend.read(*root, "docs/example.txt", cancelled.get_token())) return false;
  if (backend.read(*root, "limit", {}) != std::string(65536, 'a')) return false;
  root->identity += "-stale";
  return !backend.read(*root, "docs/example.txt", {});
}

Task<void> TestPolicy(std::string path);

std::string ReadSample(std::string folder) {
  auto backend = ariamist::DesktopDirectories();
  auto root = backend.inspect(folder);
  if (!root) return {};
  return backend.read(*root, "docs/edit.txt", {}).value_or("");
}

Task<void> ReviewEdit(Host host, std::string prompt, std::string expected) {
  const auto folder = host->Folder()->path;
  auto chat = host->conversation.Get();
  auto before = co_await RunWorker(ReadSample, folder);
  co_await Send(host, prompt, false);
  std::optional<kit::InteractionSnapshot> approval;
  co_await Until([chat, &approval] {
    auto snapshot = chat->Snapshot();
    for (const auto& item : snapshot->interactions) {
      if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
        approval = item;
    }
    return approval.has_value();
  });
  Require(co_await RunWorker(ReadSample, folder) == before, "Preview mutated target");
  auto& plan = std::get<kit::ToolApproval>(approval->body);
  Require(plan.preview.summary.contains("docs/edit.txt") && plan.preview.targets.size() == 1 &&
          plan.preview.targets.front().expected && plan.preview.title.contains("Ariamist") &&
          plan.preview.summary.contains(prompt == "undo" ? "− violet" : "− green") &&
          plan.preview.summary.contains(prompt == "undo" ? "+ green" : "+ violet"), "Incorrect edit preview");
  if (prompt == "conflict") {
    co_await RunWorker([](std::string root) {
      std::ofstream(root + "/docs/edit.txt") << "external";
    }, folder);
  }
  if (prompt == "cancel") {
    auto result = co_await chat->CancelAsync(kit::NewCommandId(), *approval->run);
    Require(result.Succeeded(), "Cannot cancel edit");
  } else {
    kit::InteractionReply reply{approval->id, approval->version,
        prompt == "deny" ? kit::ApprovalDecision::Deny : kit::ApprovalDecision::Approve};
    const auto command = kit::NewCommandId();
    auto result = co_await chat->SubmitAsync(command, reply);
    Require(result.Succeeded(), "Cannot submit approval");
    if (prompt == "approve") {
      auto replay = co_await chat->SubmitAsync(command, reply);
      Require(replay.Succeeded(), "Approval replay was not deduplicated");
    }
  }
  co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
  const auto snapshot = chat->Snapshot();
  auto& tool = snapshot->tools.back();
  using enum kit::ToolCallState;
  const auto state = prompt == "cancel" ? Cancelled : prompt == "deny" ? Denied :
                     prompt == "conflict" ? Conflict : Succeeded;
  Require(tool.id == plan.call && tool.state == state, "Unexpected tool outcome for " + prompt +
      " (" + std::to_string(static_cast<int>(tool.state)) + ")");
  if (state == Succeeded)
    Require(tool.effects.size() == 1 && tool.effects.front().state == kit::ResourceEffectState::Applied &&
            tool.effects.front().undo && tool.effects.front().undo->handle == plan.call.value, "Missing undo information");
  Require(co_await RunWorker(ReadSample, folder) == expected, "Wrong target after " + prompt);
}

Task<void> ReviewCommand(Host host, std::string prompt) {
  auto chat = host->conversation.Get();
  const int launches = ariamist::CommandLaunches();
  co_await Send(host, prompt, false);
  std::optional<kit::InteractionSnapshot> pending;
  co_await Until([chat, &pending] {
    const auto snapshot = chat->Snapshot();
    for (const auto& item : snapshot->interactions)
      if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
        pending = item;
    return pending.has_value();
  });
  const auto& approval = std::get<kit::ToolApproval>(pending->body);
  const bool deny = prompt == "deny-command";
  Require(approval.preview.summary.contains(prompt == "count" ? "/usr/bin/wc -l" : "/usr/bin/mkdir -m 0700 -- marker") &&
          approval.preview.summary.contains(host->Folder()->path), "Missing command or target");
  Require(ariamist::CommandLaunches() == launches, "Started process before approval");
  kit::InteractionReply reply{pending->id, pending->version,
      deny ? kit::ApprovalDecision::Deny : kit::ApprovalDecision::Approve};
  auto result = co_await chat->SubmitAsync(kit::NewCommandId(), reply);
  Require(result.Succeeded(), "Cannot review command");
  co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
  auto snapshot = chat->Snapshot();
  const auto& tool = snapshot->tools.back();
  Require(tool.id == approval.call && tool.state == (deny ? kit::ToolCallState::Denied : kit::ToolCallState::Succeeded),
          "Incorrect command outcome for " + prompt);
  Require(ariamist::CommandLaunches() == launches + (deny ? 0 : 1), "Wrong number of process starts");
}

Task<void> SendSkill(Host host, kit::SkillRef ref, std::string prompt, std::optional<kit::ErrorCode> expected) {
  auto chat = host->conversation.Get();
  kit::SendInput message{.text = std::move(prompt), .skills = {ref}};
  auto sent = co_await chat->SendAsync(kit::NewCommandId(), std::move(message), host->next.Get());
  Require(sent.Succeeded(), "Skill request rejected before the run");
  auto id = std::get<kit::RunAccepted>(sent.Value().outcome).run;
  co_await Until([chat, id, expected] {
    auto view = chat->Snapshot();
    if (!view || view->runs.empty() || view->runs.back().id != id || view->summary.active_run) return false;
    auto& run = view->runs.back();
    if (expected) Require(run.failure && run.failure->code == *expected, "Unexpected skill failure");
    else if (run.failure) throw std::runtime_error("Skill run failed: " + run.failure->message);
    else Require(run.state == kit::RunState::Succeeded && run.active_skills.size() == 1, "Missing active skill");
    return true;
  });
}

Task<kit::SkillRef> SelectedSkill(Host host) {
  auto result = co_await host->ListSkills();
  Require(result.Succeeded() && result.Value().size() == 2, "Invalid skill catalog");
  auto ref = result.Value().front().ref;
  Require(ref.source.value == "workspace.skills" && ref.id.value == "format" && ref.version, "Missing version");
  co_return ref;
}

Task<void> DenyExternalAction(Host host, std::string base);

Task<void> TestReview(Host host, std::string mode, std::string base, std::string token, std::string path);

Task<void> TestWorkspace(std::string mode, std::string base, std::string token) {
  const auto path = std::string(std::getenv("ARIAMIST_TEST_FOLDER"));
  bool available = mode != "unsupported";
  ariamist::HostOptions options;
  options.database = File(std::getenv("ARIAMIST_TEST_PROFILE"));
  options.available = [&available](ariamist::HostCapability c) {
    using enum ariamist::HostCapability;
    return c == Storage || c == Credentials || (available && (c == Workspace || c == Process));
  };
  options.credentials.save = [token](std::string, std::string value) -> Task<bool> { co_return value == token; };
  options.credentials.read = [token](std::string) -> kit::Async<std::string> {
    co_return kit::AgentResult<std::string>::Success(token);
  };
  auto host = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options));
  host->Start();
  co_await Ready(host);
  if (mode == "review" || mode == "review-restored") {
    co_await TestReview(host, mode, base, token, path);
    bool closed = false;
    host->RequestClose([&closed] { closed = true; });
    co_await Until([&closed] { return closed; });
    co_return;
  }
  if (mode == "folder") {
    co_await TestPolicy(path);
    Require(co_await RunWorker(ariamist::TestCommandTermination, path), "Process timeout or cancellation failed");
    Require(co_await RunWorker(TestReadLimits, path), "File read limits failed");
    ariamist::ModelVersion model{{}, {"openai", "workspace", "chat-completions", base}, ""};
    host->SaveModel(model, token);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, false);
    co_await Ready(host);
    auto original = host->active.Get();
    host->OpenFolder(path + "/not-found");
    co_await Ready(host);
    Require(host->folder_unavailable && host->active.Get() == original, "Invalid folder changed current chat");
    host->OpenFolder(path);
    co_await Ready(host);
    Require(host->active.Get() != original, "Folder chat not created");
  }
  auto chat = host->conversation.Get();
  auto observation = co_await chat->ObserveAsync([](auto) {});
  Require(observation.Succeeded(), "Cannot observe folder chat");
  co_await Until([host, chat] { return chat->Snapshot() && host->Folder(); });
  auto folder = host->Folder().value();
  Require(!folder.granted, "Restored a stale read authorization");
  if (mode == "folder") {
    Require(folder.path == path && folder.supported, "Wrong directory or model capabilities");
    Require((co_await host->ListSkills()).Value().empty(), "Unapproved skill discovery");
    co_await Send(host, "ordinary", true);
    host->SetFolderRead(folder, true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Cannot enable reading");
    auto original = co_await SelectedSkill(host);
    co_await RunWorker([](std::string root) {
      std::ofstream(root + "/skills/format/references/sample.md") << "skill-reference";
    }, path);
    co_await SendSkill(host, original, "stale-skill", kit::ErrorCode::Conflict);
    auto current = co_await SelectedSkill(host);
    Require(current != original, "Modified skill resource retained the previous revision");
    co_await SendSkill(host, current, "use-skill", {});
    co_await Send(host, "valid", true);
    co_await Send(host, "outside", true);
    co_await Send(host, "symlink", true);
    co_await Send(host, "search", true);
    co_await ReviewEdit(host, "deny", "color: green");
    co_await ReviewEdit(host, "cancel", "color: green");
    co_await Send(host, "before", true);
    co_await ReviewEdit(host, "approve", "color: violet");
    co_await Send(host, "after", true);
    co_await DenyExternalAction(host, base);
    Require(co_await RunWorker(ReadSample, path) == "color: violet", "External denial affected the edit");
    co_await ReviewEdit(host, "undo", "color: green");
    co_await ReviewEdit(host, "conflict", "external");
    auto launches = ariamist::CommandLaunches();
    co_await Send(host, "unknown-command", true);
    co_await Send(host, "outside-command", true);
    Require(ariamist::CommandLaunches() == launches, "Unapproved process started");
    co_await ReviewCommand(host, "deny-command");
    co_await ReviewCommand(host, "make");
    co_await ReviewCommand(host, "count");
    host->SetFolderRead(folder, false);
    co_await Ready(host);
    Require(!host->Folder()->granted, "Revocation ignored");
    Require((co_await host->ListSkills()).Value().empty(), "Revoked skills remained visible");
    co_await SendSkill(host, current, "revoked-skill", kit::ErrorCode::PermissionDenied);
    co_await Send(host, "revoked", true);
    host->SelectModel({"ariamist.echo"}, true);
    co_await Ready(host);
    Require(!host->Folder()->supported, "Echo can access files");
    host->SetFolderRead(folder, true);
    Require(!host->busy && !host->Folder()->granted, "Stale model approval accepted");
    host->SelectModel({}, true);
    co_await Ready(host);
    host->SetFolderRead(host->Folder().value(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Second authorization failed");
    host->SelectModel({"ariamist.echo"}, true);
    co_await Ready(host);
    Require(!host->Folder()->granted && host->Folder()->other_grant, "Cannot revoke other model grant");
    co_await Send(host, "local", true);
    auto snapshot = chat->Snapshot();
    auto* text = std::get_if<kit::TextBlock>(&snapshot->messages.back().blocks.front().body);
    Require(text && text->text == "Echo: local", "Echo lost the workspace prompt");
    host->SetFolderRead(*host->Folder(), false);
    co_await Ready(host);
    host->SelectModel({}, true);
    co_await Ready(host);
    Require(!host->Folder()->granted, "Old model grant survived revocation");
    host->SetFolderRead(*host->Folder(), true);
    co_await Ready(host);
    host->SaveModel(host->Models().back(), token);
    co_await Ready(host);
    Require(!host->Folder()->granted && !host->Folder()->other_grant &&
            host->Folder()->model.version == 2, "Revision inherited reading permission");
    host->SetFolderRead(*host->Folder(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Revision cannot request access");
    host->SelectModel({"ariamist.echo"}, false);
    co_await Ready(host);
    host->SetModelEnabled(folder.model.id, false);
    co_await Ready(host);
    Require(!host->Folder()->other_grant, "Disabled model retained authorization");
    host->SetModelEnabled(folder.model.id, true);
    co_await Ready(host);
    host->SelectModel(folder.model.id, false);
    co_await Ready(host);
    host->SetFolderRead(*host->Folder(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Re-enabled model cannot request access");
  } else if (mode == "crash") {
    host->SetFolderRead(folder, true);
    co_await Ready(host);
    co_await ReviewEdit(host, "crash", "color: violet");
    throw std::runtime_error("Missed interruption");
  } else if (mode == "verified" || mode == "unknown") {
    auto snapshot = chat->Snapshot();
    Require(!snapshot->tools.empty(), "Missing call after restart");
    const auto& tool = snapshot->tools.back();
    Require(tool.tool.id.value == "edit_file" && tool.plan.has_value(), "Original plan missing");
    if (mode == "verified") {
      Require(tool.state == kit::ToolCallState::Succeeded && tool.effects.size() == 1 &&
              tool.effects.front().undo && tool.effects.front().undo->handle == tool.id.value,
              "Could not recover known effect");
    } else {
      Require(tool.state == kit::ToolCallState::ResultUnknown, "Unverified edit must stay unknown");
      Require(!snapshot->runs.empty() && snapshot->runs.back().id == tool.run &&
              snapshot->summary.run_state == kit::RunState::Failed && snapshot->runs.back().failure &&
              snapshot->runs.back().failure->code == kit::ErrorCode::ResultUnknown,
              "Uncertain result missing from the run feedback");
      auto result = co_await chat->RetryAsync(kit::NewCommandId(), tool.run);
      Require(!result.Succeeded() && result.Error().code == kit::ErrorCode::ResultUnknown, "Retried uncertain edit");
    }
  } else if (mode == "unsupported") {
    Require(!host->CanOpenFolder() && !folder.supported, "Desktop capability leaked");
    host->SetFolderRead(folder, true);
    Require(!host->busy && !host->Folder()->granted, "Unsupported grant succeeded");
    co_await Send(host, "unsupported", true);
  } else if (mode == "moved") {
    host->SetFolderRead(folder, true);
    co_await Ready(host);
    Require(!host->Folder()->granted && host->folder_unavailable, "Replacement directory reused authorization");
    host->OpenFolder(path);
    co_await Ready(host);
    co_await Until([host, folder] { return host->Folder() && host->Folder()->session != folder.session; });
    Require(host->Folder()->id == folder.id && host->Folder()->path == path, "Moved folder lost its identity");
    host->ForgetFolder(host->Folder().value());
    co_await Ready(host);
    Require(host->Folder()->path.empty() && !host->Folder()->supported, "Forgotten folder retained access");
    host->Open(folder.session);
    co_await Ready(host);
    Require(host->Folder()->path.empty(), "Other chat retained forgotten folder");
  } else {
    Require(mode == "forgotten" && folder.path.empty(), "Forgotten workspace restored");
    host->Update(chat->Snapshot()->summary, kit::DeleteSession{});
    co_await Ready(host);
    Require(host->active.Get() != folder.session, "Deleted folder chat still active");
  }
  observation.Value().Reset();
  bool closed = false;
  host->RequestClose([&closed] { closed = true; });
  co_await Until([&closed] { return closed; });
}

} // namespace test
