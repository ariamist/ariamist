#pragma once

#include <huxerui/agentkit/model.h>
#include <algorithm>

namespace ariamist {

// Keep the provider's hard limit intact. AgentKit compacts old tool output and
// history when an assembled request crosses this softer input budget.
inline void SetCompactionBudget(huxerui::agentkit::ModelContextLimits& limits) {
  constexpr std::uint64_t reference = 131072;
  const auto window = limits.context_window.value_or(reference);
  const auto output = limits.max_output_tokens.value_or(0);
  const auto room = output < window ? window - output : window;
  const auto budget = room - room / 10;
  limits.max_input_tokens = std::min(limits.max_input_tokens.value_or(budget), budget);
}

} // namespace ariamist
