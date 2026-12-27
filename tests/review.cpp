#include "agent/runtime.h"

#include <huxerui/app.h>
#include <fstream>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;
void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);
Task<void> ReviewEdit(Host host, std::string prompt, std::string expected);
std::string ReadSample(std::string root);

namespace {
Task<void> CheckType(Host host, std::string prompt, std::string type) {
  auto chat = host->conversation.Get();
  co_await Send(host, prompt, false);
  std::optional<kit::InteractionSnapshot> pending;
  co_await Until([&] {
    auto snapshot = chat->Snapshot();
    if (snapshot) for (const auto& item : snapshot->interactions) {
      if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
        pending = item;
    }
    return pending.has_value();
  });
  auto answer = co_await chat->SubmitAsync(kit::NewCommandId(), {pending->id, pending->version, kit::ApprovalDecision::Approve});
  Require(answer.Succeeded(), "Could not approve " + prompt);
  co_await Until([&] { return chat->Snapshot() && !chat->Snapshot()->summary.active_run; });
  auto ref = chat->Snapshot()->artifacts.back();
  auto item = co_await host->ReadReview(ref);
  Require(item.Succeeded() && ref.version == 1 && item->record.metadata.type == type &&
          item->removed == "red" && item->inserted == "blue" && item->approval == pending->id, "Wrong " + prompt + " version");
}

Task<void> Change(Host host, kit::ArtifactRef ref, std::optional<std::string> replacement, std::string mode) {
  const auto chat = host->conversation.Get();
  const auto folder = host->Folder()->path;
  const auto before = co_await RunWorker(ReadSample, folder);
  const auto count = chat->Snapshot()->tools.size();
  auto result = co_await host->PrepareReview(ref, replacement);
  Require(result.Succeeded(), result.Succeeded() ? "" : "Plan rejected: " + result.Error().message);
  std::optional<kit::InteractionSnapshot> pending;
  co_await Until([&] {
    auto image = chat->Snapshot();
    if (!image) return false;
    for (auto& item : image->interactions)
      if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
        pending = item;
    if (!pending && !image->summary.active_run && image->tools.size() > count && image->tools.back().reason)
      Require(false, "Review failed: " + image->tools.back().reason->message);
    return pending.has_value();
  });
  const auto& approval = std::get<kit::ToolApproval>(pending->body);
  Require(approval.preview.summary.contains("docs/edit.txt") && approval.preview.targets.size() == 1 &&
          approval.preview.summary.contains("+ " + replacement.value_or("violet")), "Incorrect review preview");
  Require(co_await RunWorker(ReadSample, folder) == before, "Changed file before approval");
  if (mode == "conflict") {
    co_await RunWorker([](std::string root) { std::ofstream(root + "/docs/edit.txt") << "external"; }, folder);
  }
  kit::InteractionReply reply{pending->id, pending->version,
      mode == "deny" ? kit::ApprovalDecision::Deny : kit::ApprovalDecision::Approve};
  auto command = kit::NewCommandId();
  Require((co_await chat->SubmitAsync(command, reply)).Succeeded(), "Cannot answer review");
  Require((co_await chat->SubmitAsync(command, reply)).Succeeded(), "Cannot replay approval");
  co_await Until([&] { return chat->Snapshot() && !chat->Snapshot()->summary.active_run; });
  auto image = chat->Snapshot();
  const auto& tool = image->tools.back();
  using enum kit::ToolCallState;
  const auto expected = mode == "conflict" ? Conflict : mode == "deny" ? Denied : Succeeded;
  Require(tool.id == approval.call && tool.state == expected, "Unexpected review state: " +
          (tool.reason ? tool.reason->message : mode));
  const auto value = mode == "deny" ? before : mode == "conflict" ? "external" : "color: " + replacement.value_or("violet");
  Require(co_await RunWorker(ReadSample, folder) == value, "Wrong approved content");
}

Task<ariamist::EditReview> Check(Host host, kit::ArtifactRef ref, std::string before, std::string after) {
  auto item = co_await host->ReadReview(ref);
  Require(item.Succeeded(), item.Succeeded() ? "" : "Cannot read edit: " + item.Error().message);
  Require(item->removed == before && item->inserted == after && item->before != item->after &&
          item->record.metadata.ref == ref && item->record.call && !item->approval.value.empty() &&
          !item->plan.value.empty() && item->record.session == host->active.Get(), "Missing approval or content");
  auto chat = host->conversation.Get();
  auto preview = co_await chat->PreviewArtifactAsync(ref);
  Require(preview.Succeeded() && preview->artifact == ref && preview->summary.contains("v" + std::to_string(ref.version)) &&
          preview->type == "ariamist.document", "Missing version preview");
  kit::SourceSlice slice{ref, {{"after"}}};
  auto part = co_await chat->ReadSelectionAsync(slice);
  Require(part.Succeeded() && part.Value() == after, "Incorrect part selection");
  kit::SourceSlice range{ref, {}, kit::SourceTextRange{kit::PartId{"after"}, 1, 3}};
  auto excerpt = co_await chat->ReadSelectionAsync(range);
  Require(excerpt.Succeeded() && excerpt.Value() == after.substr(1, 2), "Incorrect partial selection");
  co_return std::move(item).Value();
}
}

