#pragma once

#include <huxerui/agentkit/artifact.h>
#include <huxerui/resource.h>
#include <map>
#include <vector>

namespace ariamist {

struct Attachment {
  huxerui::agentkit::ArtifactId id;
  huxerui::agentkit::SessionId session;
  std::string name;
  huxerui::ImageAsset image;
  bool ephemeral = false;
};

struct AttachmentStorage {
  std::function<huxerui::agentkit::Async<void>(std::shared_ptr<const Attachment>)> save;
  std::function<huxerui::agentkit::Async<Attachment>(std::string)> load;
};

class Attachments : public std::enable_shared_from_this<Attachments> {
public:
  explicit Attachments(AttachmentStorage storage) : storage_(std::move(storage)) {}
  static constexpr std::size_t MaxBytes = 2 * 1024 * 1024;
  static constexpr std::size_t MaxImages = 4;
  huxerui::agentkit::AgentResult<std::shared_ptr<const Attachment>> Stage(
      huxerui::agentkit::SessionId session, std::string name, huxerui::ImageAsset image, bool ephemeral = false);
  huxerui::agentkit::ArtifactStore Callbacks();
  std::optional<huxerui::ImageAsset> Preview(const huxerui::agentkit::SessionId& session,
      const huxerui::agentkit::ArtifactRef& ref) const;
  void Forget(const huxerui::agentkit::SessionId& session);
private:
  AttachmentStorage storage_;
  std::vector<Attachment> previews_;
  std::map<huxerui::agentkit::ArtifactId, std::shared_ptr<const Attachment>> temporary_;
  std::map<huxerui::agentkit::ArtifactId, std::weak_ptr<const Attachment>> drafts_;
  huxerui::agentkit::Async<Attachment> Load(huxerui::agentkit::ArtifactResolveRequest request);
};

} // namespace ariamist
