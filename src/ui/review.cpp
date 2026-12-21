#include <app_resources.h>
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {
using Chat = std::shared_ptr<kit::Conversation>;
using Sources = State<kit::AgentChatDraftSources>;

StringResource Kind(std::string_view type) {
  if (type == "ariamist.document") return app::strings::review_document;
  if (type == "ariamist.report") return app::strings::review_report;
  return app::strings::review_diff;
}

[[huxerui::composable]]
View VersionList(DialogContext dialog, Chat chat, ReviewRoute route) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  using Entries = std::vector<kit::ArtifactPreview>;
  auto entries = UseState(std::shared_ptr<const Entries>{});
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      Entries items;
      auto snapshot = chat->Snapshot();
      if (snapshot) {
        for (auto it = snapshot->artifacts.rbegin(); it != snapshot->artifacts.rend(); ++it) {
          if (!it->id.value.starts_with("edit-")) continue;
          auto preview = co_await chat->PreviewArtifactAsync(*it);
          if (preview.Succeeded() && preview->access_revision == snapshot->access_revision)
            items.push_back(std::move(preview).Value());
        }
      }
      entries = std::make_shared<const Entries>(std::move(items));
    });
    return [worker] { worker.Cancel(); };
  }, chat);
  std::vector<View> rows{Text(app::strings::review_title, TextRole::Title)};
  auto folder = host->Folder();
  auto list = entries.Get();
  if (!folder || !folder->granted || host->conversation.Get() != chat)
    rows.push_back(Text(app::strings::review_missing));
  else if (!list) rows.push_back(Text(app::strings::review_loading));
  else if (list->empty()) rows.push_back(Text(app::strings::review_none));
  else for (const auto& preview : *list) {
    rows.push_back(Row {
      Column {
        Text(preview.summary).LineLimit(2).Overflow(TextOverflow::Ellipsis),
        Text(Kind(preview.type), TextRole::Label),
      }.With(Spacing(3.0F), Grow()),
      Chip(app::strings::review_open).OnClick([=, ref = preview.artifact] {
        if (host->conversation.Get() == chat) route.Open(ref);
        dialog.Dismiss();
      }),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
  }
  return SettingsPanel(std::move(rows), Row {
    Spacer(),
    Chip(app::strings::close).OnClick([dialog] { dialog.Dismiss(); }),
  });
}

[[huxerui::composable]]
View EditDetails(Chat chat, Sources sources, ReviewRoute route, std::shared_ptr<const EditReview> item) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto editing = UseState(false);
  auto sending = UseState(false);
  auto failed = UseState(false);
  auto details = UseState(false);
  auto text = UseState(TextEditingValue::FromText(item->inserted));
  const auto& metadata = item->record.metadata;
  const auto ref = metadata.ref;
  const auto& colors = UseTheme().colors;
  const bool diff = metadata.type == "ariamist.diff";
  auto prepare = [=](bool rework) {
    if (sending.Get() || host->conversation.Get() != chat) return;
    sending = true;
    failed = false;
    auto change = rework ? std::optional{text->text} : std::nullopt;
    tasks.Launch([=]() -> Task<void> {
      auto result = co_await host->PrepareReview(ref, change);
      if (result.Succeeded()) route.page = std::nullopt;
      else { failed = true; sending = false; }
    });
  };
  auto part = [&](StringResource label, std::string key, const std::string& value) {
    return Column {
      Text(label, TextRole::Label),
      value.empty() ? View(Text(app::strings::review_empty)) :
          kit::AgentChatArtifactText(chat, ref, {key}, value, sources).With(Frame{.height = 108.0F}).Key(key),
    }.With(Padding(12.0F), Spacing(6.0F), Background(colors.surface_container_low),
           CornerRadius(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
  };
  std::vector<View> rows{
    Text(Kind(metadata.type), TextRole::Title),
    part(diff ? app::strings::review_removed : app::strings::review_before, "before", item->removed),
    part(diff ? app::strings::review_added : app::strings::review_after, "after", item->inserted),
    Chip(app::strings::review_provenance, details.Get()).OnChanged([details](bool show) { details = show; }),
  };
  if (details.Get()) {
    rows.push_back(Text(StringVariant::Format(app::strings::review_session, item->record.session.value), TextRole::Label));
    rows.push_back(Text("Run · " + item->record.run.value, TextRole::Label));
    rows.push_back(Text(StringVariant::Format(app::strings::review_call, item->record.call->value), TextRole::Label));
    rows.push_back(Text(StringVariant::Format(app::strings::review_approved, item->approval.value), TextRole::Label));
    rows.push_back(Text(StringVariant::Format(app::strings::review_plan, item->plan.value), TextRole::Label));
    rows.push_back(Text(StringVariant::Format(app::strings::review_versions, item->before, item->after), TextRole::Label));
    if (item->reverts)
      rows.push_back(Text(StringVariant::Format(app::strings::review_reverts, item->reverts->value), TextRole::Label));
  }

  if (!item->latest) rows.push_back(Text(app::strings::review_history_only));
  else if (editing.Get()) {
    rows.clear();
    rows.push_back(Text(app::strings::review_rework, TextRole::Title));
    rows.push_back(part(app::strings::review_after, "after", item->inserted));
    rows.push_back(TextField(text).Label(app::strings::review_replace).LineLimits(TextFieldLineLimits::MultiLine(2, 8))
        .OnChanged([text](const TextEditingValue& value) { text = value; }).Key("review-replacement"));
    rows.push_back(Text(app::strings::review_limit, TextRole::Label));
  }
  if (failed.Get()) rows.push_back(Text(app::strings::change_conflict));
  View actions;
  if (item->latest && editing.Get()) {
    actions = Flow {
      Chip(app::strings::cancel).OnClick([editing] { editing = false; }),
      Button(app::strings::review_request).OnClick([prepare] { prepare(true); })
          .With(Enabled{text->text != item->inserted && text->text.size() <= 4096}).Key("review-prepare"),
    }.With(Spacing(8.0F), Enabled{!sending.Get()});
  } else if (item->latest) {
    actions = Flow {
      Chip(app::strings::review_revert).OnClick([prepare] { prepare(false); }).Key("review-revert"),
      Button(app::strings::review_rework).OnClick([editing] { editing = true; }).Key("review-rework"),
    }.With(Spacing(8.0F), Enabled{!sending.Get()});
  }
  return Column {
    ScrollView(Column(std::move(rows)).With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch)))
        .With(ScrollBar(), Grow()),
    std::move(actions),
  }.With(Spacing(10.0F), Padding(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View EditPage(Chat chat, Sources sources, ReviewRoute route, kit::ArtifactRef ref) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto data = UseState(std::shared_ptr<const EditReview>{});
  auto failed = UseState(false);
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto item = co_await host->ReadReview(ref);
      if (item.Succeeded()) data = std::make_shared<const EditReview>(std::move(item).Value());
      else failed = true;
    });
    return [worker] { worker.Cancel(); };
  }, chat, ref);
  auto folder = host->Folder();
  if (!folder || !folder->granted || failed.Get() || host->conversation.Get() != chat)
    return Text(app::strings::review_missing);
  if (!data.Get()) return Text(app::strings::review_loading);
  return Row {
    EditDetails(chat, sources, route, data.Get()).With(Grow()),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}
} // namespace