Task<void> TestReview(Host host, std::string mode, std::string base, std::string token, std::string path) {
  if (mode == "review") {
    host->SaveModel({{}, {"openai", "workspace", "chat-completions", base}, ""}, token);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, false);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, true);
    co_await Ready(host);
    host->OpenFolder(path);
    co_await Ready(host);
  }
  auto chat = host->conversation.Get();
  auto observation = co_await chat->ObserveAsync([](auto) {});
  co_await Until([&] { return chat->Snapshot() && host->Folder(); });
  Require(!host->Folder()->granted && chat->Snapshot()->artifacts.empty(), "Unauthorized restored artifacts");
  host->SetFolderRead(*host->Folder(), true);
  co_await Ready(host);
  if (mode == "review") co_await ReviewEdit(host, "approve", "color: violet");
  co_await Until([&] { return chat->Snapshot() && !chat->Snapshot()->artifacts.empty(); });
  auto first = chat->Snapshot()->artifacts.front();
  auto one = co_await Check(host, first, "green", "violet");
  if (mode == "review") {
    Require(first.version == 1 && one.latest, "Missing initial version");
    co_await Change(host, first, "blue", "deny");
    Require(chat->Snapshot()->artifacts.size() == 1, "Denied plan published an edit");
    co_await Change(host, first, "blue", "rework");
  }
  kit::ArtifactRef second{first.id, 2};
  auto two = co_await Check(host, second, "violet", "blue");
  one = co_await Check(host, first, "green", "violet");
  Require(two.latest && !one.latest && two.record.run != one.record.run && two.before == one.after &&
          !two.reverts && two.record.call != one.record.call, "Versions do not share the correct resource");
  const auto trace = one.record.run.value + "/" + two.record.run.value + "/" + first.id.value;
  if (mode == "review") {
    co_await RunWorker([](std::string root, std::string value) {
      std::ofstream(root + "/../review-trace") << value;
    }, path, trace);
  } else {
    const auto saved = co_await RunWorker([](std::string root) {
      std::string value;
      std::ifstream(root + "/../review-trace") >> value;
      return value;
    }, path);
    Require(saved == trace, "Restart changed provenance");
    Require(!(co_await host->PrepareReview(first, {})).Succeeded(), "Accepted stale baseline");
    co_await Change(host, second, {}, "revert");
    kit::ArtifactRef third{first.id, 3};
    auto three = co_await Check(host, third, "blue", "violet");
    Require(three.latest && three.reverts == two.record.call, "Lost revert origin");
    co_await Change(host, third, "", "rework");
    kit::ArtifactRef fourth{first.id, 4};
    auto deletion = co_await host->ReadReview(fourth);
    Require(deletion.Succeeded() && deletion->inserted.empty(), "Deletion cannot be reviewed");
    co_await Change(host, fourth, {}, "revert");
    kit::ArtifactRef fifth{first.id, 5};
    auto restored = co_await Check(host, fifth, "", "violet");
    Require(restored.reverts == deletion->record.call, "Missing deletion rollback");
    co_await Change(host, fifth, "orange", "conflict");
    Require(chat->Snapshot()->artifacts.size() == 5, "Conflict published a version");
    co_await Check(host, first, "green", "violet");
    co_await CheckType(host, "code", "ariamist.diff");
    co_await CheckType(host, "report", "ariamist.report");
    host->SetFolderRead(*host->Folder(), false);
    co_await Ready(host);
    kit::SourceSlice slice{first, {{"before"}}};
    Require(!(co_await chat->ReadSelectionAsync(slice)).Succeeded() && !(co_await host->ReadReview(second)).Succeeded() &&
            !(co_await chat->PreviewArtifactAsync(first)).Succeeded() && !(co_await host->PrepareReview(fifth, {})).Succeeded(),
            "Revoked link remained readable");
  }
  observation.Value().Reset();
}
} // namespace test
