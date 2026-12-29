#pragma once

#include <huxerui/agentkit/runtime.h>

namespace ariamist {

huxerui::agentkit::HistoryCompaction CompactionPolicy(std::string_view preference);

} // namespace ariamist
