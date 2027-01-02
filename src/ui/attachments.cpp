#include <app_resources.h>
#include <algorithm>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
import ariamist.storage;
#else
#include "agent/runtime.h"
#include "storage/profile.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {
using Entry = std::shared_ptr<const kit::AgentChatAttachment>;
using Sources = State<kit::AgentChatDraftSources>;
using Host = std::shared_ptr<AgentAppState>;
using Code = kit::ErrorCode;

struct Selection {
  std::shared_ptr<const Attachment> draft;
  kit::AgentChatAttachment chip;
};

std::size_t DraftBytes(const std::vector<Entry>& items) {
  std::size_t total = 0;
  for (const auto& item : items)
    if (item && item->preview) total += item->preview->EncodedBytes().size();
  return total;
}

struct Destination {
  Host host;
  kit::SessionId session;
  std::optional<kit::AgentId> side;
  bool Available() const {
    if (!host->CanUseImages() || session.value.empty()) return false;
    if (!side) return session == host->active.Get();
    return (side->value == "ariamist.selection." + host->next->model->id.value ||
            side->value == "ariamist.panel." + host->next->model->id.value) &&
           session != host->active.Get();
  }
};

kit::AgentResult<Entry> Import(const Destination& target, std::string name, ImageAsset image,
                               std::size_t count, std::size_t bytes) {
  using Result = kit::AgentResult<Entry>;
  if (!target.Available())
    return Result::Failure({Code::Unsupported, "Select a model with image input enabled."});
  if (count >= Attachments::MaxImages)
    return Result::Failure({Code::BudgetExceeded, "Limit each message to four images."});
  // AgentKit also counts text and instructions toward the 4 MiB context limit.
  if (bytes + image.EncodedBytes().size() > 3 * 1024 * 1024)
    return Result::Failure({Code::BudgetExceeded, "Keep images under 3 MiB per message."});
  auto staged = target.host->Images()->Stage(target.session, std::move(name), image, target.side.has_value());
  if (!staged.Succeeded()) return Result::Failure(staged.Error());
  const auto& item = staged.Value();
  auto detail = std::to_string(image.PixelWidth()) + " × " + std::to_string(image.PixelHeight());
  auto owner = std::make_shared<Selection>(Selection{item, {item->id, item->name, image, std::move(detail)}});
  return Result::Success(Entry(owner, &owner->chip));
}

kit::Async<ImageAsset> ReadImage(FileReference file) {
  using Result = kit::AgentResult<ImageAsset>;
  const kit::AgentError failed{Code::ProviderFailure, "Could not read the selected file."};
  auto stream = co_await file.OpenReadAsync();
  if (!stream.Succeeded()) co_return Result::Failure(failed);
  Bytes bytes;
  for (;;) {
    auto chunk = co_await stream->ReadAsync(32768);
    if (!chunk.Succeeded()) co_return Result::Failure(failed);
    if (chunk->empty()) break;
    if (bytes.size() + chunk->size() > Attachments::MaxBytes)
      co_return Result::Failure({Code::BudgetExceeded, "Each image must be at most 2 MiB."});
    bytes.insert(bytes.end(), chunk->begin(), chunk->end());
  }
  try {
    co_return Result::Success(ImageAsset::FromEncoded(std::move(bytes)));
  } catch (const std::invalid_argument&) {
    co_return Result::Failure({Code::Unsupported, "Choose a PNG or JPEG image."});
  }
}

Task<void> SelectImages(std::shared_ptr<FilePicker> picker, Sources sources, kit::AgentChatAttachmentImport importer,
                        State<bool> busy, State<bool> failed) {
  FilePickerFilter filter{.name = "PNG / JPEG", .extensions = {"png", "jpg", "jpeg"}};
  auto files = co_await picker->OpenFilesAsync(std::move(filter));
  if (!files.empty()) {
    auto result = co_await importer.import_files(std::move(files));
    failed = !result.Succeeded();
    if (result.Succeeded()) {
      auto next = sources.Get();
      std::ranges::move(result.Value(), std::back_inserter(next.attachments));
      sources = std::move(next);
    }
  }
  busy = false;
}

kit::AgentChatAttachmentImport Importer(Destination target, Sources sources) {
  return {
    .import_files = [target, sources](std::vector<FileReference> files) -> kit::Async<std::vector<Entry>> {
      using Result = kit::AgentResult<std::vector<Entry>>;
      if (!target.Available())
        co_return Result::Failure({Code::Unsupported, "Select a model with image input enabled."});
      if (files.size() + sources->attachments.size() > Attachments::MaxImages)
        co_return Result::Failure({Code::BudgetExceeded, "Limit each message to four images."});
      std::vector<Entry> items;
      for (auto& file : files) {
        auto name = file.Name();
        auto image = co_await ReadImage(std::move(file));
        if (!image.Succeeded()) co_return Result::Failure(image.Error());
        auto imported = Import(target, std::move(name), std::move(image).Value(),
                               items.size() + sources->attachments.size(), DraftBytes(items) + DraftBytes(sources->attachments));
        if (!imported.Succeeded()) co_return Result::Failure(imported.Error());
        items.push_back(std::move(imported).Value());
      }
      co_return Result::Success(std::move(items));
    },
    .import_image = [target, sources](ImageAsset image) -> kit::Async<Entry> {
      co_return Import(target, {}, std::move(image), sources->attachments.size(), DraftBytes(sources->attachments));
    },
  };
}

} // namespace

kit::AgentChatAttachmentImport ImageImporter(Host host, Sources sources) {
  return Importer({host, host->active.Get(), {}}, sources);
}

void ConfigureSideImages(kit::AgentChatComposerOptions& composer, kit::SessionId session, kit::AgentId assistant) {
  Destination target{UseService<AgentAppState>(), std::move(session), std::move(assistant)};
  if (composer.sources && target.Available()) composer.attachment_import = Importer(std::move(target), *composer.sources);
}

void LaunchPickImages(Host host, std::shared_ptr<Workspace> workspace,
                      std::shared_ptr<FilePicker> picker, TaskScope tasks, State<bool> failed) {
  if (!host->CanUseImages() || !picker) return;
  auto sources = workspace->drafts[host->active->value].sources;
  if (sources->attachments.size() >= Attachments::MaxImages) return;
  failed = false;
  auto busy = State<bool>{true};
  auto importer = ImageImporter(std::move(host), sources);
  tasks.Launch(SelectImages(std::move(picker), std::move(sources), std::move(importer), busy, failed));
}

[[huxerui::composable]]
View ImagePicker() {
  auto host = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto picker = UseService<FilePicker>();
  auto tasks = UseTaskScope();
  auto busy = UseState(false);
  auto failed = UseState(false);
  if (!host->CanUseImages() || !picker) return View{};
  auto sources = workspace->drafts[host->active->value].sources;
  return Column {
    CompactPillButton(app::strings::add_image, [=] {
      busy = true;
      failed = false;
      tasks.Launch(SelectImages(picker, sources, ImageImporter(host, sources), busy, failed));
    }, app::images::ic_image, false, !busy && sources->attachments.size() < Attachments::MaxImages, "add-image"),
    failed ? Text(app::strings::image_failed, TextRole::Label)
        .With(Foreground(UseTheme().colors.error)) : View{},
  }.With(Spacing(4.0F));
}
} // namespace ariamist
