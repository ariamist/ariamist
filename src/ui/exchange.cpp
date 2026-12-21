#include <app_resources.h>
#include "ui/workspace.h"

#include <algorithm>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {
using Host = std::shared_ptr<AgentAppState>;
using Chat = std::shared_ptr<kit::Conversation>;
using Message = kit::CollaborationMessageId;

std::string Source(const Host& host, const kit::ActionParty& from) {
  auto label = from.agent ? host->AgentLabel(*from.agent) : std::string{};
  if (from.session) label += " · " + from.session->value;
  return label;
}

[[huxerui::composable]]
View RequestEditor(DialogContext dialog, kit::SessionSummary target, std::string excerpt) {
  auto state = UseService<AgentAppState>();
  auto text = UseState(TextEditingValue::FromText(excerpt));
  auto minutes = UseState(5);
  auto session = UseState(state->active.Get());
  const auto title = target.title_source == kit::SessionTitleSource::Placeholder ?
                     UseString(app::strings::new_conversation) : target.title;
  std::vector<View> choices;
  for (int value : {1, 5, 10})
    choices.push_back(Chip(StringVariant::Format(app::strings::exchange_minutes, value), minutes.Get() == value)
        .OnChanged([minutes, value](bool) { minutes = value; }));
  return SettingsPanel({
    Text(state->AgentLabel(target.agent) + " · " + title, TextRole::Title),
    Text(target.id.value, TextRole::Label),
    Text(app::strings::exchange_note),
    TextField(text).Label(app::strings::exchange_share).LineLimits(TextFieldLineLimits::MultiLine(2, 6))
        .OnChanged([text](const TextEditingValue& v) { text = v; }).Key("share-text"),
    Text(app::strings::exchange_time, TextRole::Label),
    Flow(std::move(choices)).With(Spacing(6.0F)),
  }, Row {
    Chip(app::strings::cancel).OnClick([dialog] { dialog.Dismiss(); }),
    Spacer(),
    Button(app::strings::exchange_send).OnClick([=] {
      if (state->active.Get() != session.Get()) return;
      state->Share(target.id, text->text, std::chrono::minutes(minutes.Get()));
      dialog.Dismiss();
    }).With(Enabled{!state->busy && !text->text.empty() && text->text.size() <= 16384}).Key("share-send"),
  }.With(CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View RequestCard(kit::CollaborationSummary item, DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto data = UseState(std::shared_ptr<const kit::CollaborationRecord>{});
  auto failed = UseState(false);
  auto remaining = UseState(0);
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto current = co_await state->ReadRequest(item.id);
      if (!current.Succeeded() || !current->request) { failed = true; co_return; }
      auto work = std::get_if<kit::WorkRequest>(&current->request->body);
      if (!work || !work->reply || !work->reply->reply_by) { failed = true; co_return; }
      auto deadline = *work->reply->reply_by;
      data = std::make_shared<const kit::CollaborationRecord>(std::move(current).Value());
      for (;;) {
        auto delta = deadline - std::chrono::system_clock::now();
        int seconds = static_cast<int>(std::chrono::ceil<std::chrono::seconds>(delta).count());
        remaining = std::max(0, seconds);
        if (seconds <= 0) break;
        co_await Delay(std::chrono::seconds(1));
      }
    });
    return [worker] { worker.Cancel(); };
  }, item.id.value);
  if (failed) return Text(app::strings::exchange_failed);
  auto record = data.Get();
  if (!record) return Text(app::strings::exchange_inbox);
  if (record->outcome || !remaining.Get()) return Text(app::strings::exchange_expired);
  const auto& work = std::get<kit::WorkRequest>(record->request->body);
  auto decide = [=](bool accept) {
    if (state->active.Get() != item.to || state->busy) return;
    state->DecideRequest(item.id, accept);
    dialog.Dismiss();
  };
  return Column {
    Text(StringVariant::Format(app::strings::exchange_source, Source(state, item.from)), TextRole::Label),
    Text(work.input.text),
    Text(StringVariant::Format(app::strings::exchange_left, remaining.Get()), TextRole::Label),
    Text(app::strings::exchange_preview, TextRole::Label),
    Row {
      Chip(app::strings::exchange_decline).OnClick([decide] { decide(false); }).Key("request-decline"),
      Spacer(),
      Button(app::strings::exchange_accept).OnClick([decide] { decide(true); }).Key("request-accept"),
    }.With(Enabled{!state->busy}, CrossAlign(CrossAxisAlignment::Center)),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

StringResource Outcome(std::string_view status) {
  if (status == "received") return app::strings::exchange_received;
  if (status == "declined") return app::strings::exchange_declined;
  if (status == "expired") return app::strings::exchange_expired;
  if (status == "withdrawn") return app::strings::exchange_withdrawn;
  return app::strings::exchange_failed;
}

[[huxerui::composable]]
View Waiting(Message id, DialogContext dialog) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto queued = UseState(false);
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto record = co_await host->ReadRequest(id);
      queued = record.Succeeded() && record->summary.delivery == kit::DeliveryState::Queued;
    });
    return [worker] { worker.Cancel(); };
  }, id.value);
  return Column {
    Text(UseString(app::strings::agent_reply) + " · " + id.value, TextRole::Label),
    queued.Get() ? Chip(app::strings::exchange_withdraw).OnClick([=] {
      host->WithdrawRequest(id);
      dialog.Dismiss();
    }).With(Enabled{!host->busy}).Key("withdraw-" + id.value) : View{},
  }.With(Spacing(6.0F));
}

