#include "agent/runtime.h"

#include <huxerui/app.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;
using ariamist::Preset;
using ariamist::PresetTools;

void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);

namespace {
Preset Find(Host host, const std::string& name) {
  for (auto& p : host->Presets()) if (p.name == name) return p;
  throw std::runtime_error("Missing preset " + name);
}

Task<void> Save(Host host, std::string base, std::string token) {
  host->SaveModel({{}, {"openai", "roles", "chat-completions", base}, ""}, token);
  co_await Ready(host);
  kit::ModelId model;
  for (const auto& saved : host->Models()) if (saved.endpoint.model == "roles") model = saved.ref.id;
  Require(!model.value.empty(), "Missing preset model");
  host->SavePreset({.name = "Review", .instructions = "Read only.", .model = model, .tools = PresetTools::Read});
  co_await Ready(host);
  auto reviewer = Find(host, "Review");
  Require(!host->CanStartPreset(reviewer), "Unregistered preset exposed");
  Preset executor{.name = "Execute", .instructions = "Delegate a review.", .model = model,
                  .tools = PresetTools::Edit, .delegates = {reviewer.Ref().id}};
  host->SavePreset(executor);
  co_await Ready(host);
  executor.name = "Limited";
  executor.calls = 0;
  host->SavePreset(executor);
  co_await Ready(host);
  executor.name = "Unsafe";
  executor.tools = PresetTools::None;
  host->SavePreset(executor);
  Require(host->error->has_value() && host->Presets().size() == 3, "Delegate escalation accepted");
  host->OpenFolder(std::getenv("ARIAMIST_TEST_FOLDER"));
  co_await Ready(host);
}

Task<void> Run(Host host, std::string mode) {
  const auto role = Find(host, mode == "budget" ? "Limited" : "Execute");
  if (!mode.starts_with("restore")) {
    Require(host->CanStartPreset(role), "Stored preset unavailable");
    host->StartPreset(role.Ref().id, true);
    co_await Ready(host);
  }
  auto chat = host->conversation.Get();
  auto sub = co_await chat->ObserveAsync([](auto) {});
  Require(sub.Succeeded(), "Cannot observe preset chat");
  co_await Until([chat] { return chat->Snapshot() != nullptr; });
  Require(host->UsingPreset() && host->next->model->id == role.model && host->Folder() && !host->Folder()->granted,
          "Lost role default or inherited folder grant");
  if (!mode.starts_with("restore")) {
    host->SetFolderRead(*host->Folder(), true);
    co_await Ready(host);
    Require(host->Folder()->granted, "Folder permission missing");
    co_await Send(host, mode, false);
  }
  if (mode == "budget") {
    co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
    auto view = chat->Snapshot();
    Require(view->runs.size() == 1 && view->runs.front().failure &&
            view->runs.front().failure->code == kit::ErrorCode::BudgetExceeded, "Tool budget not enforced");
    co_return;
  }
  co_await Until([chat, mode] {
    const auto snapshot = chat->Snapshot();
    if (!snapshot->summary.active_run) {
      for (auto& run : snapshot->runs) if (run.failure) throw std::runtime_error(run.failure->message);
      return mode == "review";
    }
    if (mode == "cancel" && snapshot->runs.size() == 2 && snapshot->runs.back().model_active) return true;
    for (auto& item : snapshot->interactions) if (item.state == kit::InteractionState::Pending) return true;
    return false;
  });
  auto view = chat->Snapshot();
  Require(view->runs.size() == 2 && view->runs.back().parent == view->runs.front().id &&
          view->runs.front().agent == role.Ref() && view->runs.back().agent.id == role.delegates.front(),
          "Incorrect run tree");
  if (mode == "review") {
    Require(view->runs.back().state == kit::RunState::Succeeded && view->tools.size() == 1 &&
            view->tools.front().tool.id.value == "read_file", "Child read failed");
    auto old = Find(host, "Review");
    auto newer = old;
    newer.instructions = "Revised instructions.";
    host->SavePreset(newer);
    co_await Ready(host);
    host->SavePreset(old);
    Require(host->error->has_value() && Find(host, "Review").version == 2 &&
            host->AgentLabel(old.Ref()) == "Review · v1", "Stale revision overwritten");
    co_return;
  }
  if (mode == "cancel") {
    auto result = co_await chat->CancelAsync(kit::NewCommandId(), view->runs.front().id);
    Require(result.Succeeded(), "Parent cancellation failed");
    co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
    auto done = chat->Snapshot();
    Require(done->runs.back().state == kit::RunState::Cancelled &&
            done->runs.back().end_reason == kit::RunEndReason::ParentCancelled, "Child survived parent cancellation");
    co_return;
  }
  Require(view->interactions.size() == 1 && view->interactions.front().run == view->runs.front().id,
          "Missing original parent approval");
  auto item = view->interactions.front();
  std::cout << "identity " << view->summary.id.value << ' ' << view->runs.front().id.value << ' '
            << view->runs.back().id.value << ' ' << item.id.value << ' ' << item.version << std::endl;
  if (mode == "published") {
    auto answer = co_await chat->SubmitAsync(kit::NewCommandId(), {item.id, item.version, kit::ApprovalDecision::Approve});
    Require(answer.Succeeded(), "Could not approve the delegated edit");
    co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
    auto done = chat->Snapshot();
    Require(done->artifacts.size() == 1, "Expected one published version");
    auto review = co_await host->ReadReview(done->artifacts.front());
    Require(review.Succeeded() && review->approval == item.id && review->record.run == view->runs.front().id &&
            review->record.call == std::get<kit::ToolApproval>(item.body).call && review->inserted == "violet",
            "Published version lost its original parent approval");
  }
  if (mode.starts_with("restore")) {
    const bool approve = mode == "restore-stale";
    if (approve) {
      host->SetFolderRead(*host->Folder(), true);
      co_await Ready(host);
    }
    auto answer = co_await chat->SubmitAsync(kit::NewCommandId(), {item.id, item.version, approve ? kit::ApprovalDecision::Approve : kit::ApprovalDecision::Deny});
    if (!answer.Succeeded()) throw std::runtime_error("Cannot resolve restored change: " + answer.Error().message);
    co_await Until([chat] { return !chat->Snapshot()->summary.active_run; });
    auto done = chat->Snapshot();
    Require(done->runs.size() == 2, "Repeated delegation");
    Require(done->tools.back().state == (approve ? kit::ToolCallState::Conflict : kit::ToolCallState::Denied),
            "Stale plan executed or denial lost");
  }
}
} // namespace

