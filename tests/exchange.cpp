#include "agent/runtime.h"
#include <huxerui/app.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
using Host = std::shared_ptr<ariamist::AgentAppState>;
using ariamist::Preset;

void Require(bool value, const std::string& reason);
Task<void> Until(std::function<bool()> condition);
Task<void> Ready(Host host);
Task<void> Send(Host host, std::string prompt, bool wait);

namespace {
Preset Role(Host host, std::string name) {
  for (const auto& p : host->Presets()) if (p.name == name) return p;
  throw std::runtime_error("Missing collaboration role");
}

kit::SessionId Session(Host host, const Preset& p) {
  for (auto& row : host->sessions.Get()) if (row.agent == p.Ref()) return row.id;
  throw std::runtime_error("Missing collaboration session");
}

Task<void> Switch(Host host, kit::SessionId id) {
  host->Open(id);
  co_await Ready(host);
  Require(host->active.Get() == id, "Wrong session");
}

Task<kit::CollaborationMessageId> Pending(Host host) {
  auto chat = host->conversation.Get();
  kit::CollaborationMessageId id;
  co_await Until([&] {
    auto view = chat->Snapshot();
    if (!view || view->runs.empty()) return false;
    auto& run = view->runs.back();
    if (run.failure) throw std::runtime_error("Sending failed: " + run.failure->message);
    if (run.state == kit::RunState::Succeeded) throw std::runtime_error("Sender settled before receiver response");
    for (auto& wait : run.waits) {
      if (wait.kind == kit::WaitKind::Reply) id = std::get<kit::CollaborationMessageId>(wait.subject);
    }
    return !id.value.empty();
  });
  std::cout << "request " << id.value << ' ' << chat->Snapshot()->runs.back().id.value << std::endl;
  co_return id;
}

Task<void> Setup(Host host, const std::string& base, std::string token) {
  host->SaveModel({{}, {"openai", "reviewer", "chat-completions", base}, ""}, token);
  co_await Ready(host);
  kit::ModelId reviewer;
  for (const auto& model : host->Models()) if (model.endpoint.model == "reviewer") reviewer = model.ref.id;
  host->SavePreset({.name = "B", .instructions = "Respond to the selected paragraph.", .model = reviewer, .exchange = true});
  co_await Ready(host);
  host->SavePreset({.name = "A", .instructions = "Send for review.", .model = {"ariamist.echo"},
                    .exchange = true, .targets = {Role(host, "B").Ref().id}});
  co_await Ready(host);
}
} // namespace