[[huxerui::composable]]
View CollaborationDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot) return Text(app::strings::exchange_failed);
  auto& draft = workspace->drafts[snapshot->summary.id.value];
  auto excerpt = draft.sources->quote ? draft.sources->quote->text : std::string{};
  std::vector<View> rows{Text(app::strings::exchange, TextRole::Title)};
  for (const auto& item : snapshot->inbox) {
    if (item.delivery != kit::DeliveryState::Queued || item.to != snapshot->summary.id || item.in_reply_to) continue;
    rows.push_back(RequestCard(item, dialog).Key("request-" + item.id.value));
  }
  auto choices = state->Recipients();
  if (!choices.empty()) rows.push_back(Text(app::strings::exchange_to, TextRole::Label));
  for (const auto& target : choices) {
    auto title = target.title_source == kit::SessionTitleSource::Placeholder ? UseString(app::strings::new_conversation) : target.title;
    rows.push_back(Chip(state->AgentLabel(target.agent) + " · " + title).OnClick([dialogs, target, excerpt, dialog] {
      dialog.Dismiss();
      dialogs.Show([target, excerpt](DialogContext context) { return RequestEditor(context, target, excerpt); });
    }).With(Enabled{!state->busy && !snapshot->summary.active_run && !snapshot->summary.queued_inputs})
        .Key("recipient-" + target.id.value));
  }
  for (auto it = snapshot->runs.rbegin(); it != snapshot->runs.rend(); ++it) {
    if (it->result && it->result->structured) {
      auto details = std::get_if<kit::JsonValue::Object>(&it->result->structured->value);
      if (!details || !details->contains("request") || !details->contains("status")) continue;
      auto id = std::get_if<std::string>(&details->at("request").value);
      auto status = std::get_if<std::string>(&details->at("status").value);
      if (id && status) rows.push_back(Text(UseString(Outcome(*status)) + " · " + *id, TextRole::Label));
    }
    for (auto& wait : it->waits) {
      if (auto id = std::get_if<Message>(&wait.subject); id && wait.kind == kit::WaitKind::Reply)
        rows.push_back(Waiting(*id, dialog).Key("waiting-" + id->value));
    }
  }
  if (rows.size() == 1) rows.push_back(Text(app::strings::exchange_empty));
  return SettingsPanel(std::move(rows), Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }));
}

[[huxerui::composable]]
View ReplyEditor(DialogContext dialog, Chat chat, kit::InteractionSnapshot item, std::string answer) {
  auto tasks = UseTaskScope();
  auto host = UseService<AgentAppState>();
  std::string recipient;
  if (auto view = chat->Snapshot()) {
    for (auto& incoming : view->inbox) {
      if (item.run && incoming.target_run == item.run && !incoming.in_reply_to)
        recipient = Source(host, incoming.from);
    }
  }
  auto text = UseState(TextEditingValue::FromText(answer));
  auto sending = UseState(false);
  auto failed = UseState(false);
  auto submit = [=](bool publish) {
    if (sending) return;
    sending = true;
    tasks.Launch([=]() -> Task<void> {
      kit::InteractionReply reply{item.id, item.version, kit::DismissForm{}};
      if (publish) reply.response = kit::JsonValue{text->text};
      auto result = co_await chat->SubmitAsync(kit::NewCommandId(), std::move(reply));
      if (result.Succeeded()) dialog.Dismiss();
      else { failed = true; sending = false; }
    });
  };
  return SettingsPanel({
    Text(app::strings::exchange_review, TextRole::Title),
    Text(StringVariant::Format(app::strings::exchange_recipient, recipient), TextRole::Label),
    Text(app::strings::exchange_note),
    TextField(text).Label(app::strings::exchange_draft).LineLimits(TextFieldLineLimits::MultiLine(3, 8))
        .OnChanged([text](const TextEditingValue& v) { text = v; }).Key("reply-text"),
    failed.Get() ? Text(app::strings::exchange_failed) : View{},
  }, Flow {
    Chip(app::strings::close).OnClick([dialog] { dialog.Dismiss(); }),
    Chip(app::strings::exchange_decline).OnClick([submit] { submit(false); }),
    Button(app::strings::exchange_return).OnClick([submit] { submit(true); })
        .With(Enabled{!recipient.empty() && !text->text.empty() && text->text.size() <= 16384}).Key("reply-send"),
  }.With(Spacing(6.0F), Enabled{!sending.Get()}));
}

[[huxerui::composable]]
View ReplyAction(Chat chat, kit::InteractionSnapshot item, std::string answer) {
  auto dialogs = UseDialog();
  return Button(app::strings::exchange_review).OnClick([=] {
    dialogs.Show([=](DialogContext dialog) { return ReplyEditor(dialog, chat, item, answer); });
  }).Key("review-reply");
}
} // namespace

std::optional<View> ReviewReply(const kit::InteractionSnapshot& item, Chat chat) {
  auto form = std::get_if<kit::FormRequest>(&item.body);
  if (!form || form->title != "Ariamist") return {};
  auto answer = std::get_if<std::string>(&form->presentation.value);
  if (!answer) return {};
  return ReplyAction(std::move(chat), item, *answer);
}

[[huxerui::composable]]
View Collaboration() {
  auto dialogs = UseDialog();
  return Chip(app::strings::exchange).OnClick([dialogs] { dialogs.Show(CollaborationDialog); }).Key("collaboration");
}
} // namespace ariamist
