#pragma once

#include <huxerui/agentkit/model.h>

namespace ariamist {

/// Deterministic, offline provider for first launch and regression tests.
huxerui::agentkit::ModelRegistration EchoModel();

/// Load the process-only configuration, falling back to Echo if incomplete.
huxerui::agentkit::AgentResult<huxerui::agentkit::ModelRegistration> EnvironmentModel();

/// An old endpoint never receives credentials intended for a new one.
huxerui::agentkit::AgentResult<huxerui::agentkit::ModelRegistration> RestoreEnvironmentModel(
    huxerui::agentkit::ModelProviderRef ref, const huxerui::agentkit::ModelEndpoint& endpoint);

} // namespace ariamist
