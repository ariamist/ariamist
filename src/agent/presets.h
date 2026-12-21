#pragma once

#include <huxerui/agentkit/runtime.h>

namespace ariamist {

enum class PresetTools { None, Read, Edit };

struct Preset {
  std::string family;
  std::uint64_t version = 0;
  std::string name;
  std::string instructions;
  huxerui::agentkit::ModelId model;
  PresetTools tools = PresetTools::None;
  std::vector<huxerui::agentkit::AgentId> delegates;
  std::uint64_t turns = 12;
  std::uint64_t calls = 16;
  bool exchange = false;
  std::vector<huxerui::agentkit::AgentId> targets;

  // AgentKit keeps one active definition per ID. A distinct registration for
  // each edition retains the original delegate graph across restarts.
  huxerui::agentkit::AgentRef Ref() const {
    return {{"preset-" + family + "-v" + std::to_string(version)}, version};
  }
  std::string Label() const { return name + " · v" + std::to_string(version); }
};

} // namespace ariamist
