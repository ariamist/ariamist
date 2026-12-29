#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"
#include "ui/preview.h"

#include <huxerui/codeeditor.h>
#include <huxerui/markdown.h>
#include <huxerui/terminal.h>
#include <huxerui/webview.h>

#include <algorithm>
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
View ConnectionDialog(DialogContext dialog) {
  auto state = UseService<AgentAppState>();
  const auto& theme = UseTheme();
  auto connections = UseState(LoadConnections(*state));
  auto kind = UseState(ConnectionKind::Ssh);
  auto name = UseState(TextEditingValue{});
  auto host = UseState(TextEditingValue{});
  auto user = UseState(TextEditingValue{});
  auto port = UseState(TextEditingValue::FromText("22"));
  auto distro = UseState(TextEditingValue{});
  auto error = UseState(std::string{});
  const auto invalid = UseString(app::strings::connection_invalid);

  auto add = [=] {
    Connection connection;
    connection.kind = kind.Get();
    connection.name = name->text;
    connection.user = user->text;
    if (connection.kind == ConnectionKind::Ssh) {
      if (host->text.empty()) {
        error = invalid;
        return;
      }
      connection.host = host->text;
      try {
        auto parsed = std::stoi(port->text);
        if (parsed > 0 && parsed <= 65535) connection.port = parsed;
      } catch (const std::exception&) {}
    } else {
      connection.distro = distro->text;
      if (connection.distro.empty()) {
        error = invalid;
        return;
      }
    }
    auto list = connections.Get();
    auto index = list.empty() ? 1 : list.size() + 1;
    connection.id = "c" + std::to_string(index) + "-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count() % 100000);
    list.push_back(connection);
    connections = list;
    SaveConnections(*state, list);
    name = TextEditingValue{};
    host = TextEditingValue{};
    user = TextEditingValue{};
    port = TextEditingValue::FromText("22");
    distro = TextEditingValue{};
    error = {};
  };

  std::vector<View> rows;
  for (const auto& connection : connections.Get()) {
    rows.push_back(Row {
      Column {
        Text(ConnectionLabel(connection), TextRole::Label),
        connection.kind == ConnectionKind::Wsl
            ? Text(connection.distro.empty() ? "WSL" : connection.distro, TextRole::Label)
            : Text((connection.user.empty() ? "" : connection.user + "@") + connection.host + ":" +
                       std::to_string(connection.port), TextRole::Label),
      }.With(Grow(), Spacing(1.0F), CrossAlign(CrossAxisAlignment::Start)),
      SecondaryButton(app::strings::connection_remove, [connections, state, id = connection.id] {
        auto list = connections.Get();
        std::erase_if(list, [&](const Connection& item) { return item.id == id; });
        connections = list;
        SaveConnections(*state, list);
      }, true, "connection-remove-" + connection.id),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
  }
  if (rows.empty()) {
    rows.push_back(Text(app::strings::connection_none, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)));
  }

  std::vector<View> fields{
    DialogHeader(app::strings::connection_manage),
    Text(app::strings::connection_add, TextRole::Label),
    WslAvailable()
        ? View(SegmentBar({
              SegmentOption{app::strings::connection_ssh, kind.Get() == ConnectionKind::Ssh,
                            [kind] { kind = ConnectionKind::Ssh; }, "connection-kind-ssh"},
              SegmentOption{app::strings::connection_wsl, kind.Get() == ConnectionKind::Wsl,
                            [kind] { kind = ConnectionKind::Wsl; }, "connection-kind-wsl"},
          }))
        : View{},
    TextField(name).Variant(TextFieldVariant::Outlined).Label(app::strings::connection_name)
        .OnChanged([name](const TextEditingValue& value) { name = value; })
        .Key("connection-name"),
  };
  if (kind.Get() == ConnectionKind::Ssh) {
    fields.push_back(TextField(host).Variant(TextFieldVariant::Outlined).Label(app::strings::connection_host)
        .OnChanged([host](const TextEditingValue& value) { host = value; })
        .Key("connection-host"));
    fields.push_back(TextField(user).Variant(TextFieldVariant::Outlined).Label(app::strings::connection_user)
        .OnChanged([user](const TextEditingValue& value) { user = value; })
        .Key("connection-user"));
    fields.push_back(TextField(port).Variant(TextFieldVariant::Outlined).Label(app::strings::connection_port)
        .OnChanged([port](const TextEditingValue& value) { port = value; })
        .Key("connection-port"));
  } else {
    fields.push_back(TextField(distro).Variant(TextFieldVariant::Outlined).Label(app::strings::connection_distro)
        .OnChanged([distro](const TextEditingValue& value) { distro = value; })
        .Key("connection-distro"));
  }
  if (!error->empty()) fields.push_back(StatusBanner(BannerTone::Error, StringVariant(error.Get())));
  fields.push_back(SectionCard(std::move(rows)));
  return DialogFrame(DialogSize::Standard, std::move(fields), Row {
    SecondaryButton(app::strings::connection_add, add, true, "connection-add"),
    Spacer(),
    Button(app::strings::done).OnClick([dialog] { dialog.Dismiss(); }),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

[[huxerui::composable]]
View TerminalPanel() {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto dialogs = UseDialog();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  auto holder = UseState(std::shared_ptr<TerminalState>{});
  auto selected_connection = UseState(std::string{});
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

  Lifecycle([tasks, holder, root, connection] {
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
          shell.arguments = {"-t", "-p", std::to_string(connection->port)};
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
    auto open_menu = [=, connections = connections, dialogs = dialogs] {
      std::vector<CheckPopupEntry> items;
      items.push_back({
          .icon = app::images::ic_terminal, .label = app::strings::connection_local,
          .checked = selected_id.empty(),
          .on_click = [selected_connection] { selected_connection = std::string{}; },
      });
      if (!connections.empty()) items.push_back({.kind = CheckPopupEntry::Kind::Section});
      for (const auto& item : connections) {
        items.push_back({
            .icon = app::images::ic_plug, .label = StringVariant(ConnectionLabel(item)),
            .checked = selected_id == item.id,
            .on_click = [selected_connection, id = item.id] { selected_connection = id; },
        });
      }
      items.push_back({.kind = CheckPopupEntry::Kind::Section});
      items.push_back({
          .icon = app::images::ic_settings, .label = app::strings::connection_manage,
          .on_click = [dialogs] { dialogs.Show(ConnectionDialog); },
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
View BrowserPanel(std::string initial) {
  auto controller = UseWebViewController();
  const auto& theme = UseTheme();
  auto address = UseState(TextEditingValue::FromText(initial));
  auto current = UseState(initial);
  auto navigation = UseState(WebViewNavigationState{.url = initial});
  auto failed = UseState(std::string{});

  auto navigate = [address, current, controller] {
    auto text = address.Get().text;
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty()) return;
    if (!text.contains("://") && !text.starts_with("about:")) {
      const bool local = text.starts_with("localhost") || text.starts_with("127.0.0.1");
      text = std::string(local ? "http://" : "https://") + text;
    }
    address = TextEditingValue::FromText(text);
    if (current.Get() == text) {
      controller.LoadUrl(text);
    } else {
      current = text;
    }
  };

  View failure;
  if (!failed.Get().empty()) {
    failure = StatusBanner(BannerTone::Error, StringVariant(failed.Get()))
        .With(Padding(EdgeInsets::Symmetric(8.0F, 0.0F)), CrossAlign(CrossAxisAlignment::Stretch));
  }
  return Column {
    Row {
      ActionIcon(app::images::ic_arrow_left, app::strings::browser_back, [controller] { controller.GoBack(); },
                 false, navigation.Get().can_go_back, "browser-back", 24.0F),
      ActionIcon(app::images::ic_chevron_right, app::strings::browser_forward, [controller] { controller.GoForward(); },
                 false, navigation.Get().can_go_forward, "browser-forward", 24.0F),
      ActionIcon(app::images::ic_refresh, app::strings::browser_reload, [controller] { controller.Reload(); },
                 false, true, "browser-reload", 24.0F),
      TextField(address).Variant(TextFieldVariant::Outlined).Placeholder(app::strings::browser_address)
          .OnChanged([address](const TextEditingValue& value) { address = value; })
          .OnSubmitted(navigate)
          .With(Grow()).Key("browser-address"),
      }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(8.0F, 6.0F))),
      std::move(failure),
      Divider(),
    WebView({
        .url = current.Get(),
        .java_script_enabled = true,
        .theme_brightness = theme.brightness,
    }, controller)
        .On<WebViewEvents::LoadStarted>([failed](const WebViewNavigationState&) { failed = std::string{}; })
        .On<WebViewEvents::NavigationChanged>([address, navigation](const WebViewNavigationState& state) {
          navigation = state;
          if (!state.url.empty()) {
            address = TextEditingValue::FromText(state.url);
          }
        })
        .On<WebViewEvents::LoadFailed>([failed](const WebViewLoadError& error) {
          failed = error.message;
        })
        // Inserting or clearing the error banner must not remount the native view and retry the URL.
        .With(Grow(1.0F), ClipChildren()).Key("browser-webview"),
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface));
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
