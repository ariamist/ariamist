#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"
#include "ui/preview.h"

#include <huxerui/codeeditor.h>
#include <huxerui/markdown.h>
#include <huxerui/terminal.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {

struct TerminalState {
  std::optional<terminal::TerminalSession> session;
  std::string error;
};

enum class ConnectionKind { Ssh, Wsl };

struct Connection {
  std::string id;
  std::string name;
  std::string host;
  std::string user;
  std::string distro;
  int port = 22;
  ConnectionKind kind = ConnectionKind::Ssh;
  bool operator==(const Connection&) const = default;
};

bool ConnectionSupported() {
#if ARIAMIST_DESKTOP
  return true;
#else
  return false;
#endif
}

bool WslAvailable() {
#if defined(_WIN32)
  return true;
#else
  return false;
#endif
}

bool ValidConnection(const Connection& item) {
  auto valid = [](const std::string& value, std::string_view alphabet) {
    return !value.empty() && value.size() <= 255 && value.front() != '-' &&
           value.find_first_not_of(alphabet) == std::string::npos;
  };
  constexpr std::string_view names = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
  if (item.kind == ConnectionKind::Wsl) return valid(item.distro, std::string(names) + " ");
  return item.port > 0 && item.port <= 65535 && valid(item.host, std::string(names) + ":") &&
         (item.user.empty() || valid(item.user, names));
}

std::string ConnectionLabel(const Connection& connection) {
  if (!connection.name.empty()) return connection.name;
  if (connection.kind == ConnectionKind::Wsl) return connection.distro.empty() ? "WSL" : connection.distro;
  return connection.host;
}

std::vector<Connection> LoadConnections(const AgentAppState& state) {
  std::vector<Connection> result;
  auto raw = state.Preference("connections");
  if (raw.empty()) return result;
  try {
    auto json = nlohmann::json::parse(raw);
    if (!json.is_array()) return result;
    for (const auto& item : json) {
      if (!item.is_object()) continue;
      Connection connection;
      connection.id = item.value("id", std::string{});
      connection.name = item.value("name", std::string{});
      connection.host = item.value("host", std::string{});
      connection.user = item.value("user", std::string{});
      connection.distro = item.value("distro", std::string{});
      connection.port = item.value("port", 22);
      connection.kind = item.value("kind", std::string{"ssh"}) == "wsl" ? ConnectionKind::Wsl : ConnectionKind::Ssh;
      if (!connection.id.empty()) result.push_back(std::move(connection));
    }
  } catch (const nlohmann::json::exception&) {
    result.clear();
  }
  return result;
}

void SaveConnections(AgentAppState& state, const std::vector<Connection>& connections) {
  nlohmann::json json = nlohmann::json::array();
  for (const auto& connection : connections) {
    json.push_back({
        {"id", connection.id},
        {"name", connection.name},
        {"host", connection.host},
        {"user", connection.user},
        {"distro", connection.distro},
        {"port", connection.port},
        {"kind", connection.kind == ConnectionKind::Wsl ? "wsl" : "ssh"},
    });
  }
  state.SetPreference("connections", json.dump());
}

std::string Join(const std::string& directory, const std::string& name) {
  return directory.empty() ? name : directory + "/" + name;
}

} // namespace

