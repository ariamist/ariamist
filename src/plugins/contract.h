#pragma once

#include <huxerui/pluginkit/contract.h>

#include <string>

namespace ariamist::plugins {

/// In-process extension point for prompt shortcuts contributed by plugins.
class PromptProvider {
public:
  virtual ~PromptProvider() = default;

  /// Display name shown in the composer add menu.
  virtual std::string Name() const = 0;
  /// Prompt text inserted into the composer draft.
  virtual std::string Prompt() const = 0;
};

inline constexpr huxerui::pluginkit::ExtensionPoint<PromptProvider> Prompts{"ariamist.prompts"};

} // namespace ariamist::plugins

namespace huxerui::pluginkit {

template <>
struct Contract<ariamist::plugins::PromptProvider> {
  static constexpr ContractInfo Info{"ariamist.prompt-provider", 1,
      "55157bbd6d559968859f27fe9fc6c6abe884028a9fc2cb1d9d9986bf0b14ca43"};
};

} // namespace huxerui::pluginkit
