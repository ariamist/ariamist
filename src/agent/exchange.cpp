#include "agent/exchange.h"

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using Json = kit::JsonValue;
using Completion = kit::AgentResult<kit::RunCompletion>;
using Done = kit::AgentResult<void>;
const kit::AgentError stale{kit::ErrorCode::Conflict, "Review the current collaboration request."};

kit::TimePoint Now() {
  return std::chrono::time_point_cast<kit::Duration>(std::chrono::system_clock::now());
}

kit::Async<kit::RunCompletion> Await(kit::RunContext context, kit::CollaborationMessageId id) {
  auto result = co_await context.Collaboration().WaitForReplyAsync(id);
  if (!result.Succeeded()) co_return Completion::Failure(result.Error());
  if (result->request != id) co_return Completion::Failure(stale);
  using enum kit::ReplyEnd;
  const auto end = result->end;
  const bool replied = end == Received && result->reply && result->reply->status == kit::ReplyStatus::Succeeded;
  auto state = replied ? "received" : end == Rejected || end == Received ? "declined" :
               end == Expired || end == WaitTimedOut ? "expired" : end == Withdrawn ? "withdrawn" : "failed";
  Json detail{Json::Object{{"request", Json{id.value}}, {"status", Json{std::string(state)}}}};
  co_return Completion::Success({.summary = replied ? result->reply->summary : "", .structured = std::move(detail)});
}

kit::Async<kit::RunCompletion> Confirm(kit::RunContext context, kit::CollaborationMessageId request,
                                      kit::InteractionId form) {
  auto outcome = co_await context.WaitForInputAsync(form);
  if (!outcome.Succeeded()) co_return Completion::Failure(outcome.Error());
  const auto* text = outcome->value ? std::get_if<std::string>(&outcome->value->value) : nullptr;
  bool share = outcome->state == kit::InteractionState::Submitted && text && !text->empty() && text->size() <= 16384;
  kit::SessionReply reply{.status = share ? kit::ReplyStatus::Succeeded : kit::ReplyStatus::Refused,
                          .summary = share ? *text : ""};
  auto sent = co_await context.Collaboration().ReplyAsync({"answer-" + request.value}, request, std::move(reply));
  if (!sent.Succeeded()) co_return Completion::Failure(sent.Error());
  co_return Completion::Success({});
}

bool TextOnly(const kit::WorkRequest& work) {
  auto& input = work.input;
  return !work.request_start && !work.task && work.reply && work.reply->reply_by &&
         work.scope == kit::WorkScope{} && !input.text.empty() && input.text.size() <= 16384 &&
         input == kit::SendInput{.text = input.text};
}

kit::Async<kit::RunCompletion> Review(kit::RunContext context, kit::CollaborationMessageId request, std::string answer) {
  auto record = co_await context.Collaboration().ReadMessageAsync(request);
  if (!record.Succeeded() || !record->request) co_return Completion::Failure(stale);
  auto work = std::get_if<kit::WorkRequest>(&record->request->body);
  if (!work || !TextOnly(*work) || *work->reply->reply_by <= Now()) co_return Completion::Failure(stale);
  kit::FormRequest form{.title = "Ariamist", .schema = {Json{Json::Object{{"type", Json{std::string("string")}}}}},
                        .presentation = Json{std::move(answer)}, .expires_at = work->reply->reply_by};
  auto opened = co_await context.RequestInputAsync({"review-" + context.Id().value}, std::move(form));
  if (!opened.Succeeded()) co_return Completion::Failure(opened.Error());
  auto receipt = std::get_if<kit::InputRequested>(&opened->outcome);
  if (!receipt) co_return Completion::Failure(stale);
  co_return co_await Confirm(std::move(context), request, receipt->id);
}

kit::Async<kit::RunCompletion> Restore(kit::RunContext context, kit::RunInput input, kit::RunResume resume) {
  const auto& saved = resume.checkpoint;
  if (!saved || saved->schema_version != 1) co_return Completion::Failure(stale);
  const auto* key = std::get_if<std::string>(&saved->state.value);
  if (!key) co_return Completion::Failure(stale);
  if (saved->stage == "exchange.review" && input.work_request)
    co_return co_await Review(std::move(context), *input.work_request, *key);
  if (key->empty()) co_return Completion::Failure(stale);
  if (saved->stage == "exchange.wait" && !input.work_request)
    co_return co_await Await(std::move(context), {*key});
  if (saved->stage == "exchange.reply" && input.work_request)
    co_return co_await Confirm(std::move(context), *input.work_request, {*key});
  co_return Completion::Failure(stale);
}

} // namespace

kit::AccessPolicy Exchange::Policy(kit::AccessPolicy fallback) {
  return [self = shared_from_this(), fallback = std::move(fallback)](kit::PolicyRequest request)
      -> kit::Async<kit::PolicyDecision> {
    using Decision = kit::AgentResult<kit::PolicyDecision>;
    using enum kit::Capability;
    if (request.capability == StartSessionRun && request.target.message) {
      auto it = self->decisions_.find(*request.target.message);
      if (it == self->decisions_.end() || it->second.first != request.target.session)
        co_return Decision::Failure(stale);
    }
    if (request.run_configuration && request.run_configuration->execution_profile &&
        (request.capability == UseRunConfiguration || request.capability == StartSessionRun)) {
      const auto& profile = *request.run_configuration->execution_profile;
      const auto route = self->pending_.find(profile.id);
      if (profile.version != 1 || !profile.id.value.starts_with("share-")) co_return Decision::Failure(stale);
      if (route != self->pending_.end() && route->second.from != request.target.session)
        co_return Decision::Failure(stale);
      if (request.capability == StartSessionRun && request.actor.run && route != self->pending_.end()) {
        self->routes_.emplace(*request.actor.run, route->second);
        self->pending_.erase(route);
      } else if (request.capability == UseRunConfiguration && route == self->pending_.end()) {
        co_return Decision::Failure(stale);
      }
    }
    co_return co_await fallback(std::move(request));
  };
}

