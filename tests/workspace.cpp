#include "agent/runtime.h"
#include "workspace/access.h"
#include "workspace/arguments.h"

#include <huxerui/app.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>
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
          plan.preview.summary.contains(prompt.starts_with("undo") ? "− violet" : "− green") &&
          plan.preview.summary.contains(prompt.starts_with("undo") ? "+ green" : "+ violet"), "Incorrect edit preview");
  if (prompt.starts_with("deny @")) {
    auto tree = host->Projects();
    auto session = host->active->value;
    auto before_move = tree.Of(session);
    tree.Assign(session, {}, {});
    host->SaveProjects(tree);
    co_await Until([host] { return !host->busy; });
    Require(host->error->has_value() && host->error->value().provider_code == "project_busy" &&
            host->Projects().Of(session) == before_move, "Moved a session with a pending approval");
    host->error = std::nullopt;
  }
  if (prompt.starts_with("rule-change")) {
    co_await RunWorker([](std::string root) {
      std::ofstream(root + "/docs/AGENTS.md") << "app-docs-guidance changed";
    }, folder);
  }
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
        prompt.starts_with("deny") ? kit::ApprovalDecision::Deny : kit::ApprovalDecision::Approve};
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
  const auto state = prompt == "cancel" ? Cancelled : prompt.starts_with("deny") ? Denied :
                     (prompt == "conflict" || prompt.starts_with("rule-change")) ? Conflict : Succeeded;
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