Task<void> TestExchange(Host host, std::string mode, std::string base, std::string token) {
  if (mode == "exchange-setup") {
    co_await Setup(host, base, token);
    co_return;
  }
  const auto sender = Role(host, "A");
  const auto reviewer = Role(host, "B");
  if (mode == "exchange-send") {
    host->StartPreset(reviewer.Ref().id, false);
    co_await Ready(host);
    host->StartPreset(sender.Ref().id, false);
    co_await Ready(host);
    auto chat = host->conversation.Get();
    auto observed = co_await chat->ObserveAsync([](auto) {});
    Require(observed.Succeeded(), "Cannot observe sender");
    co_await Send(host, "sender private history", true);
    host->Share(host->active.Get(), "do not send", std::chrono::minutes(1));
    Require(host->error->has_value(), "Self delivery accepted");
    co_await Until([&] { return host->Recipients().size() == 1; });
    host->Share(Session(host, reviewer), "selected paragraph", std::chrono::minutes(2));
    co_await Ready(host);
    co_await Pending(host);
    co_return;
  }
  co_await Until([&] { return host->sessions->size() == 3; });
  const auto a = Session(host, sender), b = Session(host, reviewer);
  co_await Switch(host, a);
  auto source = host->conversation.Get();
  auto observed = co_await source->ObserveAsync([](auto) {});
  Require(observed.Succeeded(), "Missing sender observation");
  if (mode != "exchange-accept" && mode != "exchange-reply") {
    const bool timeout = mode == "exchange-timeout" || mode == "exchange-late";
    host->Share(b, timeout ? "expire" : "reject", timeout ? kit::Duration{1200} : kit::Duration{60000});
    co_await Ready(host);
  }
  auto id = co_await Pending(host);
  auto source_run = source->Snapshot()->runs.back().id;
  if (mode == "exchange-withdraw") {
    host->WithdrawRequest(id);
    co_await Ready(host);
  }
  co_await Switch(host, b);
  auto target = host->conversation.Get();
  auto observer = co_await target->ObserveAsync([](auto) {});
  Require(observer.Succeeded() && host->Recipients().empty(), "Unexpected reverse route");
  auto record = co_await host->ReadRequest(id);
  Require(record.Succeeded() && record->summary.from.session == a && record->summary.from.run == source_run &&
          record->summary.to == b && record->request.has_value(), "Missing original work");
  auto work = std::get<kit::WorkRequest>(record->request->body);
  Require(work.scope == kit::WorkScope{} && !work.request_start && work.reply && work.reply->reply_by,
          "Missing scope or deadline");
  if (mode == "exchange-late") {
    host->DecideRequest(id, true);
    co_await Ready(host);
    co_await Until([target] { return target->Snapshot()->summary.pending_interactions == 1; });
    auto form = target->Snapshot()->interactions.back();
    co_await Until([source] { return !source->Snapshot()->summary.active_run; });
    auto expiry = co_await host->ReadRequest(id);
    Require(expiry.Succeeded() && expiry->outcome && expiry->outcome->end == kit::ReplyEnd::Expired, "Missing expiry");
    kit::InteractionReply reply{form.id, form.version, kit::JsonValue{std::string("late reply")}};
    auto late = co_await target->SubmitAsync(kit::NewCommandId(), reply);
    Require(!late.Succeeded(), "Expired reply accepted");
    Require(source->Snapshot()->runs.back().result && source->Snapshot()->runs.back().result->summary.empty(),
            "Late response reached the source");
    co_return;
  }
  if (mode == "exchange-accept") {
    Require(work.input.text == "selected paragraph" && target->Snapshot()->runs.empty(), "Incorrect preview");
    host->DecideRequest(id, true);
    co_await Ready(host);
    co_await Until([&] {
      auto view = target->Snapshot();
      if (!view->runs.empty() && view->runs.back().failure) throw std::runtime_error(view->runs.back().failure->message);
      return view->summary.pending_interactions == 1;
    });
    Require(target->Snapshot()->runs.size() == 1 && target->Snapshot()->runs.front().work_request == id,
            "Incorrect target run");
    co_return;
  }
  if (mode == "exchange-reply") {
    auto view = target->Snapshot();
    Require(view->runs.size() == 1 && view->interactions.size() == 1, "Lost pending confirmation");
    auto& form = view->interactions.front();
    Require(std::get<std::string>(std::get<kit::FormRequest>(form.body).presentation.value) == "model answer",
            "Incorrect reply preview");
    kit::InteractionReply reply{form.id, form.version, kit::JsonValue{std::string("edited reply")}};
    auto command = kit::NewCommandId();
    auto sent = co_await target->SubmitAsync(command, reply);
    Require(sent.Succeeded() && (co_await target->SubmitAsync(command, reply)).Succeeded(), "Reply failed");
  } else if (mode == "exchange-reject" || mode == "exchange-after-late") {
    host->DecideRequest(id, false);
    co_await Ready(host);
  } else if (mode == "exchange-revoke") {
    host->SetModelEnabled(reviewer.model, false);
    co_await Ready(host);
    host->DecideRequest(id, true);
    Require(host->error->has_value() && !host->busy, "Revoked request started");
    host->DecideRequest(id, false);
    co_await Ready(host);
    host->SetModelEnabled(reviewer.model, true);
    co_await Ready(host);
  }
  co_await Until([source] { return !source->Snapshot()->summary.active_run; });
  auto resolved = co_await host->ReadRequest(id);
  Require(resolved.Succeeded() && resolved->outcome && resolved->outcome->request == id, "Lost reply outcome");
  auto view = source->Snapshot();
  auto& original = view->runs.back();
  Require(original.id == source_run && original.result && original.result->structured, "Wait did not finish on sender");
  if (mode == "exchange-reply") {
    Require(original.result->summary == "edited reply" && resolved->outcome->end == kit::ReplyEnd::Received,
            "Reply mismatch");
    Require(std::ranges::count_if(view->messages, [&](auto& m) { return m.run == source_run &&
              m.author == kit::MessageAuthor::Agent; }) == 1, "Duplicate or missing reply");
  } else {
    auto expected = mode == "exchange-withdraw" ? kit::ReplyEnd::Withdrawn :
                    mode == "exchange-timeout" ? kit::ReplyEnd::Expired : kit::ReplyEnd::Rejected;
    Require(resolved->outcome->end == expected,
            "Unexpected rejection");
    Require(target->Snapshot()->runs.size() == (mode == "exchange-after-late" ? 2 : 1), "Unapproved work started");
    host->DecideRequest(id, true);
    co_await Until([&] { return !host->busy; });
    Require(host->error->has_value(), "Late acceptance succeeded");
  }
}
} // namespace test
