#include <app_resources.h>
#include "ui/design.h"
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
  std::vector<SegmentOption> choices;
  for (int value : {1, 5, 10})
    choices.push_back({StringVariant::Format(app::strings::exchange_minutes, value), minutes.Get() == value,
                       [minutes, value] { minutes = value; }});
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(state->AgentLabel(target.agent) + " · " + title, target.id.value),
    StatusBanner(BannerTone::Info, app::strings::exchange_note),
    TextField(text).Variant(TextFieldVariant::Outlined).Label(app::strings::exchange_share)
        .LineLimits(TextFieldLineLimits::MultiLine(2, 6))
        .OnChanged([text](const TextEditingValue& v) { text = v; }).Key("share-text"),
    SettingRow(app::strings::exchange_time, SegmentBar(std::move(choices))),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::exchange_send).OnClick([=] {
      if (state->active.Get() != session.Get()) return;
      state->Share(target.id, text->text, std::chrono::minutes(minutes.Get()));
      dialog.Dismiss();
    }).With(Enabled{!state->busy && !text->text.empty() && text->text.size() <= 16384}).Key("share-send"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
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
  if (failed) return StatusBanner(BannerTone::Error, app::strings::exchange_failed);
  auto record = data.Get();
  if (!record) return StatusBanner(BannerTone::Info, app::strings::exchange_inbox);
  if (record->outcome || !remaining.Get()) return StatusBanner(BannerTone::Warning, app::strings::exchange_expired);
  const auto& work = std::get<kit::WorkRequest>(record->request->body);
  auto decide = [=](bool accept) {
    if (state->active.Get() != item.to || state->busy) return;
    state->DecideRequest(item.id, accept);
    dialog.Dismiss();
  };
  const auto& theme = UseTheme();
  return SectionCard({
    Row {
      Text(StringVariant::Format(app::strings::exchange_source, Source(state, item.from)), TextRole::Label)
          .With(Grow(), Foreground(theme.colors.on_surface_variant)),
      Badge(StringVariant::Format(app::strings::exchange_left, remaining.Get()), BadgeTone::Warning),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    Text(work.input.text),
    Text(app::strings::exchange_preview, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
    Row {
      Spacer(),
      SecondaryButton(app::strings::exchange_decline, [decide] { decide(false); }, !state->busy, "request-decline"),
      Button(app::strings::exchange_accept).OnClick([decide] { decide(true); })
          .With(Enabled{!state->busy}).Key("request-accept"),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  }, 10.0F, 8.0F);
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
  return SectionCard({
    Row {
      Text(UseString(app::strings::agent_reply) + " · " + id.value, TextRole::Label)
          .LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow()),
      queued.Get() ? SecondaryButton(app::strings::exchange_withdraw, [=] {
        host->WithdrawRequest(id);
        dialog.Dismiss();
      }, !host->busy, "withdraw-" + id.value) : View{},
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  }, 8.0F, 0.0F);
}

} // namespace

[[huxerui::composable]]
View CollaborationDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto chat = state->conversation.Get();
  auto snapshot = chat ? chat->Snapshot() : nullptr;
  if (!snapshot) return StatusBanner(BannerTone::Error, app::strings::exchange_failed);
  auto& draft = workspace->drafts[snapshot->summary.id.value];
  auto excerpt = draft.sources->quote ? draft.sources->quote->text : std::string{};
  std::vector<View> rows{DialogHeader(app::strings::exchange)};
  for (const auto& item : snapshot->inbox) {
    if (item.delivery != kit::DeliveryState::Queued || item.to != snapshot->summary.id || item.in_reply_to) continue;
    rows.push_back(RequestCard(item, dialog).Key("request-" + item.id.value));
  }
  auto choices = state->Recipients();
  if (!choices.empty()) rows.push_back(SectionTitle(app::strings::exchange_to));
  for (const auto& target : choices) {
    auto title = target.title_source == kit::SessionTitleSource::Placeholder ? UseString(app::strings::new_conversation) : target.title;
    rows.push_back(SecondaryButton(state->AgentLabel(target.agent) + " · " + title,
        [dialogs, target, excerpt, dialog] {
          dialog.Dismiss();
          dialogs.Show([target, excerpt](DialogContext context) { return RequestEditor(context, target, excerpt); });
        }, !state->busy && !snapshot->summary.active_run && !snapshot->summary.queued_inputs,
        "recipient-" + target.id.value));
  }
  for (auto it = snapshot->runs.rbegin(); it != snapshot->runs.rend(); ++it) {
    if (it->result && it->result->structured) {
      auto details = std::get_if<kit::JsonValue::Object>(&it->result->structured->value);
      if (!details || !details->contains("request") || !details->contains("status")) continue;
      auto id = std::get_if<std::string>(&details->at("request").value);
      auto status = std::get_if<std::string>(&details->at("status").value);
      if (id && status) {
        const auto tone = *status == "received" ? BadgeTone::Success
                        : *status == "expired" || *status == "declined" ? BadgeTone::Warning
                        : BadgeTone::Neutral;
        rows.push_back(Row {
          Badge(Outcome(*status), tone),
          Text(*id, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
              .With(Grow(), Foreground(UseTheme().colors.on_surface_variant)),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)));
      }
    }
    for (auto& wait : it->waits) {
      if (auto id = std::get_if<Message>(&wait.subject); id && wait.kind == kit::WaitKind::Reply)
        rows.push_back(Waiting(*id, dialog).Key("waiting-" + id->value));
    }
  }
  if (rows.size() == 1) rows.push_back(Text(app::strings::exchange_empty, TextRole::Label)
      .With(Foreground(UseTheme().colors.on_surface_variant)));
  return DialogFrame(DialogSize::Standard, std::move(rows), Row {
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  });
}

namespace {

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
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(app::strings::exchange_review, StringVariant::Format(app::strings::exchange_recipient, recipient)),
    StatusBanner(BannerTone::Info, app::strings::exchange_note),
    TextField(text).Variant(TextFieldVariant::Outlined).Label(app::strings::exchange_draft)
        .LineLimits(TextFieldLineLimits::MultiLine(3, 8))
        .OnChanged([text](const TextEditingValue& v) { text = v; }).Key("reply-text"),
    failed.Get() ? StatusBanner(BannerTone::Error, app::strings::exchange_failed) : View{},
  }, Row {
    SecondaryButton(app::strings::exchange_decline, [submit] { submit(false); }, !sending.Get()),
    Spacer(),
    SecondaryButton(app::strings::close, [dialog] { dialog.Dismiss(); }, !sending.Get()),
    Button(app::strings::exchange_return).OnClick([submit] { submit(true); })
        .With(Enabled{!sending.Get() && !recipient.empty() && !text->text.empty() && text->text.size() <= 16384})
        .Key("reply-send"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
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
  return CompactPillButton(app::strings::exchange, [dialogs] { dialogs.Show(CollaborationDialog); },
                           app::images::ic_exchange, false, true, "collaboration");
}
} // namespace ariamist
