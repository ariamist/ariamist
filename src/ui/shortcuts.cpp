#include "ui/design.h"
#include "ui/workspace.h"

#include <app_resources.h>
#include <algorithm>
#include <array>
#include <sstream>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

namespace {

enum Action { NewChat, Search, Left, Right, Focus, Settings, Shortcuts, Effort, Count };
using Bindings = std::array<std::string, Count>;
const Bindings defaults{"N", "K", "B", "Shift+B", "L", ",", "Shift+K", "T"};

std::array<StringResource, Count> Labels() {
  return {app::strings::new_chat, app::strings::search_dialog_title, app::strings::shortcut_left,
          app::strings::shortcut_right, app::strings::shortcut_focus, app::strings::settings,
          app::strings::settings_shortcuts, app::strings::effort_title};
}

#if defined(__APPLE__)
constexpr KeyModifiers primary{.meta = true};
constexpr auto prefix = "⌘";
#else
constexpr KeyModifiers primary{.control = true};
constexpr auto prefix = "Ctrl+";
#endif

Key BindingKey(std::string_view name) {
  if (name.starts_with("Shift+")) name.remove_prefix(6);
  if (name == ",") return Key::Comma;
  if (name.size() != 1 || name.front() < 'A' || name.front() > 'Z') return Key::Unknown;
  return static_cast<Key>(static_cast<int>(Key::A) + (name.front() - 'A'));
}

Bindings LoadBindings(const std::string& saved) {
  std::istringstream input(saved);
  Bindings bindings;
  for (auto it = bindings.begin(); it != bindings.end(); ++it) {
    if (!(input >> *it)) {
      // Profiles saved before the effort action have seven bindings. Keep any existing use of Ctrl+T.
      if (it != bindings.begin() + Effort) return defaults;
      *it = std::find(bindings.begin(), it, defaults[Effort]) == it ? defaults[Effort] : "-";
    }
    if (*it == "-") continue;
    if (BindingKey(*it) == Key::Unknown || std::find(bindings.begin(), it, *it) != it) return defaults;
  }
  return bindings;
}

[[huxerui::composable]]
View Recorder(int index, Bindings bindings, State<bool> conflict) {
  const auto state = UseService<AgentAppState>();
  auto recording = UseState(false);
  auto focus = UseViewHandle();
  const auto& binding = bindings[index];
  auto label = recording.Get() ? StringVariant(app::strings::shortcut_record) :
      binding == "-" ? StringVariant(app::strings::shortcut_off) : StringVariant(prefix + binding);
  const auto& theme = UseTheme();
  auto button = UseEnvironment<ButtonStyle>();
  button.minimum_width = 112.0F;
  button.normal.background = recording.Get() ? theme.colors.primary_container : theme.colors.surface_container_low;
  button.label_style.foreground = recording.Get() ? theme.colors.on_primary_container : theme.colors.on_surface;
  return ProvideEnvironment(std::move(button), Button(std::move(label)).OnClick([=] {
        conflict = false;
        recording = focus.RequestFocus(true);
      }).With(focus, Enabled{!state->busy}).Key("shortcut-" + std::to_string(index))
      .On<ViewEvents::FocusChanged>([=](bool focused) {
        if (!focused) recording = false;
      })
      .On<ViewEvents::KeyIntercept>([=](const KeyEvent& event) {
        if (!recording.Get() || event.type != KeyEventType::Down || event.key == Key::Tab) return false;
        if (event.repeat) return true;
        conflict = false;
        if (event.key == Key::Escape) {
          recording = false;
          return true;
        }
        std::string next = "-";
        if (event.key != Key::Backspace && event.key != Key::Delete) {
          auto mods = event.modifiers;
          mods.shift = false;
          if (mods != primary) return true;
          next = event.modifiers.shift ? "Shift+" : "";
          if (event.key == Key::Comma) next += ',';
          else if (event.key >= Key::A && event.key <= Key::Z)
            next += static_cast<char>('A' + static_cast<int>(event.key) - static_cast<int>(Key::A));
          else return true;
          if (next != bindings[index] && std::ranges::find(bindings, next) != bindings.end()) {
            conflict = true;
            return true;
          }
        }
        recording = false;
        std::string saved;
        for (int i = 0; i < Count; ++i) {
          if (i) saved += ' ';
          saved += i == index ? next : bindings[i];
        }
        state->SetPreference("shortcuts", saved);
        return true;
      }));
}

} // namespace

