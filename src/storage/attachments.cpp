#include "storage/attachments.h"
#include <huxerui/agentkit/runtime.h>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using Entry = std::shared_ptr<const Attachment>;
const kit::AgentError expired{kit::ErrorCode::NotFound, "Attachment unavailable."};
const kit::AgentError denied{kit::ErrorCode::PermissionDenied, "Attachment belongs to a different chat."};
}

kit::AgentResult<Entry> Attachments::Stage(kit::SessionId session, std::string name, huxerui::ImageAsset image,
                                             bool ephemeral) {
  using Result = kit::AgentResult<Entry>;
  if (!storage_.load || !storage_.save || session.value.empty()) return Result::Failure(denied);
  if (!image.HasValue() || (image.MimeType() != "image/jpeg" && image.MimeType() != "image/png"))
    return Result::Failure({kit::ErrorCode::Unsupported, "Choose a PNG or JPEG image."});
  if (image.EncodedBytes().size() > MaxBytes || std::uint64_t{image.PixelWidth()} * image.PixelHeight() > 16000000)
    return Result::Failure({kit::ErrorCode::BudgetExceeded, "Each image must fit within 2 MiB and 16 megapixels."});
  if (name.empty() || name.size() > 160 || name.find_first_of("/\\\r\n") != std::string::npos ||
      name.contains('\0')) name = image.MimeType() == "image/jpeg" ? "image.jpg" : "image.png";
  std::erase_if(drafts_, [](const auto& pair) { return pair.second.expired(); });
  auto item = std::make_shared<Attachment>(Attachment{
      {"image-" + kit::NewCommandId().value}, std::move(session), std::move(name), std::move(image), ephemeral});
  drafts_.emplace(item->id, item);
  return Result::Success(std::move(item));
}

kit::Async<Attachment> Attachments::Load(kit::ArtifactResolveRequest request) {
  using Result = kit::AgentResult<Attachment>;
  if (request.actor.principal.value != "local-user" || !request.storage_handle.starts_with("image-") ||
      request.artifact.id.value != request.storage_handle || request.artifact.version != 1)
    co_return Result::Failure(expired);
  if (auto found = temporary_.find(request.artifact.id); found != temporary_.end()) {
    if (request.actor.session && request.actor.session != found->second->session) co_return Result::Failure(denied);
    co_return Result::Success(*found->second);
  }
  auto loaded = co_await storage_.load(std::move(request.storage_handle));
  if (loaded.Succeeded() && request.actor.session && request.actor.session != loaded.Value().session)
    co_return Result::Failure(denied);
  co_return loaded;
}

std::optional<huxerui::ImageAsset> Attachments::Preview(const kit::SessionId& session, const kit::ArtifactRef& ref) const {
  if (ref.version == 1)
    for (const auto& preview : previews_)
      if (preview.session == session && preview.id == ref.id) return preview.image;
  return {};
}

void Attachments::Forget(const kit::SessionId& session) {
  std::erase_if(previews_, [&](const Attachment& item) { return item.session == session; });
  std::erase_if(temporary_, [&](const auto& item) { return item.second->session == session; });
  std::erase_if(drafts_, [&](const auto& item) {
    auto draft = item.second.lock();
    return !draft || draft->session == session;
  });
}

kit::ArtifactStore Attachments::Callbacks() {
  auto self = shared_from_this();
  kit::ArtifactStore store;
  store.resolve_staged_attachment = [self](kit::ActionParty actor, kit::SessionId session, kit::ArtifactId id)
      -> kit::Async<kit::ArtifactDraft> {
    using Result = kit::AgentResult<kit::ArtifactDraft>;
    if (actor.kind != kit::ActionParty::Kind::User || actor.principal.value != "local-user")
      co_return Result::Failure(denied);
    auto found = self->drafts_.find(id);
    auto draft = found == self->drafts_.end() ? nullptr : found->second.lock();
    if (!draft) co_return Result::Failure(expired);
    if (session != draft->session) co_return Result::Failure(denied);
    if (draft->ephemeral) {
      std::size_t used = 0;
      for (const auto& [key, item] : self->temporary_)
        if (key != id) used += item->image.EncodedBytes().size();
      if (used + draft->image.EncodedBytes().size() > 16 * 1024 * 1024)
        co_return Result::Failure({kit::ErrorCode::BudgetExceeded, "Temporary image limit reached."});
      self->temporary_.emplace(id, draft);
    } else {
      auto saved = co_await self->storage_.save(draft);
      if (!saved.Succeeded()) co_return Result::Failure(saved.Error());
    }
    co_return Result::Success({.id = id, .type = std::string(draft->image.MimeType()), .name = draft->name,
                               .storage_handle = id.value, .size_bytes = draft->image.EncodedBytes().size()});
  };
  store.open = [self](kit::ArtifactResolveRequest request) -> kit::Async<huxerui::AsyncInputStream> {
    using Result = kit::AgentResult<huxerui::AsyncInputStream>;
    auto item = co_await self->Load(std::move(request));
    if (!item.Succeeded()) co_return Result::Failure(item.Error());
    auto asset = huxerui::RawAsset::CopyBytes(item.Value().image.EncodedBytes());
    co_return Result::Success(co_await asset.OpenReadAsync());
  };
  store.preview = [self](kit::ArtifactResolveRequest request) -> kit::Async<kit::ArtifactPreview> {
    using Result = kit::AgentResult<kit::ArtifactPreview>;
    auto item = co_await self->Load(request);
    if (!item.Succeeded()) co_return Result::Failure(item.Error());
    // Concurrent callbacks for one message must not evict each other's images.
    auto& cache = self->previews_;
    std::erase_if(cache, [&](const Attachment& entry) { return entry.id == item.Value().id; });
    if (cache.size() >= MaxImages) cache.erase(cache.begin());
    cache.push_back(item.Value());
    auto& image = item.Value().image;
    co_return Result::Success({.artifact = request.artifact,
        .summary = std::to_string(image.PixelWidth()) + " × " + std::to_string(image.PixelHeight()),
        .type = std::string(image.MimeType()), .name = item.Value().name});
  };
  return store;
}
} // namespace ariamist
