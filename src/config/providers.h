#pragma once

#include <huxerui/agentkit/model.h>

namespace ariamist {

struct ModelVersion {
  huxerui::agentkit::ModelProviderRef ref;
  huxerui::agentkit::ModelEndpoint endpoint;
  std::string credential_ref;
  bool image_input = false;
  std::string reasoning_effort;
  // Zero leaves the corresponding provider default in effect.
  std::uint32_t context_window = 0;
  std::uint32_t max_output_tokens = 0;
};

using TokenSource = std::function<huxerui::agentkit::Async<std::string>()>;
struct Credentials {
  std::function<huxerui::agentkit::Async<std::string>(std::string)> read;
  std::function<huxerui::Task<bool>(std::string, std::string)> save;
  std::function<huxerui::Task<bool>(std::string)> erase;
};

struct ConnectionReport {
  huxerui::agentkit::ModelCapabilities capabilities;
  std::size_t chunks = 0;
};

Credentials SystemCredentials();
huxerui::agentkit::Async<ConnectionReport> ProbeAsync(ModelVersion model, std::string token, std::stop_token stop);
huxerui::agentkit::AgentResult<huxerui::agentkit::ModelRegistration> BuildProvider(
    const ModelVersion& model, TokenSource token);

} // namespace ariamist
