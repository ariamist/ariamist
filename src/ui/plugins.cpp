#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#include <string>
#include <vector>

#if ARIAMIST_HAS_PLUGINS
#include "plugins/plugins.h"
#endif

namespace ariamist {
using namespace huxerui;

[[huxerui::composable]]
View PluginsSection() {
#if ARIAMIST_HAS_PLUGINS
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  auto plugins = workspace->plugins;
  auto path = UseState(TextEditingValue{});
  auto inspection = UseState(PluginInspection{});
  auto error = UseState(std::string{});
  auto epoch = UseState(0);
  (void)epoch.Get();

  if (!plugins) {
    return SectionCard({
      SectionTitle(app::strings::plugins),
      Text(app::strings::plugins_none, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
    });
  }

  std::vector<View> rows;
  const auto installed = plugins->List();
  if (installed.empty()) {
    rows.push_back(Text(app::strings::plugins_none, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)));
  }
  for (const auto& row : installed) {
    rows.push_back(Row {
      Column {
        Text(StringVariant::Format(app::strings::plugin_package, row.id, row.version), TextRole::Label),
        Row {
          Badge(row.enabled ? app::strings::plugin_enabled : app::strings::plugin_disabled,
                row.enabled ? BadgeTone::Success : BadgeTone::Neutral),
          row.state.empty() ? View{} : Text(StringVariant(row.state), TextRole::Label)
              .With(Foreground(theme.colors.on_surface_variant)),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
        row.error.empty() ? View{} : Text(StringVariant(row.error), TextRole::Label)
            .LineLimit(2).Overflow(TextOverflow::Ellipsis).With(Foreground(theme.colors.error)),
      }.With(Grow(), Spacing(3.0F), CrossAlign(CrossAxisAlignment::Start)),
      SecondaryButton(row.enabled ? app::strings::plugin_disable : app::strings::plugin_enable,
          [tasks, plugins, id = row.id, enabled = row.enabled, error, epoch] {
            tasks.Launch([plugins, id, enabled, error, epoch]() -> Task<void> {
              auto failed = co_await plugins->SetEnabled(id, !enabled);
              if (!failed.empty()) error = failed;
              ++epoch;
            });
          }, true, "plugin-toggle-" + row.id),
      SecondaryButton(app::strings::plugin_uninstall,
          [tasks, plugins, id = row.id, error, epoch] {
            tasks.Launch([plugins, id, error, epoch]() -> Task<void> {
              auto failed = co_await plugins->Uninstall(id);
              if (!failed.empty()) error = failed;
              ++epoch;
            });
          }, true, "plugin-uninstall-" + row.id),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
  }

  return Column {
    SectionCard({
      SectionTitle(app::strings::plugins),
      Text(app::strings::plugins_desc, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      TextField(path).Variant(TextFieldVariant::Outlined).Label(app::strings::plugin_path)
          .OnChanged([path](const TextEditingValue& value) { path = value; })
          .Key("plugin-path"),
      Row {
        SecondaryButton(app::strings::plugin_inspect, [tasks, plugins, path, inspection, error] {
          tasks.Launch([plugins, path, inspection, error]() -> Task<void> {
            auto result = co_await plugins->Inspect(path->text);
            if (!result.ok) error = result.error;
            else error = {};
            inspection = std::move(result);
          });
        }, true, "plugin-inspect"),
        inspection->ok ? SecondaryButton(app::strings::plugin_install, [tasks, plugins, path, inspection, error, epoch] {
          tasks.Launch([plugins, path, inspection, error, epoch]() -> Task<void> {
            auto failed = co_await plugins->Install(path->text, inspection->digest);
            if (failed.empty()) {
              inspection = PluginInspection{};
              path = TextEditingValue{};
              error = {};
              ++epoch;
            } else error = failed;
          });
        }, true, "plugin-install") : View{},
        Spacer(),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
      inspection->ok
          ? Text(StringVariant::Format(app::strings::plugin_package, inspection->id, inspection->version), TextRole::Label)
                .With(Foreground(theme.colors.on_surface_variant))
          : View{},
      inspection->ok
          ? Text(StringVariant::Format(app::strings::plugin_digest, inspection->digest), TextRole::Label)
                .LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
                .With(Foreground(theme.colors.on_surface_variant), Tooltip(inspection->digest))
          : View{},
      error->empty() ? View{} : StatusBanner(BannerTone::Error, StringVariant(error.Get())),
    }),
    SectionCard(std::move(rows)),
  }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
#else
  return Column{}.With(Grow());
#endif
}

} // namespace ariamist
