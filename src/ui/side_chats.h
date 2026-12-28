#pragma once

#include <huxerui/agentkit/chat.h>
#include <huxerui/huxerui.h>
#include <map>
#include <memory>
#include <string>

namespace ariamist {

// Ephemeral conversations are scoped to the owning chat and tab, not the
// lifetime of the visible panel. Never serialize these handles or drafts.
struct SideChats {
  struct Entry {
    huxerui::State<std::shared_ptr<huxerui::agentkit::Conversation>> chat{std::shared_ptr<huxerui::agentkit::Conversation>{}};
    huxerui::State<huxerui::agentkit::UserRunOptions> options{huxerui::agentkit::UserRunOptions{}};
    huxerui::State<huxerui::TextEditingValue> draft{huxerui::TextEditingValue{}};
  };
  std::map<std::pair<std::string, std::uint64_t>, Entry> entries;
};

} // namespace ariamist