std::string EffortShortcut(const std::string& saved) {
  const auto binding = LoadBindings(saved)[Effort];
  return binding == "-" ? std::string{} : prefix + binding;
}

[[huxerui::composable]]
View ShortcutSettings() {
  const auto state = UseService<AgentAppState>();
  const auto bindings = LoadBindings(state->Preference("shortcuts"));
  const auto labels = Labels();
  auto conflict = UseState(false);
  std::vector<View> rows;
  for (int i = 0; i < Count; ++i) rows.push_back(SettingRow(labels[i], Recorder(i, bindings, conflict)));
  return Column {
    Text(conflict.Get() ? app::strings::shortcut_conflict : app::strings::shortcut_hint, TextRole::Label)
        .With(Foreground(conflict.Get() ? UseTheme().colors.error : UseTheme().colors.on_surface_variant))
        .Key(conflict.Get() ? "shortcut-conflict" : "shortcut-hint"),
    SettingsList(std::move(rows)),
    Row {
      SecondaryButton(app::strings::shortcut_reset, [=] {
        conflict = false;
        state->SetPreference("shortcuts", "");
      }, !state->busy && bindings != defaults, "shortcut-reset"),
    },
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

std::vector<MenuEntry> WorkspaceCommands(DialogHandle dialogs, bool compact, std::function<void(CompactPane)> toggle) {
  const auto window = UseWindow();
  const auto state = UseService<AgentAppState>();
  const auto workspace = UseService<Workspace>();
  const auto bindings = LoadBindings(state->Preference("shortcuts"));
  static const std::array<ImageResource, Count> icons{
    app::images::ic_side_chat, app::images::ic_search, app::images::ic_sidebar,
    app::images::ic_sidebar_right, app::images::ic_edit, app::images::ic_settings,
    app::images::ic_keyboard, app::images::ic_skill,
  };
  const auto labels = Labels();
  const auto run = [=](int action) {
    if (state->phase.Get() != Phase::Ready) return false;
    switch (action) {
      case NewChat:
        if (state->busy) return false;
        workspace->LeaveProvider([workspace, state] {
          workspace->ReturnToChat();
          state->NewChat();
        });
        break;
      case Search:
        dialogs.Show(SearchDialog);
        break;
      case Left:
      case Right: {
        if (workspace->show_settings.Get() || (action == Right && workspace->show_cloud.Get())) return false;
        const auto pane = action == Left ? CompactPane::Sessions : CompactPane::Tools;
        if (compact) {
          workspace->compact_pane = workspace->compact_pane.Get() == pane ? CompactPane::Chat : pane;
        } else {
          toggle(pane);
        }
        break;
      }
      case Effort:
        return !workspace->show_settings.Get() && !workspace->show_cloud.Get() && CycleEffort(*state);
      case Focus:
        if (workspace->show_settings.Get() || workspace->show_cloud.Get() || !workspace->composer_focus) return false;
        return workspace->composer_focus->RequestFocus(true);
      case Settings:
      case Shortcuts:
        workspace->LeaveProvider([workspace, action] {
          workspace->compact_pane = CompactPane::Chat;
          workspace->settings_section = action == Settings ? kGeneral : kShortcuts;
          workspace->show_settings = true;
        });
        break;
    }
    return true;
  };
  std::vector<MenuEntry> entries;
  for (int i = 0; i < Count; ++i) {
    if (bindings[i] != "-") {
      auto modifiers = primary;
      modifiers.shift = bindings[i].starts_with("Shift+");
      window.OnShortcut(BindingKey(bindings[i]), modifiers, [run, i] { return run(i); }, i, compact);
    }
    if (i == Effort) continue;
    if (workspace->show_settings.Get() && (i == Left || i == Right || i == Focus)) continue;
    if (workspace->show_cloud.Get() && (i == Right || i == Focus)) continue;
    if (i == Settings) entries.emplace_back(MenuSection{});
    entries.emplace_back(MenuItem(icons[i], labels[i], [run, i] { run(i); }));
  }
  return entries;
}

} // namespace ariamist
