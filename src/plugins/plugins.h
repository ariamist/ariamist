#pragma once

#include <huxerui/app.h>
#include <huxerui/pluginkit.h>

#include <memory>
#include <string>
#include <vector>

namespace ariamist {

struct PluginPrompt {
  std::string plugin_id;
  std::string name;
};

struct PluginRow {
  std::string id;
  std::string version;
  std::string digest;
  bool enabled = false;
  std::string state;
  std::string error;
};

struct PluginInspection {
  bool ok = false;
  std::string id;
  std::string version;
  std::string digest;
  std::string error;
};

/// Application-scoped plugin catalog backed by Lib-PluginKit. In-process packages
/// share the host HuxerUI runtime; all methods run on the application thread.
class Plugins final {
public:
  explicit Plugins(const huxerui::File& directory);
  ~Plugins();

  std::vector<PluginRow> List() const;
  std::vector<PluginPrompt> Prompts() const;
  std::string Prompt(const std::string& plugin_id) const;
  huxerui::Task<PluginInspection> Inspect(std::string directory);
  huxerui::Task<std::string> Install(std::string directory, std::string digest);
  huxerui::Task<std::string> SetEnabled(std::string id, bool enabled);
  huxerui::Task<std::string> Uninstall(std::string id);

  huxerui::Task<void> ApplyPendingChanges();

private:
  std::shared_ptr<huxerui::pluginkit::PluginManager> manager_;
  std::string startup_error_;
};

/// Installs the plugin service after InstallShell has provided Workspace.
void InstallPlugins(huxerui::ApplicationContext& context);

} // namespace ariamist