Task<void> ReviewTool(Host host, std::string prompt, bool allow, kit::ToolCallState expected,
                      std::string preview_contains = {}) {
  auto chat = host->conversation.Get();
  co_await Send(host, prompt, false);
  std::optional<kit::InteractionSnapshot> pending;
  co_await Until([chat, &pending] {
    const auto snapshot = chat->Snapshot();
    for (const auto& item : snapshot->interactions)
      if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
        pending = item;
    return pending.has_value();
  });
  Require(pending.has_value(), "Missing approval for " + prompt);
  const auto& approval = std::get<kit::ToolApproval>(pending->body);
  Require(ariamist::workspace::ValidText(approval.preview.summary), "Broken UTF-8 in " + prompt);
  if (!preview_contains.empty())
    Require(approval.preview.summary.contains(preview_contains), "Missing preview content for " + prompt);
  kit::InteractionReply reply{pending->id, pending->version,
      allow ? kit::ApprovalDecision::Approve : kit::ApprovalDecision::Deny};
  auto result = co_await chat->SubmitAsync(kit::NewCommandId(), reply);
  Require(result.Succeeded(), "Cannot submit approval for " + prompt);
  co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
  auto snapshot = chat->Snapshot();
  if (prompt == "shell") {
    Require(!snapshot->runs.empty(), "Missing shell run");
    const auto& run = snapshot->runs.back();
    Require(run.state == kit::RunState::Succeeded,
            run.failure ? run.failure->message : "Failed after approved shell command");
  }
  const auto it = std::ranges::find(snapshot->tools, approval.call, &kit::ToolCallSnapshot::id);
  Require(it != snapshot->tools.end(), "Approved tool missing from run");
  const auto& tool = *it;
  Require(tool.state == expected,
          "Unexpected tool outcome for " + prompt + " state=" + std::to_string(static_cast<int>(tool.state)) +
          " id=" + tool.id.value + " approval=" + approval.call.value +
          (tool.reason ? " reason=" + tool.reason->message : ""));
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
  if (mode == "deepseek" || mode == "deepseek-restored") {
    if (mode == "deepseek") {
      host->SaveModel({{}, {"anthropic", "deepseek-v4-pro", "messages",
                             "https://api.deepseek.com/anthropic/v1"}, ""}, token);
      co_await Ready(host);
      host->SelectModel(host->Models().back().ref.id);
      co_await Ready(host);
      host->OpenFolder(path);
      co_await Ready(host);
    }
    const auto folder = host->Folder();
    Require(folder && folder->supported && !folder->granted, "DeepSeek folder grant unavailable or implicitly granted");
    host->SetFolderRead(*folder, true);
    co_await Ready(host);
    Require(host->Folder()->granted, "DeepSeek folder authorization failed");
    bool closed = false;
    host->RequestClose([&closed] { closed = true; });
    co_await Until([&closed] { return closed; });
    co_return;
  }
  if (mode == "review" || mode == "review-restored") {
    co_await TestReview(host, mode, base, token, path);
    bool closed = false;
    host->RequestClose([&closed] { closed = true; });
    co_await Until([&closed] { return closed; });
    co_return;
  }
  if (mode == "legacy-tree" || mode == "legacy-upgraded") {
    if (mode == "legacy-tree") {
      host->OpenFolder(path);
      co_await Ready(host);
      auto first = host->active.Get();
      host->OpenFolder(path);
      co_await Ready(host);
      host->OpenFolder(path + "-other/A");
      co_await Ready(host);
      host->ForgetFolder(*host->Folder());
      co_await Ready(host);
      co_await Until([host] { return host->sessions->size() == 4; });
      auto rows = host->sessions.Get();
      for (const auto& row : rows) if (row.id == first) host->Update(row, kit::ArchiveSession{});
      co_await Ready(host);
    } else {
      co_await Until([host] { return host->sessions->size() == 4; });
      auto tree = host->Projects();
      Require(tree.nodes.size() == 2 && tree.chats.size() == 3, "Wrong migrated project count");
      int archived = 0;
      for (const auto& row : host->sessions.Get()) {
        if (row.lifecycle == kit::SessionLifecycle::Archived) ++archived;
        const auto member = tree.Of(row.id.value);
        Require(row.workspace ? member.current == row.workspace->value : member.project.empty(),
                "Wrong migrated conversation identity");
      }
      Require(archived == 1 && host->Folder() && host->Folder()->path.empty() && !host->Folder()->granted,
              "Legacy archive or disconnected selection lost");
    }
    bool closed = false;
    host->RequestClose([&closed] { closed = true; });
    co_await Until([&closed] { return closed; });
    co_return;
  }
  if (mode == "projects" || mode == "projects-restored") {
    auto chat = host->conversation.Get();
    auto observation = co_await chat->ObserveAsync([](auto) {});
    Require(observation.Succeeded(), "Cannot observe project conversation");
    co_await Until([chat] { return chat->Snapshot() != nullptr; });
    const auto session = host->active->value;
    if (mode == "projects") {
      auto shells = co_await host->AvailableShells();
      std::set<std::string> labels;
      for (const auto& shell : shells)
        Require(labels.insert(shell.label).second, "Duplicate shell in settings: " + shell.label);
      ariamist::ModelVersion model{{}, {"openai", "workspace", "chat-completions", base}, ""};
      host->SaveModel(model, token);
      co_await Ready(host);
      host->SelectModel(host->Models().back().ref.id);
      co_await Ready(host);
      co_await Send(host, "locked-tools", true);
      Require(!host->Folder() && !chat->Snapshot()->tools.empty() &&
              chat->Snapshot()->tools.back().state == kit::ToolCallState::Denied,
              "Discovering a locked tool must not give the model access");
      host->OpenFolder(path, {}, {}, true, kit::SessionId{"stale"});
      Require(!host->busy && !host->Folder(), "A stale picker attached a folder to another chat");
      host->OpenFolder(path, {}, {}, false, host->active.Get());
      co_await Ready(host);
      Require(host->active->value == session && host->conversation.Get() == chat && host->Folder() &&
              !host->Folder()->granted && !host->FolderTrusted(host->Folder()->id),
              "Attaching a directory replaced the chat or skipped the trust decision");
      auto tree = host->Projects();
      auto project = tree.Of(session).project;
      auto group = tree.Add("", "Community", true);
      auto sub = tree.Add(group, "Libraries", true);
      Require(tree.Move(project, sub), "Failed to group a newly attached workspace");
      tree.Find(project)->name = "Workspace";
      host->SaveProjects(tree);
      co_await Ready(host);
      host->OpenFolder(path + "/docs", project);
      co_await Ready(host);
      Require(host->folder_unavailable, "Nested root accepted");
      host->OpenFolder(path + "-kit", project);
      co_await Ready(host);
      tree = host->Projects();
      auto p = tree.Find(project);
      Require(p && p->roots.size() == 2, "Cannot attach two roots");
      p->roots[0].alias = "app";
      p->roots[1].alias = "kit";
      tree.rules = "user-guidance";
      p->rules = "project-guidance";
      const auto first = p->roots[0].folder, second = p->roots[1].folder;
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(host->Folder() && !host->Folder()->granted, "Implicit folder grant");
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
      co_await Send(host, "only-app @app/docs/edit.txt", true);
      const auto prior = chat->Snapshot();
      auto last_user = std::ranges::find(prior->messages.rbegin(), prior->messages.rend(),
                                         kit::MessageAuthor::User, &kit::Message::author);
      Require(last_user != prior->messages.rend(), "Missing user message before rewind");
      std::string restored;
      host->RewindTo(*last_user, false, [&](std::string draft) { restored = std::move(draft); });
      co_await Ready(host);
      Require(host->active->value == session && host->conversation.Get() == chat &&
              host->Projects().Of(session) == tree.Of(session) && host->Folder() && host->Folder()->granted &&
              restored == "only-app @app/docs/edit.txt", "Rewind lost the project, folder grant or draft");
      tree.chats[session].current = second;
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(!host->Folder()->granted, "Second directory inherited permissions");
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
      co_await Send(host, "both @app/docs/edit.txt @kit/docs/edit.txt", true);
      co_await Send(host, "discover @app/docs/edit.txt", true);
      co_await Send(host, "ambiguous", true);
      co_await ReviewEdit(host, "deny @kit/docs/edit.txt", "color: green");
      tree.chats[session].current = first;
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(host->Folder()->granted, "First grant lost");
      co_await ReviewEdit(host, "rule-change @app/docs/edit.txt", "color: green");
      co_await ReviewEdit(host, "approve @app/docs/edit.txt", "color: violet");
      co_await ReviewEdit(host, "undo @app/docs/edit.txt", "color: green");
      host->SetFolderRead(*host->Folder(), false);
      co_await Ready(host);
      tree.chats[session].current = second;
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(host->Folder()->granted, "Revoked the unrelated root");
      co_await Send(host, "only-kit @kit/docs/edit.txt", true);
      host->PreviewRules("@kit/docs/edit.txt");
      co_await Ready(host);
      Require(host->RulePreview().contains("kit/docs/AGENTS.md") && !host->RulePreview().contains("app/"),
              "Incorrect rule preview");
      for (int size : {16384, 16385, -1}) {
        co_await RunWorker([](std::string file, int count) {
          std::ofstream(file, std::ios::binary) << (count < 0 ? std::string("\xff") : std::string(count, 'z'));
        }, path + "-kit/docs/AGENTS.md", size);
        host->PreviewRules("@kit/docs/edit.txt");
        co_await Ready(host);
        Require(host->RulePreview().contains(size < 0 ? "invalid UTF-8" : size == 16384 ? "16384 B" : "limit exceeded"),
                "Rule size or encoding check failed");
      }
    } else {
      auto member = host->Projects().Of(session);
      Require(host->Projects().Path(member.project) == "Community / Libraries / Workspace" &&
              host->Folder() && host->Folder()->path == path + "-kit" && !host->Folder()->granted,
              "Project restart lost selection or retained permissions");
      auto tree = host->Projects();
      auto p = tree.Find(member.project);
      auto original = p->roots.front().folder;
      auto shared = p->roots.back().folder;
      auto other = tree.Add({}, "Another", false);
      Require(tree.Attach(other, shared, "shared"), "Cannot share a directory");
      host->SaveProjects(tree);
      co_await Ready(host);
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
      Require(host->Folder()->granted, "Reauthorization failed");
      tree.Assign(session, other, {});
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(host->Folder()->id.value == shared && !host->Folder()->granted, "Cross-project grant leak");
      tree.Remove(other);
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(!host->Folder() && host->active->value == session, "Removing project lost the conversation");
      host->NewProjectChat(member.project);
      co_await Ready(host);
      Require(host->Folder()->id.value == original && !host->Folder()->granted, "Wrong primary folder");
      auto existing = host->active.Get();
      tree = host->Projects();
      auto& roots = tree.Find(member.project)->roots;
      std::swap(roots.front(), roots.back());
      host->SaveProjects(tree);
      co_await Ready(host);
      Require(host->Folder()->id.value == original, "Changing the primary changed an existing selection");
      host->NewProjectChat(member.project);
      co_await Ready(host);
      Require(host->Folder()->id.value == shared && !host->Folder()->granted, "New primary not selected");
      tree = host->Projects();
      Require(tree.Detach(member.project, original) && tree.Of(existing.value).current.empty(),
              "Removed directory silently redirected a chat");
      host->SaveProjects(tree);
      co_await Ready(host);
      host->Open(existing);
      co_await Ready(host);
      Require(!host->Folder(), "Removed root remained selected");

      const auto before = host->Projects();
      for (const auto& invalid : {path, path + "/docs", path + "/missing"}) {
        host->CreateProject({}, "Rejected", {{path, true}, {invalid, false}});
        co_await Ready(host);
        Require(host->folder_unavailable && host->Projects() == before && host->active.Get() == existing,
                "invalid multi-folder selection partially created a project");
      }
      host->CreateProject({}, "Combined", {{path, false}, {path + "-kit", true}});
      co_await Ready(host);
      const auto combined = host->Projects().Of(host->active->value);
      const auto* created = host->Projects().Find(combined.project);
      Require(created && created->roots.size() == 2 && created->roots[0].folder == original &&
              created->roots[1].folder == shared && combined.current == original && host->Folder() &&
              !host->Folder()->granted && !host->FolderTrusted({original}) && host->FolderTrusted({shared}),
              "multi-folder project lost root order or applied trust to the wrong folder");
      const auto combined_chat = host->active.Get();
      const auto original_roots = created->roots;
      const auto snapshot = host->Projects();
      host->EditProject(combined.project, "Invalid", {{path + "-other/A", true}, {path + "/docs"}, {path}});
      co_await Ready(host);
      Require(host->folder_unavailable && host->Projects() == snapshot && host->active.Get() == combined_chat,
              "invalid edit changed the project or active chat");
      host->EditProject(combined.project, "Edited", {{path + "-kit"}, {path, true}});
      co_await Ready(host);
      const auto* edited = host->Projects().Find(combined.project);
      Require(edited && edited->name == "Edited" && edited->roots.size() == 2 &&
              edited->roots[0] == original_roots[1] && edited->roots[1] == original_roots[0] &&
              host->active.Get() == combined_chat && host->Projects().Of(combined_chat.value) == combined &&
              !host->FolderTrusted({original}) && host->FolderTrusted({shared}),
              "reorder changed root identity, trust or existing chat selection");
      host->NewProjectChat(combined.project);
      co_await Ready(host);
      const auto added_chat = host->active.Get();
      Require(host->Folder() && host->Folder()->id.value == shared, "new chat ignored edited primary folder");
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
      Require(host->Folder()->granted, "cannot grant edited primary");
      host->EditProject(combined.project, "Edited", {{path + "-extra", false}, {path}});
      co_await Ready(host);
      const auto* changed = host->Projects().Find(combined.project);
      Require(changed && changed->roots.size() == 2 && changed->roots[1] == original_roots[0] &&
              host->ProjectFolderPath(changed->roots[0]) == path + "-extra" &&
              !host->FolderTrusted({changed->roots[0].folder}) && host->active.Get() == added_chat &&
              !host->Folder() && host->Projects().Of(combined_chat.value) == combined,
              "removing the primary lost retained roots, redirected a chat or applied incorrect trust");
      host->EditProject(combined.project, "Edited", {});
      co_await Ready(host);
      Require(host->Projects().Find(combined.project)->roots.empty() &&
              host->Projects().Of(combined_chat.value).current.empty() && host->active.Get() == added_chat,
              "removing all roots lost the project or left a stale selection");
      host->EditProject(combined.project, "Edited", {{path + "-kit", true}, {path, false}});
      co_await Ready(host);
      Require(host->Folder() && host->Folder()->id.value == shared && !host->Folder()->granted &&
              host->Projects().Of(combined_chat.value).current == shared,
              "adding folders to an empty project restored a revoked grant or selected the wrong primary");
    }
    observation.Value().Reset();
    bool closed = false;
    host->RequestClose([&closed] { closed = true; });
    co_await Until([&closed] { return closed; });
    co_return;
  }
  if (mode == "folder") {
    co_await TestPolicy(path);
    Require(co_await RunWorker(ariamist::TestCommandTermination, path), "Process timeout or cancellation failed");
    Require(co_await RunWorker(TestReadLimits, path), "File read limits failed");
  }
  if (mode == "folder" || mode == "office" || mode == "personal") {
    ariamist::ModelVersion model{{}, {"compatible", "workspace", "chat-completions", base}, ""};
    host->SaveModel(model, token);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id);
    co_await Ready(host);
    if (mode == "personal") {
      auto directory = host->PersonalSkillDirectory();
      Require(!host->Folder() && directory && directory->IsDirectory(), "Missing personal skill directory");
      auto package = directory->Child("format");
      Require(package.Child("references").CreateDirectories(), "Missing references folder");
      std::ofstream(package.Child("SKILL.md").Path()) << "personal-instructions";
      std::ofstream(package.Resolve("references/sample.md").Path()) << "personal-reference";
      auto catalog = co_await host->ListSkills();
      Require(catalog.Succeeded() && catalog.Value().size() == 1, "Missing personal skill");
      auto ref = catalog.Value().front().ref;
      Require(ref.id.value == "personal/format", "Personal skill identity");
      auto chat = host->conversation.Get();
      auto observation = co_await chat->ObserveAsync([](auto) {});
      Require(observation.Succeeded(), "Cannot observe ordinary chat");
      co_await SendSkill(host, ref, "personal-skill", {});
      host->SetSkillEnabled({}, "format", false);
      co_await Ready(host);
      Require((co_await host->ListSkills()).Value().empty() && (co_await host->InspectSkills(true)).size() == 1,
              "Disabled personal skill not confined to settings");
      co_await SendSkill(host, ref, "disabled-skill", kit::ErrorCode::PermissionDenied);
      host->OpenFolder(path);
      co_await Ready(host);
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
      auto project = co_await SelectedSkill(host);
      host->SetSkillEnabled({}, "format", true);
      co_await Ready(host);
      auto both = co_await host->ListSkills();
      Require(both.Value().size() == 3 && both.Value()[0].ref == ref && both.Value()[1].ref == project,
              "Personal and project skills shadowed each other");
      bool closed = false;
      host->RequestClose([&closed] { closed = true; });
      co_await Until([&closed] { return closed; });
      co_return;
    }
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
  if (mode == "office") {
    host->SetFolderRead(folder, true);
    co_await Ready(host);
    auto granted = *host->Folder();
    co_await ReviewTool(host, "office-deny", false, kit::ToolCallState::Denied, "项目报告");
    Require(!(co_await host->OpenOfficeAsync(granted, "docs/test.docx")), "Denied Office file created");
    co_await ReviewTool(host, "office-new", true, kit::ToolCallState::Succeeded, "项目报告");
    auto prior = co_await host->OpenOfficeAsync(granted, "docs/test.docx");
    Require(prior && prior->text.starts_with("PK"), "Cannot open Office snapshot");
    co_await Send(host, "office-read", true);
    co_await ReviewTool(host, "office-edit", true, kit::ToolCallState::Succeeded, "Updated");
    ariamist::Replacement stale{"docs/test.docx", prior->version, prior->text};
    auto conflict = co_await host->SaveOfficeAsync(granted, stale);
    Require(!conflict.Succeeded(), "Stale Office save overwrote an edit");
    co_await Send(host, "office-check", true);
    co_await ReviewTool(host, "office-sheet", true, kit::ToolCallState::Succeeded, "=A1*2");
    co_await Send(host, "office-grid", true);
    co_await ReviewTool(host, "office-deck", true, kit::ToolCallState::Succeeded, "Presenter");
    co_await Send(host, "office-slides", true);
    ariamist::Replacement copy{"docs/copy.docx", "", prior->text};
    auto saved = co_await host->SaveOfficeAsync(granted, copy);
    Require(saved.Succeeded(), "Office save as failed");
    auto duplicate = co_await host->SaveOfficeAsync(granted, copy);
    Require(!duplicate.Succeeded(), "Office save as replaced existing file");
    host->SetFolderRead(folder, false);
    co_await Ready(host);
    copy.path = "docs/revoked.docx";
    auto revoked = co_await host->SaveOfficeAsync(granted, copy);
    Require(!revoked.Succeeded() && !(co_await host->OpenOfficeAsync(granted, "docs/copy.docx")),
            "Revoked Office access still worked");
  } else if (mode == "folder") {
    Require(folder.path == path && folder.supported, "Wrong directory or model capabilities");
    Require((co_await host->ListSkills()).Value().empty(), "Unapproved skill discovery");
    Require((co_await host->InspectSkills()).empty(), "Unapproved skill preview");
    co_await Send(host, "ordinary", true);
    host->SetFolderRead(folder, true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Cannot enable reading");
    auto original = co_await SelectedSkill(host);
    auto granted = *host->Folder();
    host->SetSkillEnabled(granted, "format", false);
    co_await Ready(host);
    auto visible = co_await host->ListSkills();
    Require(visible.Succeeded() && visible.Value().size() == 1 && visible.Value().front().name == "unselected",
            "Disabled skill remained in picker");
    auto catalog = co_await host->InspectSkills();
    Require(catalog.size() == 2 && catalog.front().instructions == "# selected-markdown" &&
            catalog.front().resources.size() == 1 && catalog.front().resources.contains("references/sample.md"),
            "Settings lost a disabled skill or exposed a symlink");
    Require(host->SkillEnabled({"other-folder"}, "format"), "Disabled a skill in another folder");
    co_await SendSkill(host, original, "disabled-skill", kit::ErrorCode::PermissionDenied);
    host->SetSkillEnabled(granted, "format", true);
    co_await Ready(host);
    Require((co_await SelectedSkill(host)) == original, "Re-enabling changed the skill revision");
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
    const auto before_shell = ariamist::CommandLaunches();
    host->SetApprovalMode(ariamist::SessionApproval::AllowAll);
    Require(host->ApprovalMode() == ariamist::SessionApproval::AllowAll, "Auto-approval not active");
    co_await ReviewTool(host, "deny-sudo", false, kit::ToolCallState::Denied, "Administrator access");
    co_await ReviewTool(host, "deny-pkexec", false, kit::ToolCallState::Denied, "Timeout: 120s");
    host->SetApprovalMode(ariamist::SessionApproval::Ask);
    Require(ariamist::CommandLaunches() == before_shell, "Denied administrator command launched");
    co_await ReviewTool(host, "shell", true, kit::ToolCallState::Succeeded, "printf shell-ok");
    Require(ariamist::CommandLaunches() == before_shell + 1, "Replayed command during batched follow-up");
    co_await ReviewTool(host, "shell-fail", true, kit::ToolCallState::Succeeded, "exit 7");
    const auto failed_call = chat->Snapshot()->tools.back().id.value;
    auto failed_log = co_await host->CommandLog(host->active.Get(), failed_call);
    Require(failed_log && failed_log->command.contains("exit 7") && failed_log->output == "shell-fail" &&
            failed_log->exit_code == 7, "Missing foreground log");
    co_await ReviewTool(host, "deny-shell", false, kit::ToolCallState::Denied, "printf denied");
    co_await ReviewTool(host, "deny-job", false, kit::ToolCallState::Denied, "Background");
    Require(host->BackgroundCommands().empty() && ariamist::CommandLaunches() == before_shell + 2,
            "Denied background shell launched");
    co_await ReviewTool(host, "serve", true, kit::ToolCallState::Succeeded, "Background");
    auto jobs = host->BackgroundCommands();
    Require(jobs.size() == 1, "Server not running after turn");
    auto live = co_await host->CommandLog(host->active.Get(), jobs.front());
    for (int i = 0; i < 100 && live && live->output.empty(); ++i) {
      co_await Delay(std::chrono::milliseconds(30));
      live = co_await host->CommandLog(host->active.Get(), jobs.front());
    }
    Require(live && live->running && !live->output.empty(), "Missing live log");
    Require(!(co_await host->CommandLog({"other-session"}, jobs.front())), "Leaked another session's log");
    co_await ReviewTool(host, "logs", true, kit::ToolCallState::Succeeded, "logs");
    co_await ReviewTool(host, "stop-job", true, kit::ToolCallState::Succeeded, "stop");
    co_await Until([host] { return host->BackgroundCommands().empty(); });
    co_await ReviewTool(host, "watch", true, kit::ToolCallState::Succeeded, "Background");
    Require(host->BackgroundCommands().size() == 1, "Missing background watcher");
    co_await ReviewTool(host, "create", true, kit::ToolCallState::Succeeded, "docs/created.txt");
    co_await ReviewTool(host, "big-edit", true, kit::ToolCallState::Succeeded, "docs/created.txt");
    co_await Send(host, "dot-read", true);
    co_await ReviewTool(host, "dot-edit", true, kit::ToolCallState::Succeeded, ".gitignore");
    co_await ReviewTool(host, "dot-create", true, kit::ToolCallState::Succeeded, ".github/workflows/build.yml");
    co_await ReviewTool(host, "multi-hunk", true, kit::ToolCallState::Succeeded, "line ");
    host->SetFolderRead(folder, false);
    co_await Ready(host);
    Require(!host->Folder()->granted, "Revocation ignored");
    co_await Until([host] { return host->BackgroundCommands().empty(); });
    Require((co_await host->ListSkills()).Value().empty(), "Revoked skills remained visible");
    Require((co_await host->InspectSkills()).empty(), "Revoked skills remained in settings");
    host->SetSkillEnabled(granted, "format", false);
    Require(!host->busy && host->SkillEnabled(folder.id, "format"), "Expired grant changed skill settings");
    co_await SendSkill(host, current, "revoked-skill", kit::ErrorCode::PermissionDenied);
    co_await Send(host, "revoked", true);
    host->SelectModel({"ariamist.echo"});
    co_await Ready(host);
    Require(!host->Folder()->supported, "Echo can access files");
    host->SetFolderRead(folder, true);
    Require(!host->busy && !host->Folder()->granted, "Stale model approval accepted");
    host->SelectModel(folder.model.id);
    co_await Ready(host);
    host->SetFolderRead(host->Folder().value(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Second authorization failed");
    host->SelectModel({"ariamist.echo"});
    co_await Ready(host);
    Require(!host->Folder()->granted && host->Folder()->other_grant, "Cannot revoke other model grant");
    co_await Send(host, "local", true);
    auto snapshot = chat->Snapshot();
    auto* text = std::get_if<kit::TextBlock>(&snapshot->messages.back().blocks.front().body);
    Require(text && text->text == "Echo: local", "Echo lost the workspace prompt");
    host->SetFolderRead(*host->Folder(), false);
    co_await Ready(host);
    host->SelectModel(folder.model.id);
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
    host->SelectModel({"ariamist.echo"});
    co_await Ready(host);
    host->SetModelEnabled(folder.model.id, false);
    co_await Ready(host);
    Require(!host->Folder()->other_grant, "Disabled model retained authorization");
    host->SetModelEnabled(folder.model.id, true);
    co_await Ready(host);
    host->SelectModel(folder.model.id);
    co_await Ready(host);
    host->SetFolderRead(*host->Folder(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Re-enabled model cannot request access");
    host->SetSkillEnabled(*host->Folder(), "format", false);
    co_await Ready(host);
  } else if (mode == "crash") {
    Require(!host->SkillEnabled(folder.id, "format"), "Disabled skill setting lost on restart");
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