Task<void> TestExchange(Host host, std::string mode, std::string base, std::string token);

Task<void> TestPresets(std::string base, std::string token) {
  std::string mode = std::getenv("ARIAMIST_PRESET_SCENARIO");
  ariamist::HostOptions options;
  options.database = File(std::getenv("ARIAMIST_TEST_PROFILE"));
  options.available = [](ariamist::HostCapability c) {
    using enum ariamist::HostCapability;
    return c == Storage || c == Credentials || c == Workspace;
  };
  options.credentials.save = [token](std::string, std::string actual) -> Task<bool> { co_return token == actual; };
  options.credentials.read = [token](std::string) -> kit::Async<std::string> {
    co_return kit::AgentResult<std::string>::Success(token);
  };
  auto host = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options));
  host->Start();
  if (mode == "invalid") {
    co_await Until([host] { return !host->busy; });
    Require(host->phase.Get() == ariamist::Phase::Failed && host->error->value().provider_code == "invalid_preset",
            "Unknown delegate accepted");
    co_return;
  }
  co_await Ready(host);
  if (mode.starts_with("exchange-")) co_await TestExchange(host, mode, base, token);
  else if (mode == "ordinary") {
    host->NewChat();
    co_await Ready(host);
    host->SelectModel(Find(host, "Review").model, true);
    co_await Ready(host);
    auto chat = host->conversation.Get();
    auto sub = co_await chat->ObserveAsync([](auto) {});
    Require(sub.Succeeded() && !host->UsingPreset() && !host->Folder(), "Expected ordinary chat");
    co_await Send(host, "independent tasks", true);
    auto view = chat->Snapshot();
    Require(view->runs.size() == 3 && view->tools.empty(), "Expected two tool-free children");
    for (int i = 1; i <= 2; ++i) {
      const auto& child = view->runs[i];
      const std::string task = i == 1 ? "Analyze sample" : "Review sample";
      Require(child.parent == view->runs.front().id && child.model == host->next->model &&
              child.delegated_task == task && child.state == kit::RunState::Succeeded &&
              child.result && child.result->summary == task + " complete", "Incorrect subagent task or result");
    }
    host->SelectModel({"ariamist.echo"}, true);
    co_await Ready(host);
  } else if (mode == "save") co_await Save(host, base, token);
  else co_await Run(host, mode);
  bool closed = false;
  host->RequestClose([&] { closed = true; });
  co_await Until([&closed] { return closed; });
}
} // namespace test
