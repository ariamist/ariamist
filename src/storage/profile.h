#pragma once

#include "config/providers.h"
#include "attachments.h"
#include "workspace/receipt.h"
#include <huxerui/agentkit/store.h>
#include <huxerui/file.h>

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
  std::function<huxerui::agentkit::Async<void>(ModelVersion)> publish;
  std::function<huxerui::agentkit::Async<void>(std::string)> remove_model;
  std::function<huxerui::agentkit::Async<void>(std::string, std::string, bool)> set;
  std::function<huxerui::agentkit::Async<void>(huxerui::agentkit::SessionId)> remember;
  std::function<huxerui::agentkit::Async<void>()> close;
};

huxerui::agentkit::Async<std::shared_ptr<Profile>> OpenProfileAsync(
    huxerui::File file, ModelVersion current);

} // namespace ariamist
