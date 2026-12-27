#pragma once

#include "config/providers.h"
#include "attachments.h"
#include "workspace/receipt.h"
#include <huxerui/agentkit/store.h>
#include <huxerui/file.h>
#include <set>

namespace ariamist {

struct Profile {
  FileJournal files;
  AttachmentStorage images;
  std::function<huxerui::agentkit::Async<void>(huxerui::agentkit::SessionId)> erase_receipts;
  std::shared_ptr<huxerui::agentkit::SessionStore> store;
  std::optional<huxerui::agentkit::SessionId> last;
  std::vector<ModelVersion> models;
  std::map<std::string, std::string> settings;
  std::map<std::string, std::string> preferences;
  std::function<huxerui::agentkit::Async<void>(std::string, std::string)> insert;
  std::function<huxerui::agentkit::Async<void>(std::vector<ModelVersion>, std::string, std::set<std::string>)> publish_models;
  huxerui::agentkit::Async<void> publish(ModelVersion model) {
    std::vector<ModelVersion> batch;
    batch.push_back(std::move(model));
    return publish_models(std::move(batch), {}, {});
  }
  std::function<huxerui::agentkit::Async<void>(std::string, std::string, bool)> set;
  std::function<huxerui::agentkit::Async<void>(huxerui::agentkit::SessionId)> remember;
  std::function<huxerui::agentkit::Async<void>()> close;
};

huxerui::agentkit::Async<std::shared_ptr<Profile>> OpenProfileAsync(
    huxerui::File file, ModelVersion current);

} // namespace ariamist
