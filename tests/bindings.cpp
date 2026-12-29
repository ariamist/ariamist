#include "config/discovery.h"
#include "agent/runtime.h"

#include <huxerui/app.h>

#include <cstdlib>
#include <stdexcept>

namespace test {
namespace kit = huxerui::agentkit;
using namespace huxerui;
using Host = std::shared_ptr<ariamist::AgentAppState>;

void Require(bool value, const std::string& reason) {
  if (!value) throw std::runtime_error(reason);
}

Task<void> Until(std::function<bool()> condition) {
  for (int i = 0; i < 700; ++i) {
    if (condition()) co_return;
    co_await Delay(std::chrono::milliseconds(10));
  }
  throw std::runtime_error("AgentKit did not settle");
}

Task<void> Ready(Host host) {
  co_await Until([host] { return !host->busy; });
  Require(host->phase.Get() == ariamist::Phase::Ready && !host->error->has_value(), "Host error: " + host->error->value_or(kit::AgentError{}).message);
}

Task<void> Send(Host host, std::string prompt, bool wait = true) {
  auto chat = host->conversation.Get();
  auto selected = host->next.Get();
  kit::SendInput message{.text = std::move(prompt)};
  auto result = co_await chat->SendAsync(kit::NewCommandId(), std::move(message), selected);
  if (!result.Succeeded()) throw std::runtime_error(result.Error().message);
  const auto id = std::get<kit::RunAccepted>(result.Value().outcome).run;
  if (!wait) co_return;
  co_await Until([chat, id] {
    auto snapshot = chat->Snapshot();
    if (!snapshot) return false;
    for (const auto& run : snapshot->runs) {
      if (run.id != id) continue;
      if (run.state == kit::RunState::Failed) throw std::runtime_error("Model request failed");
      return run.state == kit::RunState::Succeeded;
    }
    return false;
  });
}

Task<void> TestBindings(std::string mode, const std::string& base, const std::string& token) {
  ariamist::HostOptions options;
  options.database = File(std::getenv("ARIAMIST_TEST_PROFILE"));
  options.available = [](ariamist::HostCapability c) {
    return c == ariamist::HostCapability::Storage || c == ariamist::HostCapability::Credentials;
  };
  options.credentials.save = [token](std::string, std::string value) -> Task<bool> { co_return value == token; };
  int erased = 0;
  options.credentials.erase = [&erased](std::string) -> Task<bool> { ++erased; co_return true; };
  options.credentials.read = [token, mode](std::string) -> kit::Async<std::string> {
    if (mode == "locked") co_return kit::AgentResult<std::string>::Failure({kit::ErrorCode::PermissionDenied, "Vault locked"});
    co_return kit::AgentResult<std::string>::Success(mode == "auth" ? token.substr(1) : token);
  };
  auto host = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(options));
  host->Start();
  co_await Until([host] { return !host->busy; });
  Require(host->phase.Get() == ariamist::Phase::Ready, "Startup failed: " + host->error->value_or(kit::AgentError{}).message);
  auto chat = host->conversation.Get();
  auto sub = co_await chat->ObserveAsync([](auto) {});
  Require(sub.Succeeded(), "Cannot observe saved chat");
  co_await Until([chat] { return chat->Snapshot() != nullptr; });
  if (mode == "publish") {
    std::map<std::string, ariamist::ModelVersion> versions;
    for (std::string name : {"A", "B", "C"}) {
      ariamist::ModelVersion config{{}, {"openai", name, "chat-completions", base + "/workspace"}, ""};
      config.reasoning_effort = name == "B" ? "high" : "";
      host->SaveModel(config, token);
      co_await Ready(host);
      for (const auto& model : host->Models())
        if (model.endpoint.model == name) versions[name] = model;
    }
    auto first = host->active.Get();
    host->SelectModel(versions.at("B").ref.id);
    co_await Ready(host);
    co_await Send(host, "first");
    const auto messages = chat->Snapshot()->messages.size();
    Require((co_await host->PredictDraft("fir", {})) == "st", "local completion missed recent input");
    host->SetPreference("draft_prediction", "model");
    co_await Ready(host);
    std::stop_source cancelled;
    cancelled.request_stop();
    Require((co_await host->PredictDraft("cancelled", cancelled.get_token())).empty(), "cancelled prediction");
    Require((co_await host->PredictDraft("unfinished draft", {})) == "OK", "model completion failed");
    Require(chat->Snapshot()->messages.size() == messages, "prediction entered conversation history");
    host->SetPreference("draft_prediction", "off");
    co_await Ready(host);
    Require((co_await host->PredictDraft("fir", {})).empty(), "disabled prediction was active");
    co_await Send(host, "second");
    host->NewChat();
    co_await Ready(host);
    Require(host->next->model == versions.at("B").ref, "New chat lost last explicit selection");
    host->SelectModel(versions.at("A").ref.id);
    co_await Ready(host);
    auto another = host->conversation.Get();
    auto other_sub = co_await another->ObserveAsync([](auto) {});
    Require(other_sub.Succeeded(), "Cannot observe second chat");
    co_await Send(host, "third");
    host->Open(first);
    co_await Ready(host);
    Require(host->next->model == versions.at("B").ref, "Lost session selection");
    const auto boundary = chat->Snapshot()->messages.back();
    host->ForkFrom(boundary.ref, boundary.sequence);
    co_await Ready(host);
    Require(host->active.Get() != first && host->next->model == versions.at("B").ref &&
            host->SelectedModel()->reasoning_effort == "high", "Fork did not inherit the source selection");
    host->NewChat();
    co_await Ready(host);
    Require(host->next->model == versions.at("A").ref, "Fork overwrote global choice");
    host->Open(first);
    co_await Ready(host);
    chat = host->conversation.Get();
    auto active = co_await chat->ObserveAsync([](auto) {});
    Require(active.Succeeded(), "Cannot observe active session");
    Require(co_await host->CanRestartAsync(), "Idle chats prevent update");
    co_await Send(host, "hold", false);
    co_await Delay(std::chrono::milliseconds(200));
    kit::SendInput message{.text = "queued"};
    auto queued = co_await chat->QueueAsync(kit::NewCommandId(), std::move(message), host->next.Get());
    Require(queued.Succeeded(), "Queue rejected");
    Require(!(co_await host->CanRestartAsync()), "Update may interrupt queued work");
    auto next = versions.at("B");
    next.endpoint.model = "B2";
    next.reasoning_effort = "low";
    host->SaveModel(next, token);
    co_await Ready(host);
    Require(host->next->model->version == 2, "New version not selected");
    auto view = chat->Snapshot();
    Require(view && view->summary.active_run && view->queue.size() == 1 && view->queue.front().user_start &&
            view->queue.front().user_start->model == versions.at("B").ref, "Pending input rebound");
    auto id = next.ref.id;
    host->SetModelEnabled(id, false);
    co_await Ready(host);
    Require(host->MissingSelection(), "Disabled session model remains selectable");
    host->DeleteModel(id);
    co_await Until([host] { return !host->busy; });
    Require(host->error->has_value() && host->error->value().code == kit::ErrorCode::Busy && erased == 0, "Deleted model with unfinished work");
    host->SetModelEnabled(id, true);
    co_await Ready(host);
    // Only the isolated test process terminates abruptly. The Python driver reopens its committed profile.
    std::_Exit(0);
  }
  co_await Until([chat] {
    auto view = chat->Snapshot();
    return view && !view->summary.active_run && !view->summary.queued_inputs;
  });
  auto view = chat->Snapshot();
  if (mode == "restart" || mode == "missing") Require(host->next->model->version == 2, "Lost model preference on restart");
  if (mode == "provider") {
    ariamist::ProviderInfo info{.name = "Local", .models_url = "/models"};
    std::vector<ariamist::ModelVersion> batch;
    for (std::string id : {"one", "two"})
      batch.push_back({{}, {"openai", id, "chat-completions", base}, {}});
    host->SaveProvider({info, batch}, token);
    co_await Ready(host);
    auto members = [host] {
      auto all = host->Models(true);
      std::erase_if(all, [](const auto& m) { return !m.ref.id.value.starts_with("user-"); });
      return all;
    };
    batch = members();
    Require(batch.size() == 2 && batch[0].credential_ref == batch[1].credential_ref, "Provider split");
    const auto key = batch.front().credential_ref;
    const auto account = ariamist::ProviderInfo::Decode(host->Preference("provider/" + key));
    Require(!account.id.empty() && account.name == info.name && host->Providers().size() == 1 &&
            host->Providers().front().models.size() == 2, "Missing provider metadata");
    auto saved = co_await host->ProviderKeyAsync(key, base);
    Require(saved.Succeeded() && saved.Value() == token, "Cannot read shared key");
    saved = co_await host->ProviderKeyAsync(key, base + "/changed");
    Require(!saved.Succeeded(), "Key reused for another connection");
    batch.pop_back();
    batch.push_back({{}, {"openai", "three", "chat-completions", base}, key});
    host->SaveProvider({info, batch}, {});
    co_await Ready(host);
    batch = members();
    Require(erased == 0 && batch.size() == 2 && batch.back().credential_ref == key, "Bad provider edit");
    for (auto& model : batch) {
      model.ref = {};
      model.endpoint.model += "-replacement";
    }
    host->SaveProvider({info, batch}, {});
    co_await Ready(host);
    batch = members();
    Require(erased == 0 && batch.size() == 2 && batch.back().credential_ref == key, "Lost key replacing all IDs");
    auto tree = host->Projects();
    const auto project = tree.Add({}, "First project", false);
    const auto other = tree.Add({}, "Second project", false);
    host->SaveProjects(std::move(tree));
    co_await Ready(host);
    const auto a = batch.front().ref.id;
    const auto b = batch.back().ref.id;
    host->SelectModel(b);
    co_await Ready(host);
    host->NewProjectChat(project);
    co_await Ready(host);
    Require(host->next->model->id == b, "New project did not inherit global choice");
    host->SelectModel(a, "high");
    co_await Ready(host);
    const auto high_chat = host->active.Get();
    const auto high_ref = host->next->model;
    host->NewProjectChat(project);
    co_await Ready(host);
    Require(host->next->model == high_ref, "Project did not preserve reasoning effort");
    host->SetReasoningEffort(*host->SelectedModel(), "low");
    co_await Ready(host);
    const auto low_ref = host->next->model;
    Require(high_ref != low_ref && host->SelectedModel()->reasoning_effort == "low", "No separate effort binding");
    host->NewProjectChat(other);
    co_await Ready(host);
    Require(host->next->model == low_ref, "Global effort did not reach new project");
    host->SelectModel(b);
    co_await Ready(host);
    host->Open(high_chat);
    co_await Ready(host);
    Require(host->next->model == high_ref && host->SelectedModel()->reasoning_effort == "high",
            "Another conversation changed an old chat's effort");
    host->NewChat();
    co_await Ready(host);
    Require(host->next->model->id == b, "Reading history overwrote global choice");
    host->NewProjectChat(project);
    co_await Ready(host);
    Require(host->next->model == low_ref, "Reading history or switching projects overwrote project choice");
    host->SetModelEnabled(a, false);
    co_await Ready(host);
    Require(host->MissingSelection(), "Disabled selection was silently rerouted");
    host->NewProjectChat(project);
    co_await Ready(host);
    Require(host->next->model->id == b, "Disabled project choice blocked global fallback");
    host->SetModelEnabled(a, true);
    co_await Ready(host);
    host->Open(high_chat);
    co_await Ready(host);
    batch = members();
    host->SaveProvider({info, batch}, token);
    co_await Ready(host);
    batch = members();
    const auto rotated = batch.front().credential_ref;
    Require(host->SelectedModel()->reasoning_effort == "high" && host->SelectedModel()->credential_ref == rotated,
            "Key rotation lost chat effort or reused an old credential");
    Require(rotated != key && batch.back().credential_ref == rotated &&
            ariamist::ProviderInfo::Decode(host->Preference("provider/" + rotated)).id == account.id,
            "Rotation changed provider identity");
    host->DeleteProvider(account.id);
    co_await Ready(host);
    Require(erased == 2 && members().empty() && host->MissingSelection(), "Deleted provider was silently replaced");
    host->NewChat();
    co_await Ready(host);
    Require(host->next->model->id.value == "ariamist.echo", "New chat inherited a deleted provider");
    host->Open(high_chat);
    co_await Ready(host);
    Require(host->MissingSelection() && host->next->model->id == a, "Reopening history silently picked another provider");
  } else if (mode == "auth") {
    auto normal = host->next->model;
    for (const auto& model : host->Models()) if (model.endpoint.model == "C") host->SelectModel(model.ref.id);
    co_await Ready(host);
    auto ref = *host->next->model;
    Require(ref != normal, "Missing selection for failed turn");
    co_await Send(host, "unauthorized", false);
    co_await Until([host] { return host->RejectedKey().has_value(); });
    auto failed = chat->Snapshot()->runs.back().id;
    auto history_size = chat->Snapshot()->messages.size();
    host->SelectModel(normal->id);
    co_await Ready(host);
    Require(host->next->model == normal && !host->UseTemporaryKey(*normal, token), "Wrong target for key replacement");
    Require(host->UseTemporaryKey(ref, token), "Cannot replace rejected key");
    auto retried = co_await chat->RetryAsync(kit::NewCommandId(), failed);
    Require(retried.Succeeded(), "Retry not accepted");
    co_await Until([chat, failed] {
      auto current = chat->Snapshot();
      return current->runs.back().retry_of == failed && current->runs.back().state == kit::RunState::Succeeded;
    });
    Require(chat->Snapshot()->runs.back().model == ref && host->next->model == normal, "Retry changed model");
    Require(chat->Snapshot()->messages.size() == history_size + 1, "Retry duplicated user message");
  } else if (mode == "locked") {
    Require(!view->runs.empty() && !host->MissingKey(), "History unavailable before keyring access");
    auto ref = *host->next->model;
    co_await Send(host, "locked", false);
    co_await Until([chat, host] {
      auto snapshot = chat->Snapshot();
      return host->MissingKey() && snapshot && !snapshot->runs.empty() &&
             snapshot->runs.back().state == kit::RunState::Failed;
    });
    Require(host->UseTemporaryKey(ref, token) && !host->MissingKey(), "Cannot recover unavailable credential");
    co_await Send(host, "recovered");
    Require(host->next->model == ref, "Key recovery rebound the model");
  } else if (mode == "missing") {
    Require(!view->queue.empty() && view->queue.back().state == kit::QueueItemState::Rejected &&
            view->queue.back().reason, "Missing version not reported to the user");
  } else {
    Require(!view->queue.empty() && view->queue.back().state == kit::QueueItemState::Started &&
            view->queue.back().user_start->model.version == 1, "Queued item did not retain v1");
    co_await Send(host, "fresh");
    auto id = host->next->model->id;
    for (const auto& model : host->Models()) if (model.endpoint.model == "A") host->SelectModel(model.ref.id);
    co_await Ready(host);
    host->SetModelEnabled(id, false);
    co_await Ready(host);
    host->SelectModel(id);
    Require(!host->busy && host->next->model->id != id, "Disabled model selected");
    host->DeleteModel(id);
    co_await Ready(host);
    Require(erased == 2 && host->Models(true).size() == 3, "Incomplete model removal");
  }
  sub.Value().Reset();
  bool finished = false;
  host->RequestClose([&finished] { finished = true; });
  co_await Until([&finished] { return finished; });
}
} // namespace test