[[huxerui::composable]]
View ConnectionDialog(DialogContext dialog, Connection initial) {
  auto state = UseService<AgentAppState>();
  auto name = UseState(TextEditingValue::FromText(initial.name));
  auto host = UseState(TextEditingValue::FromText(initial.host));
  auto user = UseState(TextEditingValue::FromText(initial.user));
  auto port = UseState(TextEditingValue::FromText(std::to_string(initial.port)));
  auto distro = UseState(TextEditingValue::FromText(initial.distro));
  auto invalid = UseState(false);
  const bool ssh = initial.kind == ConnectionKind::Ssh;
  auto save = [=] {
    if (state->busy) return;
    auto connection = initial;
    connection.name = name->text;
    if (ssh) {
      connection.host = host->text;
      connection.user = user->text;
      const auto& value = port->text;
      const auto end = value.data() + value.size();
      auto parsed = std::from_chars(value.data(), end, connection.port);
      if (parsed.ec != std::errc{} || parsed.ptr != end) connection.port = 0;
    } else {
      connection.distro = distro->text;
    }
    if (!ValidConnection(connection)) {
      invalid = true;
      return;
    }
    auto list = LoadConnections(*state);
    if (initial.id.empty()) {
      connection.id = "c" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
      list.push_back(std::move(connection));
    } else {
      auto found = std::ranges::find(list, initial.id, &Connection::id);
      if (found == list.end()) return;
      *found = std::move(connection);
    }
    SaveConnections(*state, list);
    dialog.Dismiss();
  };
  auto field = [](State<TextEditingValue> value, StringResource label, std::string key) -> View {
    return TextField(value).Variant(TextFieldVariant::Outlined).Label(label)
        .OnChanged([value](const TextEditingValue& next) { value = next; }).Key(std::move(key));
  };
  return DialogFrame(DialogSize::Standard, {
    DialogHeader(ssh ? app::strings::connection_ssh : app::strings::connection_wsl),
    field(name, app::strings::connection_name, "connection-name"),
    ssh ? field(host, app::strings::connection_host, "connection-host")
        : field(distro, app::strings::connection_distro, "connection-distro"),
    ssh ? field(user, app::strings::connection_user, "connection-user") : View{},
    ssh ? field(port, app::strings::connection_port, "connection-port") : View{},
    invalid ? StatusBanner(BannerTone::Error, app::strings::connection_invalid, "connection-invalid") : View{},
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::save).OnClick(save).With(Enabled{!state->busy}).Key("connection-add"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View TerminalConnections(ConnectionKind kind) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto dialogs = UseDialog();
  const bool compact = UseCompactWorkspace();
  const bool ssh = kind == ConnectionKind::Ssh;
  const bool available = ConnectionSupported() && (ssh || WslAvailable());
  const auto& theme = UseTheme();
  auto edit = [dialogs](Connection connection) {
    dialogs.Show([connection](DialogContext dialog) { return ConnectionDialog(dialog, connection); });
  };
  std::vector<View> rows{
    SettingRow(ssh ? app::strings::connection_ssh : app::strings::connection_wsl,
        available ? CompactPillButton(app::strings::connection_add, [edit, kind] {
          edit(Connection{.kind = kind});
        }, app::images::ic_plus, false, !state->busy, ssh ? "connection-add-ssh" : "connection-add-wsl") : View{},
        ssh ? app::strings::connection_ssh_hint : app::strings::connection_wsl_hint),
  };
  for (const auto& item : LoadConnections(*state)) {
    if (item.kind != kind) continue;
    const auto target = ssh ? (item.user.empty() ? "" : item.user + "@") + item.host + ":" +
                                  std::to_string(item.port) : item.distro;
    const auto label = ConnectionLabel(item);
    rows.push_back(Row {
      Icon(app::images::ic_terminal, 16.0F, theme.colors.on_surface_variant),
      Column {
        Text(label, TextRole::Body).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Tooltip(label)),
        target == label ? View{} : View(Text(target, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
            .With(Foreground(theme.colors.on_surface_variant), Tooltip(target))),
      }.With(Grow(), Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch)),
      ActionIcon(app::images::ic_edit, app::strings::edit, [edit, item] { edit(item); },
                 false, !state->busy, "connection-edit-" + item.id),
      ActionIcon(app::images::ic_trash, app::strings::connection_remove, [state, id = item.id] {
        auto list = LoadConnections(*state);
        std::erase_if(list, [&](const Connection& entry) { return entry.id == id; });
        SaveConnections(*state, list);
      }, false, !state->busy, "connection-remove-" + item.id),
      CompactPillButton(app::strings::connection_open, [workspace, state, compact, id = item.id] {
        auto pane = workspace->Pane(*state);
        const auto tab = workspace->next_right_tab_id++;
        pane->tabs.Update([&](auto& tabs) { tabs.push_back({tab, RightTabKind::Terminal, id}); });
        pane->active = tab;
        workspace->ReturnToChat();
        if (compact) workspace->compact_pane = CompactPane::Tools;
        else pane->shown = true;
      }, {}, true, available && !state->busy && ValidConnection(item), "connection-open-" + item.id),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)).Key("connection-row-" + item.id));
  }
  return Column(std::move(rows)).With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View ConnectionSettings() {
  return SettingsList({
#if ARIAMIST_DESKTOP
    TerminalConnections(ConnectionKind::Ssh),
    TerminalConnections(ConnectionKind::Wsl),
#endif
    DeviceConnections(),
  }).Key("connection-settings");
}

[[huxerui::composable]]
View TerminalPanel(std::string initial) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto workspace = UseService<Workspace>();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  auto holder = UseState(std::shared_ptr<TerminalState>{});
  auto selected_connection = UseState(initial);
  const auto& theme = UseTheme();
  auto folder = state->Folder();
  const auto root = folder && folder->granted ? folder->path : std::string{};
  const auto connections = LoadConnections(*state);
  const auto selected_id = selected_connection.Get();
  std::optional<Connection> connection;
  for (const auto& item : connections)
    if (item.id == selected_id) connection = item;
  std::string connection_key = selected_id;
  if (connection) {
    connection_key += "|" + connection->host + "|" + connection->user + "|" +
                      std::to_string(connection->port) + "|" + connection->distro;
  }

  const auto invalid = UseString(app::strings::connection_invalid);
  Lifecycle([tasks, holder, root, connection, selected_id, invalid] {
    if (!selected_id.empty() && (!connection || !ValidConnection(*connection) ||
        (connection->kind == ConnectionKind::Wsl && !WslAvailable()))) {
      holder = std::make_shared<TerminalState>(TerminalState{.error = invalid});
      return std::function<void()>{[] {}};
    }
    auto current = std::make_shared<TerminalState>();
    // Publish the new pointer only when the session or its error is ready.
    holder = nullptr;
    auto worker = tasks.Launch([current, holder, root, connection]() -> Task<void> {
#if ARIAMIST_DESKTOP
      terminal::TerminalShellOptions shell;
      if (connection) {
        if (connection->kind == ConnectionKind::Wsl) {
          shell.executable = "wsl.exe";
          if (!connection->distro.empty()) shell.arguments = {"-d", connection->distro};
        } else {
          shell.executable = "ssh";
          shell.arguments = {"-t", "-p", std::to_string(connection->port), "--"};
          shell.arguments.push_back(connection->user.empty() ? connection->host
                                                              : connection->user + "@" + connection->host);
        }
      } else {
#if defined(_WIN32)
        const char* environment = std::getenv("ComSpec");
        shell.executable = environment && *environment ? environment : "cmd.exe";
#else
        const char* environment = std::getenv("SHELL");
        shell.executable = environment && *environment ? environment : "/bin/sh";
#endif
        if (!root.empty()) shell.working_directory = std::filesystem::path(root);
      }
      auto opened = co_await terminal::OpenShellAsync(std::move(shell));
#else
      auto opened = terminal::CreateCommandSession({});
#endif
      if (opened.Succeeded()) current->session = std::move(opened).Value();
      else current->error = opened.Error().message;
      holder = current;
      co_return;
    });
    return std::function<void()>{[tasks, worker, current] {
      worker.Cancel();
      if (current->session) {
        auto session = *current->session;
        tasks.Launch([session]() -> Task<void> { (void)co_await session.CloseAsync(); });
      }
    }};
  }, root, connection_key);

  View toolbar;
  if (ConnectionSupported()) {
    std::string current_label = connection ? ConnectionLabel(*connection) : std::string{};
    StringVariant label = current_label.empty() ? StringVariant(app::strings::connection_local)
                                                : StringVariant(current_label);
    auto open_menu = [=] {
      std::vector<CheckPopupEntry> items;
      items.push_back({
          .icon = app::images::ic_terminal, .label = app::strings::connection_local,
          .checked = selected_id.empty(),
          .on_click = [selected_connection] { selected_connection = std::string{}; },
      });
      if (!connections.empty()) items.push_back({.kind = CheckPopupEntry::Kind::Section});
      for (const auto& item : connections) {
        if (!ValidConnection(item) || (item.kind == ConnectionKind::Wsl && !WslAvailable())) continue;
        items.push_back({
            .icon = app::images::ic_plug, .label = StringVariant(ConnectionLabel(item)),
            .checked = selected_id == item.id,
            .on_click = [selected_connection, id = item.id] { selected_connection = id; },
        });
      }
      items.push_back({.kind = CheckPopupEntry::Kind::Section});
      items.push_back({
          .icon = app::images::ic_settings, .label = app::strings::connection_manage,
          .on_click = [workspace] {
            workspace->settings_section = kConnections;
            workspace->show_settings = true;
          },
      });
      ShowCheckPopup(popup, anchor, std::move(items), {.placement = {AnchorSide::Above, AnchorAlignment::Start}});
    };
    toolbar = Column {
      Row {
        Row {
          Icon(app::images::ic_plug, 12.0F, theme.colors.on_surface_variant),
          Text(label, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis),
          Icon(app::images::ic_chevron_down, 9.0F, theme.colors.on_surface_variant),
        }.With(anchor, Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
               Padding(EdgeInsets::Symmetric(6.0F, 3.0F)),
               Background(theme.colors.surface_container), Border{theme.colors.outline, 1.0F},
               CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small))
            .OnClick(std::move(open_menu)).Key("terminal-connection"),
        Spacer(),
      }.With(Padding(EdgeInsets::Symmetric(8.0F, 5.0F)), CrossAlign(CrossAxisAlignment::Center)),
      Divider(),
    }.With(CrossAlign(CrossAxisAlignment::Stretch));
  }

  const auto current = holder.Get();
  View body;
  if (!current || (!current->session && current->error.empty())) {
    body = Column {
      Row {
        ProgressCircle().With(Frame{.width = 14.0F, .height = 14.0F}),
        Text(app::strings::starting, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(16.0F), Grow());
  } else if (!current->error.empty()) {
    body = Column {
      StatusBanner(BannerTone::Error, StringVariant(current->error)),
    }.With(Padding(12.0F), CrossAlign(CrossAxisAlignment::Stretch), Grow());
  } else {
    auto session = *current->session;
    body = Column {
      terminal::Terminal(std::move(session)).With(Grow(1.0F)),
    }.With(CrossAlign(CrossAxisAlignment::Stretch), Grow(1.0F));
  }
  return Column {
    std::move(toolbar),
    BackgroundCommandsPanel().Key("jobs/" + state->active->value),
    std::move(body).With(Grow(1.0F)),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Grow(1.0F));
}

[[huxerui::composable]]
View FilesPanel(std::string initial) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  const auto files_label = UseString(app::strings::files_tab);
  const auto files_failed = UseString(app::strings::files_failed);
  const auto files_unreadable = UseString(app::strings::files_unreadable);
  auto editor = codeeditor::UseCodeEditor();
  const auto slash = initial.rfind('/');
  auto relative = UseState(slash == initial.npos ? std::string{} : initial.substr(0, slash));
  auto open = UseState(initial);
  auto entries = UseState(std::vector<FileEntry>{});
  auto content = UseState(std::shared_ptr<const FileContent>{});
  auto source = UseState(false);
  auto loading = UseState(false);
  auto error = UseState(std::string{});
  auto epoch = UseState(0);

  auto folder = state->Folder();
  const auto root = folder && folder->granted ? folder->path : std::string{};
  const auto session_key = folder ? folder->session.value : std::string{};
  const auto relative_path = relative.Get();
  const auto open_path = open.Get();

  Lifecycle([state, tasks, relative_path, open_path, root, session_key, entries, content, loading, error, source] {
    source = false;
    content = nullptr;
    entries = std::vector<FileEntry>{};
    if (root.empty()) return std::function<void()>{[] {}};
    loading = true;
    error = {};
    auto worker = tasks.Launch([state, relative_path, open_path, root, session_key, entries, content, loading, error]() -> Task<void> {
      if (!open_path.empty()) {
        auto read = co_await state->ReadFileAsync(open_path);
        if (read.Succeeded()) {
          content = std::make_shared<FileContent>(FileContent{
              FileFormat(open_path), std::move(read).Value(), open_path, session_key, root});
        } else error = read.Error().message;
      } else {
        auto list = co_await state->ListFilesAsync(relative_path);
        if (list.Succeeded()) entries = std::move(list).Value();
        else error = list.Error().message;
      }
      loading = false;
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, root, session_key, relative_path, open_path, epoch.Get());

  if (root.empty()) {
    return Column {
      Text(app::strings::files_need_grant, TextRole::Label)
          .With(Foreground(theme.colors.on_surface_variant)),
    }.With(Padding(12.0F), CrossAlign(CrossAxisAlignment::Stretch), Grow());
  }

  auto go_up = [relative, open] {
    if (!open.Get().empty()) {
      open = std::string{};
      return;
    }
    const auto current = relative.Get();
    const auto slash = current.rfind('/');
    relative = slash == std::string::npos ? std::string{} : current.substr(0, slash);
  };

  View title = open_path.empty()
      ? View(Text(relative_path.empty() ? files_label : StringVariant(relative_path), TextRole::Label)
                 .LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
                 .With(Grow(), Foreground(theme.colors.on_surface)))
      : View(Text(open_path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis)
                 .With(Grow(), Foreground(theme.colors.on_surface)));
  const bool can_go_up = !open_path.empty() || !relative_path.empty();
  const auto view = content.Get();
  const bool ready = view && view->path == open_path && view->session == session_key && view->root == root;
  View toggle;
  if (ready && view->format.HasSource()) {
    toggle = CompactPillButton(source.Get() ? app::strings::files_preview : app::strings::files_source,
        [source] { source = !source.Get(); }, {}, false, true, "files-toggle-source");
  }

  View body;
  if (FileFormat(open_path).kind == PreviewKind::LegacyOffice) {
    body = Text(app::strings::files_legacy_office, TextRole::Label).With(Padding(12.0F));
  } else if (loading.Get()) {
    body = Column {
      Row {
        ProgressCircle().With(Frame{.width = 14.0F, .height = 14.0F}),
        Text(app::strings::starting, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)),
      }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Padding(16.0F), Grow());
  } else if (!error.Get().empty()) {
    body = Column {
      StatusBanner(BannerTone::Error, open_path.empty() ? StringVariant(files_failed) : StringVariant(files_unreadable)),
    }.With(Padding(10.0F), CrossAlign(CrossAxisAlignment::Stretch));
  } else if (open_path.empty()) {
    std::vector<View> rows;
    rows.reserve(entries.Get().size() + 1);
    if (!relative_path.empty()) {
      rows.push_back(Row {
        Icon(app::images::ic_arrow_left, 13.0F, theme.colors.on_surface_variant),
        Text(app::strings::files_up, TextRole::Label).With(Grow(), Foreground(theme.colors.on_surface_variant)),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(8.0F, 6.0F)), CornerRadius(theme.shapes.small),
             SurfaceHover(theme, theme.shapes.small))
          .OnClick(go_up).Key("file-entry-up"));
    }
    for (const auto& entry : entries.Get()) {
      const auto name = entry.name;
      const bool directory = entry.directory;
      rows.push_back(Row {
        Icon(directory ? app::images::ic_folder : app::images::ic_file_text, 13.0F,
             directory ? theme.colors.primary : theme.colors.on_surface_variant),
        Text(name, TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
            .With(Grow(), Foreground(theme.colors.on_surface)),
      }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(8.0F, 6.0F)), CornerRadius(theme.shapes.small),
             SurfaceHover(theme, theme.shapes.small))
          .OnClick([relative, open, name, directory] {
            const auto path = Join(relative.Get(), name);
            if (directory) {
              relative = path;
              open = std::string{};
            } else {
              open = path;
            }
          }).Key("file-entry-" + name));
    }
    if (entries.Get().empty()) {
      rows.push_back(Text(app::strings::files_empty, TextRole::Label)
          .With(Padding(10.0F), Foreground(theme.colors.on_surface_variant)));
    }
    body = ScrollView {
      Column(std::move(rows)).With(Spacing(1.0F), Padding(6.0F), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(ScrollBar(), Grow(1.0F));
  } else if (ready) {
    if (view->format.kind == PreviewKind::Markdown) {
      body = ScrollView {
        Column {
          markdown::Markdown(view->bytes),
        }.With(Padding(10.0F), CrossAlign(CrossAxisAlignment::Stretch)),
      }.With(ScrollBar(), Grow(1.0F));
    } else if (view->format.kind != PreviewKind::Text && !source.Get()) {
      body = PreviewPane(view);
    } else {
      codeeditor::EditorOptions options;
      options.document = view->bytes;
      options.settings = codeeditor::EditorSettings{};
      options.settings.read_only = true;
      options.theme = codeeditor::EditorTheme::FromThemeSpec(theme);
      body = Column {
        codeeditor::CodeEditor(editor, std::move(options)).With(Grow(1.0F)).Key("file-editor"),
      }.With(CrossAlign(CrossAxisAlignment::Stretch), Grow(1.0F));
    }
  } else {
    body = View(Spacer());
  }

  return Column {
    Row {
      ActionIcon(app::images::ic_arrow_left, app::strings::files_back, go_up,
                 false, can_go_up, "files-back", 24.0F),
      std::move(title),
#if ARIAMIST_DESKTOP
      OfficeAction(relative_path, open_path, open, epoch),
#endif
      std::move(toggle),
      ActionIcon(app::images::ic_refresh, app::strings::files_refresh, [epoch] { epoch = epoch.Get() + 1; },
                 false, true, "files-refresh", 24.0F),
    }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
           Padding(EdgeInsets::Symmetric(8.0F, 6.0F))),
    Divider(),
    std::move(body).With(Grow(1.0F)),
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

} // namespace ariamist
