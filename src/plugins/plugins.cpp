#if ARIAMIST_HAS_PLUGINS
#include "plugins/plugins.h"

#include "plugins/contract.h"
#include "ui/workspace.h"

#include <exception>

namespace ariamist {
namespace hpk = huxerui::pluginkit;

namespace {
std::string Failure(const hpk::Error& error) {
  return error.what();
}

std::string Failure(const std::exception& error) {
  return error.what();
}

std::string RuntimeState(hpk::PluginRuntimeState state) {
  switch (state) {
    case hpk::PluginRuntimeState::Inactive: return "inactive";
    case hpk::PluginRuntimeState::Activating: return "activating";
    case hpk::PluginRuntimeState::Active: return "active";
    case hpk::PluginRuntimeState::Stopping: return "stopping";
    case hpk::PluginRuntimeState::Faulted: return "faulted";
  }
  return "unknown";
}
} // namespace

Plugins::Plugins(const huxerui::File& directory) {
  try {
    manager_ = std::make_shared<hpk::PluginManager>(
        directory, std::nullopt, huxerui::UseApplicationTaskScope());
    manager_->RegisterExtensionPoint(plugins::Prompts);
  } catch (const std::exception& error) {
    startup_error_ = Failure(error);
    manager_.reset();
  }
}

Plugins::~Plugins() = default;

huxerui::Task<void> Plugins::ApplyPendingChanges() {
  if (!manager_) co_return;
  try {
    (void)co_await manager_->ApplyPendingChanges();
  } catch (const std::exception&) {
    // Diagnostics remain visible in the plugin list; startup continues.
  }
}

std::vector<PluginRow> Plugins::List() const {
  std::vector<PluginRow> rows;
  if (!manager_) return rows;
  try {
    for (const auto& plugin : manager_->ListPlugins()) {
      PluginRow row;
      row.id = plugin.package.id;
      row.version = plugin.package.version;
      row.digest = plugin.package.digest;
      row.enabled = plugin.enabled;
      if (auto diagnostics = manager_->Diagnostics(plugin.package.id)) {
        row.state = RuntimeState(diagnostics->state);
        if (diagnostics->last_failure && diagnostics->last_failure->failure)
          row.error = diagnostics->last_failure->failure->message;
      }
      rows.push_back(std::move(row));
    }
  } catch (const std::exception&) {
    // A closed manager yields an empty list instead of breaking the settings page.
  }
  return rows;
}

std::vector<PluginPrompt> Plugins::Prompts() const {
  std::vector<PluginPrompt> prompts;
  if (!manager_) return prompts;
  try {
    for (const auto& candidate : manager_->ListExtensions(plugins::Prompts)) {
      try {
        auto handle = manager_->CreateExtension(plugins::Prompts, candidate);
        auto name = handle->Name();
        if (!name.empty()) prompts.push_back({candidate.PluginId(), std::move(name)});
      } catch (const std::exception&) {
        // One broken plugin must not hide healthy prompt contributions.
      }
    }
  } catch (const std::exception&) {}
  return prompts;
}

std::string Plugins::Prompt(const std::string& plugin_id) const {
  if (!manager_) return {};
  try {
    auto handle = manager_->CreateExtension(plugins::Prompts, plugin_id);
    return handle->Prompt();
  } catch (const std::exception&) {
    return {};
  }
}

huxerui::Task<PluginInspection> Plugins::Inspect(std::string directory) {
  PluginInspection result;
  if (!manager_) {
    result.error = startup_error_.empty() ? "Plugin manager is unavailable." : startup_error_;
    co_return result;
  }
  try {
    auto inspection = co_await manager_->InspectPackage(huxerui::File(directory));
    result.id = inspection.package.id;
    result.version = inspection.package.version;
    if (!inspection.approval) {
      result.error = inspection.verification ? inspection.verification->message : "Plugin package was not approved.";
      co_return result;
    }
    result.digest = inspection.approval->digest;
    result.ok = true;
  } catch (const std::exception& error) {
    result.error = Failure(error);
  }
  co_return result;
}

huxerui::Task<std::string> Plugins::Install(std::string directory, std::string digest) {
  if (!manager_) co_return startup_error_.empty() ? std::string("Plugin manager is unavailable.") : startup_error_;
  try {
    co_await manager_->InstallPackage(huxerui::File(directory), hpk::PackageApproval{.digest = std::move(digest)},
        {.mode = hpk::ExecutionMode::InProcess, .services = {}});
    co_return std::string{};
  } catch (const std::exception& error) {
    co_return Failure(error);
  }
}

huxerui::Task<std::string> Plugins::SetEnabled(std::string id, bool enabled) {
  if (!manager_) co_return startup_error_.empty() ? std::string("Plugin manager is unavailable.") : startup_error_;
  try {
    co_await manager_->SetEnabled(id, enabled);
    co_return std::string{};
  } catch (const std::exception& error) {
    co_return Failure(error);
  }
}

huxerui::Task<std::string> Plugins::Uninstall(std::string id) {
  if (!manager_) co_return startup_error_.empty() ? std::string("Plugin manager is unavailable.") : startup_error_;
  try {
    std::string digest;
    for (const auto& plugin : manager_->ListPlugins()) {
      if (plugin.package.id == id) {
        digest = plugin.package.digest;
        break;
      }
    }
    if (digest.empty()) co_return std::string("Plugin is not installed.");
    (void)co_await manager_->UninstallPackage(id, digest, hpk::PluginDataPolicy::Keep);
    co_return std::string{};
  } catch (const std::exception& error) {
    co_return Failure(error);
  }
}

void InstallPlugins(huxerui::ApplicationContext& context) {
  auto directory = huxerui::UseApplication().Directories().data_directory.Child("plugins");
  auto plugins = std::make_shared<Plugins>(directory);
  huxerui::UseService<Workspace>()->plugins = plugins;
  context.Provide(plugins);
  huxerui::UseApplicationTaskScope().Launch(plugins->ApplyPendingChanges());
}

} // namespace ariamist
#endif