[[huxerui::composable]]
View EditHistory() {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  auto chat = host->conversation.Get();
  auto route = workspace->drafts[host->active->value].review;
  return Chip(app::strings::review_history).OnClick([=] {
    if (chat) dialogs.Show([=](DialogContext dialog) { return VersionList(dialog, chat, route); });
  }).Key("review-history");
}

View ReviewableChat(Chat chat, kit::AgentChatOptions options, ReviewRoute route) {
  const auto page = route.page.Get();
  if (page) {
    options.navigation.review_only = true;
    options.navigation.review_request = page;
    options.renderers.artifact = [route](const kit::ArtifactPreview& preview, Chat source, Sources sources)
        -> std::optional<View> {
      return EditPage(source, sources, route, preview.artifact).Key(preview.summary);
    };
    const auto version = page->artifact.id.value + "-" + std::to_string(page->artifact.version);
    return Column {
      Chip(app::strings::review_back).OnClick([route] { route.page = std::nullopt; }).Key("review-back"),
      kit::AgentChat(std::move(chat), std::move(options)).With(Grow()).Key("review-page-" + version),
    }.With(Padding(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
  }
  options.navigation.review_request = route.request.Get();
  options.navigation.open_artifact_review = [route](const kit::ArtifactPreview& preview, std::optional<ViewHandle>) {
    auto requested = route.request.Get();
    if (!requested || requested->artifact != preview.artifact) return false;
    route.request = std::nullopt;
    route.page = requested;
    return true;
  };
  options.renderers.artifact_summary = [route, other = std::move(options.renderers.artifact_summary)](
      const kit::ArtifactPreview& preview, Chat source) -> std::optional<View> {
    if (!preview.artifact.id.value.starts_with("edit-")) return other ? other(preview, source) : std::nullopt;
    return Row {
      Text(preview.summary).With(Grow()),
      Chip(app::strings::review_open).OnClick([route, ref = preview.artifact] { route.Open(ref); }),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center));
  };
  return kit::AgentChat(std::move(chat), std::move(options)).Key("workspace-chat");
}
} // namespace ariamist
