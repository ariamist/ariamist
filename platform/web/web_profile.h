#pragma once
#include "storage/profile.h"

namespace ariamist {
huxerui::agentkit::Async<std::shared_ptr<Profile>> OpenWebProfileAsync(huxerui::File file, ModelVersion current);
}