kit::ReceivePolicy Exchange::Receive() {
  return [self = shared_from_this()](kit::ReceiveRequest input) -> kit::Async<kit::ReceiveDecision> {
    using enum kit::ReceiveAction;
    using Result = kit::AgentResult<kit::ReceiveDecision>;
    if (std::holds_alternative<kit::SessionReply>(input.payload)) co_return Result::Success({Allow});
    auto& envelope = std::get<kit::SessionMessageRequest>(input.payload);
    auto work = std::get_if<kit::WorkRequest>(&envelope.body);
    if (!work || !TextOnly(*work) || !input.sender.run || !input.sender.session ||
        input.sender.session == input.target.id || input.target.workspace) co_return Result::Success({Deny});
    auto decision = self->decisions_.find(input.message);
    auto action = decision == self->decisions_.end() ? Hold :
        decision->second.first == input.target.id && decision->second.second ? Allow : Deny;
    co_return Result::Success({action, false, kit::WorkScope{}});
  };
}

kit::AgentRegistration Exchange::Register(kit::AgentDefinition definition) {
  definition.capabilities = {kit::Capability::SendMessage, kit::Capability::WaitForResult, kit::Capability::Reply,
                             kit::Capability::ReadGoal};
  return {.definition = std::move(definition),
          .run = [self = shared_from_this()](kit::RunContext context, kit::RunInput input) {
            return self->Execute(std::move(context), std::move(input));
          }, .restore = Restore};
}

kit::Async<void> Exchange::Send(std::shared_ptr<kit::Conversation> chat, Session to, std::string text,
                                kit::Duration duration) {
  auto snapshot = chat->Snapshot();
  if (!snapshot || snapshot->summary.active_run || snapshot->summary.queued_inputs ||
      snapshot->summary.id == to || duration <= kit::Duration::zero() || duration > std::chrono::minutes(10) ||
      text.empty() || text.size() > 16384) co_return Done::Failure(stale);
  auto command = kit::NewCommandId();
  const kit::ExecutionProfileId profile{"share-" + command.value};
  pending_.emplace(profile, Route{snapshot->summary.id, to, Now() + duration});
  kit::UserRunOptions start{.execution_profile = kit::ExecutionProfileRef{profile, 1}};
  kit::SendInput input{.text = std::move(text)};
  auto sent = co_await chat->SendAsync(command, std::move(input), start);
  if (!sent.Succeeded()) {
    pending_.erase(profile);
    co_return Done::Failure(sent.Error());
  }
  co_return Done::Success();
}

kit::Async<void> Exchange::Decide(kit::SessionCollaboration channel, Message id, Session session, bool approve) {
  auto record = co_await channel.ReadMessageAsync(id);
  if (!record.Succeeded()) co_return Done::Failure(record.Error());
  if (record->summary.to != session || record->summary.delivery != kit::DeliveryState::Queued ||
      record->outcome || !decisions_.emplace(id, std::pair{session, approve}).second) co_return Done::Failure(stale);
  auto start = co_await channel.StartRequestAsync(kit::NewCommandId(), id);
  decisions_.erase(id);
  if (!start.Succeeded()) co_return Done::Failure(start.Error());
  co_return Done::Success();
}

kit::Async<kit::RunCompletion> Exchange::Execute(kit::RunContext context, kit::RunInput input) {
  if (auto route = routes_.extract(input.run)) {
    const auto& destination = route.mapped();
    if (input.trigger != kit::RunTrigger::UserInput || input.work_request) co_return Completion::Failure(stale);
    kit::WorkRequest work{.input = {.text = input.input.text}, .scope = kit::WorkScope{}, .request_start = false,
                          .reply = kit::ReplyExpectation{.reply_by = destination.deadline}};
    kit::SessionMessageRequest message{.to = destination.to, .body = std::move(work), .deliver_by = destination.deadline};
    auto sent = co_await context.Collaboration().SendMessageAsync({"request-" + input.run.value}, std::move(message));
    if (!sent.Succeeded()) co_return Completion::Failure(sent.Error());
    const auto* receipt = std::get_if<kit::MessageAccepted>(&sent->outcome);
    if (!receipt) co_return Completion::Failure(stale);
    const auto id = receipt->message;
    auto saved = co_await context.SaveCheckpointAsync({.stage = "exchange.wait", .schema_version = 1,
                                                      .state = Json{id.value}});
    if (!saved.Succeeded()) co_return Completion::Failure(saved.Error());
    co_return co_await Await(std::move(context), id);
  }
  kit::ModelInput prompt{.instruction = "Answer the latest request. Do not disclose unrelated conversation history."};
  if (context.Model().id.value == "ariamist.echo") prompt.instruction = input.input.text;
  auto answer = co_await context.CompleteAsync(std::move(prompt));
  if (!answer.Succeeded()) co_return Completion::Failure(answer.Error());
  if (!input.work_request) co_return Completion::Success({});
  // Persist the answer before publishing a form. If the app closes after the
  // form commit, requesting it again by command ID returns the original form.
  auto saved = co_await context.SaveCheckpointAsync({.stage = "exchange.review", .schema_version = 1,
                                                    .state = Json{answer->text}});
  if (!saved.Succeeded()) co_return Completion::Failure(saved.Error());
  co_return co_await Review(std::move(context), *input.work_request, std::move(answer->text));
}

} // namespace ariamist
