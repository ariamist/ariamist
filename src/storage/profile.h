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
  // Persist the selected session, scoped preferences and any new effort binding together.
  struct Choice {
    std::string session;
    std::string model;
    std::map<std::string, std::string> settings;
  };
  std::function<huxerui::agentkit::Async<void>(std::vector<ModelVersion>, std::string, std::set<std::string>, Choice)> commit_models;
  huxerui::agentkit::Async<void> set_many(std::map<std::string, std::string> values) {
    return commit_models({}, {}, {}, Choice{.settings = std::move(values)});
  }
  huxerui::agentkit::Async<void> publish_models(std::vector<ModelVersion> models, std::string options,
                                                std::set<std::string> removed) {
    return commit_models(std::move(models), std::move(options), std::move(removed), {});
  }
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
