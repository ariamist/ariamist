#include "agent/runtime.h"
#include "storage/attachments.h"
#include "ui/workspace.h"

#include <cstdlib>
#include <stdexcept>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;
void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);

Task<void> TestImages(std::string base, std::string token) {
  ariamist::HostOptions options;
  options.database = File(std::getenv("ARIAMIST_TEST_PROFILE"));
  options.available = [](auto capability) {
    using enum ariamist::HostCapability;
    return capability == Storage || capability == Credentials;
  };
  options.credentials.save = [token](std::string, std::string key) -> Task<bool> { co_return key == token; };
  options.credentials.read = [token](std::string) -> kit::Async<std::string> {
    co_return kit::AgentResult<std::string>::Success(token);
  };
  auto host = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options));
  host->Start();
  co_await Ready(host);
  auto chat = host->conversation.Get();
  auto watch = co_await chat->ObserveAsync([](auto) {});
  Require(watch.Succeeded(), "Image chat not observable");
  if (std::getenv("ARIAMIST_IMAGE_CREATE")) {
    Require(!host->CanUseImages(), "Echo accepted image input");
    host->SaveModel({{}, {"openai", "vision-test", "chat-completions", base}, "", true}, token);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, false);
    co_await Ready(host);
    host->SelectModel(host->Models().back().ref.id, true);
    co_await Ready(host);
    Require(host->CanUseImages(), "No image input for opted-in model");
    State<kit::AgentChatDraftSources> draft{kit::AgentChatDraftSources{}};
    auto importer = ariamist::ImageImporter(host, draft);
    auto invalid = co_await importer.import_image({});
    Require(!invalid.Succeeded(), "Accepted a missing image");
    auto file = File(std::getenv("ARIAMIST_TEST_IMAGE"));
    auto data = co_await file.ReadBytesAsync();
    Require(data.Succeeded(), "Missing test image");
    auto image = ImageAsset::FromEncoded(std::move(data).Value());
    auto imported = co_await importer.import_image(image);
    Require(imported.Succeeded() && imported.Value()->preview && imported.Value()->preview->HasValue(),
            "No draft thumbnail");
    auto entry = std::move(imported).Value();
    draft.Update([&](auto& value) { value.attachments.push_back(entry); });
    draft.Update([&](auto& value) { value.attachments.resize(4, entry); });
    auto limit = co_await importer.import_image(image);
    Require(!limit.Succeeded() && limit.Error().code == kit::ErrorCode::BudgetExceeded, "Image limit ignored");
    draft.Update([](auto& value) { value.attachments.resize(1); });
    host->SelectModel({"ariamist.echo"}, true);
    co_await Ready(host);
    Require(!host->CanUseImages() && draft->attachments.front() == entry, "Model switch discarded draft");
    auto refused = co_await importer.import_image(image);
    Require(!refused.Succeeded(), "Stale importer accepted image for Echo");
    auto callbacks = host->Images()->Callbacks();
    kit::ActionParty user{.kind = kit::ActionParty::Kind::User, .principal = {"local-user"}};
    kit::SessionId another{"unrelated"};
    auto denied = co_await callbacks.resolve_staged_attachment(user, another, entry->id);
    Require(!denied.Succeeded(), "Staged attachment escaped its chat");
    auto side = host->Images()->Stage(another, "side.png", image, true);
    Require(side.Succeeded(), "Cannot stage side chat attachment");
    auto temporary = co_await callbacks.resolve_staged_attachment(user, another, side.Value()->id);
    Require(temporary.Succeeded(), "Cannot resolve side chat attachment");
    kit::ArtifactResolveRequest preview{user, {side.Value()->id, 1}, temporary.Value().storage_handle};
    preview.actor.session = another;
    auto shown = co_await callbacks.preview(preview);
    Require(shown.Succeeded() && host->Images()->Preview(another, preview.artifact), "Missing image preview");
    auto second = host->Images()->Stage(another, "other.png", image, true);
    Require(second.Succeeded(), "Cannot stage second preview");
    auto saved = co_await callbacks.resolve_staged_attachment(user, another, second.Value()->id);
    Require(saved.Succeeded(), "Cannot save second preview");
    kit::ArtifactResolveRequest next{preview.actor, {second.Value()->id, 1}, saved.Value().storage_handle};
    auto other = co_await callbacks.preview(next);
    Require(other.Succeeded() && host->Images()->Preview(another, next.artifact) &&
            host->Images()->Preview(another, preview.artifact) &&
            !host->Images()->Preview(host->active.Get(), next.artifact), "Preview collision or cross-chat preview");
    preview.actor.session = host->active.Get();
    auto leaked = co_await callbacks.open(preview);
    Require(!leaked.Succeeded(), "Side chat image opened in parent chat");
    host->SelectModel({host->Preference("default_model")}, true);
    co_await Ready(host);
    auto removed = entry->id;
    draft = kit::AgentChatDraftSources{};
    entry.reset();
    auto expired = co_await callbacks.resolve_staged_attachment(user, host->active.Get(), removed);
    Require(!expired.Succeeded(), "Removed draft retained a payload");
    co_await Send(host, "removed", true);
    auto chosen = co_await importer.import_image(image);
    Require(chosen.Succeeded(), "Cannot stage test image");
    kit::SendInput message{.text = "inspect", .staged_attachments = {chosen.Value()->id}};
    auto sent = co_await chat->SendAsync(kit::NewCommandId(), std::move(message), host->next.Get());
    if (!sent.Succeeded()) throw std::runtime_error(sent.Error().message);
    auto run = std::get<kit::RunAccepted>(sent.Value().outcome).run;
    co_await Until([chat, run] {
      auto snapshot = chat->Snapshot();
      if (!snapshot || snapshot->runs.empty() || snapshot->runs.back().id != run) return false;
      auto& latest = snapshot->runs.back();
      if (latest.failure) throw std::runtime_error(latest.failure->message);
      return latest.state == kit::RunState::Succeeded;
    });
  } else {
    Require(host->CanUseImages(), "Image capability missing after restart");
    co_await Until([chat] { return chat->Snapshot() && !chat->Snapshot()->messages.empty(); });
    std::optional<kit::ArtifactRef> prior;
    const auto history = chat->Snapshot();
    for (const auto& message : history->messages)
      for (const auto& block : message.blocks)
        if (auto* image = std::get_if<kit::ArtifactBlock>(&block.body)) prior = image->artifact;
    Require(prior && !prior->id.value.empty() && prior->version == 1, "Attachment missing from restored history");
    auto authorized = co_await chat->PreviewArtifactAsync(*prior);
    Require(authorized.Succeeded() && host->Images()->Preview(host->active.Get(), *prior),
            "Cannot render image after reopening chat");
    co_await Send(host, "follow-up", true);
    // Historical images are sent again only with an explicit attachment reference.
    kit::SendInput request{.text = "reattach", .attachments = {*prior}};
    auto sent = co_await chat->SendAsync(kit::NewCommandId(), std::move(request), host->next.Get());
    if (!sent.Succeeded()) throw std::runtime_error(sent.Error().message);
    auto id = std::get<kit::RunAccepted>(sent.Value().outcome).run;
    co_await Until([chat, id] {
      auto view = chat->Snapshot();
      if (!view || view->runs.empty() || view->runs.back().id != id) return false;
      if (view->runs.back().failure) throw std::runtime_error(view->runs.back().failure->message);
      return view->runs.back().state == kit::RunState::Succeeded;
    });
    host->Update(chat->Snapshot()->summary, kit::DeleteSession{});
    co_await Ready(host);
  }
  watch.Value().Reset();
  bool closed = false;
  host->RequestClose([&closed] { closed = true; });
  co_await Until([&closed] { return closed; });
}
} // namespace test
