#include "storage/diagnostics.h"
#include "ui/diagnostics.h"
#include "ui/design.h"
#include "ui/pairing_qr.h"
#include "ui/chat_targets.h"
#include "ui/shell.h"
#include "ui/provider.h"
#include "ui/workspace.h"
#include "agent/runtime.h"
#include "config/context.h"
#include "scripted_model.h"
#include "storage/profile.h"
#if ARIAMIST_DESKTOP
#include "workspace/desktop.h"
#include <huxerui/git.h>
#endif

#include <algorithm>
#include <atomic>
#include <thread>
#include <ctime>
#include <set>
#include <source_location>
#include <cmath>
#include <cstdlib>

#include <huxerui/huxerui.h>
#include <huxerui/testing/ui_test.h>

#include <iostream>
#include <stdexcept>

using namespace huxerui;
using namespace huxerui::testing;
namespace kit = huxerui::agentkit;

View App();

namespace {

class TestResources final : public PlatformResources {
public:
  ResourceConfiguration Configuration() const override { return {}; }

  std::optional<InputStream> OpenRead(std::string_view path) override {
    auto stream = File(ARIAMIST_RESOURCES).Resolve(path).OpenRead();
    if (stream.Succeeded()) return std::move(stream).Value();
    if (stream.Error().code == IoErrorCode::NotFound) return {};
    throw std::runtime_error(stream.Error().message);
  }
};

void Check(bool ok, const char* reason) {
  if (!ok) throw std::runtime_error(reason);
}

struct MediaProbe {
  std::shared_ptr<ariamist::Workspace> workspace;
};

View MediaRoot() {
  UseService<MediaProbe>()->workspace = UseService<ariamist::Workspace>();
  return App();
}

struct Fixture {
  std::shared_ptr<MediaProbe> probe;
  std::shared_ptr<ariamist::AgentAppState> state;
  int attempts = 0;
  TaskScope tasks;
  Application app;
  UiTest ui;

  explicit Fixture(bool fail_once = false, std::shared_ptr<test::Script> script = {}, const char* database = nullptr,
                   Size viewport = {1080, 760}, bool media = false, kit::ModelContextLimits limits = {},
                   bool folder_access = false, ariamist::BrowserControl browser = {})
      : app(media ? MediaRoot : App, {.window = {.content_mode = WindowContentMode::EdgeToEdge},
                  .application_hooks = {[this, fail_once, script, database, media, limits, folder_access, browser](ApplicationContext& context) {
          tasks = UseApplicationTaskScope();
          ariamist::HostOptions host;
          host.browser = browser;
          if (media) context.Provide(probe = std::make_shared<MediaProbe>());
          if (database || media) host.bind_selection = ariamist::InstallSelection(context);
          if (database) {
            host.database = File(database);
            host.available = [folder_access](auto capability) {
              using enum ariamist::HostCapability;
              return capability == Storage || (folder_access && (capability == Workspace || capability == Credentials));
            };
            if (folder_access) {
              host.credentials.read = [](std::string) -> kit::Async<std::string> {
                co_return kit::AgentResult<std::string>::Success("offline-test");
              };
            }
          }
          host.model = [this, fail_once, script, limits] {
            using Result = kit::AgentResult<kit::ModelRegistration>;
            if (++attempts == 1 && fail_once) {
              return Result::Failure({kit::ErrorCode::InvalidState, "Startup failed once"});
            }
            if (script) {
              return Result::Success({
                  .ref = {.id = {"test"}, .version = 1},
                  .endpoint = {.provider = "test", .model = "script", .protocol = "test"},
                  .provider = std::make_shared<test::Model>(script),
                  .context_limits = limits,
              });
            }
            return Result::Success(ariamist::EchoModel());
          };
          state = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(host));
          context.Provide(state);
          // UiTest has no native HTTP transport. TestProtocols covers the real client against a local server.
          auto client = std::make_shared<ariamist::ProviderClient>();
          client->inspect = [](ariamist::ProviderQuery query, std::string key) -> Task<ariamist::ProviderResponse> {
            ariamist::ProviderResponse result;
            const char* secret = std::getenv("ARIAMIST_TEST_TOKEN");
            const char* base = std::getenv("ARIAMIST_TEST_URL");
            if (secret && key == secret && base && query.base_url == std::string(base) + "/catalog") {
              if (query.balance) result.balance = "10.5 CNY";
              else {
                result.models = {"alpha", "beta"};
                result.efforts["alpha"] = {"low", "xhigh"};
                result.efforts["beta"] = {"medium", "high"};
              }
            }
            co_return result;
          };
          context.Provide(client);
        }, ariamist::InstallShell}}),
        ui(app, {.viewport = viewport, .resource_provider = std::make_shared<TestResources>()}) {
    ui.UpdateWindowLifecycleState(WindowLifecycleState::Active);
    ui.Pump();
  }

  void Wait(const std::function<bool()>& ready, std::source_location at = std::source_location::current()) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready()) {
      if (std::chrono::steady_clock::now() > deadline)
        throw std::runtime_error("UI timed out at line " + std::to_string(at.line()) + " " + state->error->value_or(kit::AgentError{}).message);
      ui.Pump(std::chrono::milliseconds(10));
      std::this_thread::yield();
    }
  }

  void WaitForTools() {
    auto split = ui.Find(UiSelector::Key("split-right"));
    auto add = ui.Find(UiSelector::Key("right-tab-add"));
    Wait([&] {
      return split.Exists() && split.All().front().bounds.width >= 319.9F &&
             add.Exists() && add.One().enabled && add.One().in_viewport;
    });
  }

  void Send(std::string text = "hello") {
    auto editor = ui.Find(UiSelector::Key("composer"));
    ui.PumpUntil([&] { return editor.Exists(); });
    editor.Tap();
    editor.ReplaceText(text);
    ui.PressKey(Key::Enter);
  }

  void Close() {
    int closes = 0;
    auto finish = [&] { ++closes; };
    Check(state->RequestClose(finish), "first close not consumed");
    Check(state->RequestClose(finish), "duplicate close not consumed");
    state->NewChat();
    Wait([&] { return closes > 0; });
    ui.Pump(std::chrono::seconds(3));
    Check(closes == 1 && !state->RequestClose(finish), "close did not finish exactly once");
    Check(state->phase.Get() == ariamist::Phase::Closed && !state->conversation.Get(), "conversation retained after close");
    if (state->error->has_value()) throw std::runtime_error("runtime shutdown failed: " + state->error->value_or(kit::AgentError{}).message);
  }
};

struct SelectionProbe {
  State<bool> second{false};
};

View SelectionRoot() {
  const bool second = UseService<SelectionProbe>()->second;
  auto row = [](std::string id, bool selected) -> View {
    View item = Stack {}.With(Frame{.height = 32.0F});
    if (selected) return std::move(item).LayoutValue<ariamist::SelectedRow>(id);
    return item;
  };
  return ariamist::WithSlidingSelection(Column {
    row("first", !second),
    Stack {}.With(Frame{.height = 80.0F}),
    row("second", second),
  }.With(CrossAlign(CrossAxisAlignment::Stretch)), ariamist::AriamistTheme(true));
}

void CheckSlidingSelection() {
  std::shared_ptr<SelectionProbe> probe;
  Application app(SelectionRoot, {.application_hooks = {
    [&probe](ApplicationContext& context) { context.Provide(probe = std::make_shared<SelectionProbe>()); },
  }});
  UiTest ui(app, {.viewport = {220, 200}});
  ui.Pump();
  const auto first = ui.CaptureSnapshot();
  probe->second = true;
  ui.Pump();
  ui.Pump(std::chrono::milliseconds(90));
  const auto moving = ui.CaptureSnapshot();
  ui.Pump(std::chrono::milliseconds(350));
  const auto second = ui.CaptureSnapshot();
  Check(first != second && moving != first && moving != second, "selection skipped its slide");
  ui.Pump(std::chrono::milliseconds(350));
  Check(ui.CaptureSnapshot() == second, "selection did not settle");
}

void CheckWorkspaceColors() {
  const auto luminance = [](Color color) {
    const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(color.red) + 0.7152 * linear(color.green) + 0.0722 * linear(color.blue);
  };
  for (bool dark : {false, true}) {
    const auto theme = ariamist::AriamistTheme(dark);
    const auto& colors = theme.colors;
    const auto& type = theme.typography;
    Check(type.body_small >= 13.0F && type.label_large >= type.body_small &&
          type.body_medium > type.label_large && type.body_large > type.body_medium &&
          type.title_large > type.body_large, "workspace text sizes lost their hierarchy");
    const double main = luminance(colors.surface);
    const double sidebar = luminance(colors.surface_container_low);
    Check(dark ? main < sidebar : main > sidebar, "main and sidebar brightness reversed");
    const auto selected = ariamist::RowSurfaceColor(theme, true, false);
    const auto pressed = ariamist::RowSurfaceColor(theme, true, true);
    Check(selected != colors.surface_container_low && pressed != selected, "indistinct sidebar states");
    for (Color bg : {colors.surface, colors.surface_container_low, colors.surface_container, selected, pressed}) {
      for (Color fg : {colors.on_surface, colors.on_surface_variant}) {
        const auto a = luminance(fg), b = luminance(bg);
        const double minimum = bg == selected || bg == pressed ? 5.5 : 7.0;
        Check(fg.alpha == 1.0F && (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05) >= minimum,
              "insufficient text contrast");
      }
    }
  }
}

#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
struct ChangesFixture { std::string root; };

View ChangesRoot() {
  return ariamist::ChangesPanel(UseService<ChangesFixture>()->root, 0);
}

void ChangesTest(std::string root) {
  Application app(ChangesRoot, {.application_hooks = {
    git::Install, ariamist::InstallShell, ariamist::InstallGit,
    [root](ApplicationContext& context) { context.Provide(std::make_shared<ChangesFixture>(root)); }
  }});
  UiTest ui(app, {.viewport = {320, 640}, .resource_provider = std::make_shared<TestResources>()});
  ui.UpdateWindowLifecycleState(WindowLifecycleState::Active);
  auto key = [&](const std::string& id) { return ui.Find(UiSelector::Key(id)); };
  auto wait = [&](const std::string& id) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!key(id).Exists()) {
      if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Missing " + id);
      ui.Pump(std::chrono::milliseconds(10));
      std::this_thread::yield();
    }
  };
  wait("unstaged-example.txt");
  Check(!ui.Find(UiSelector::Text("outside.txt")).Exists() && !key("unstaged-ignored.txt").Exists(),
        "unrelated files in diff");
  Check(key("unstaged-new.txt").Exists() && key("staged-example.txt").Exists(), "incomplete change list");
  auto check_patch = [&](std::string id, std::string before, std::string after) {
    wait(id);
    key(id).Tap();
    wait("changes-diff");
    Check(ui.Find(UiSelector::Text(before)).Exists() && ui.Find(UiSelector::Text(after)).Exists(),
          "wrong patch content");
    key("changes-back").Tap();
  };
  check_patch("unstaged-example.txt", "indexed", "working");
  check_patch("staged-example.txt", "committed", "indexed");
  wait("unstaged-new.txt");
  key("unstaged-new.txt").Tap();
  wait("changes-diff");
  Check(ui.Find(UiSelector::Text("new file")).Exists(), "untracked file preview missing");
  key("changes-refresh").Tap();
  ui.Pump();
  wait("changes-diff");
}
#endif

void ChatMediaTest() {
  using namespace ariamist::chat;
  Check(Website("https://example.com/a?q=1#b") && !Website("javascript:alert(1)") &&
        !Website("https://user@example.com") && !Website("file:///tmp/a"), "unexpected website policy");
  Check(Relative("C:\\Work\\a b\\main.cpp:15:2", "C:/Work", true) == "a b/main.cpp" &&
        Relative("root1/src/main.cpp#L14", "/work", false) == "src/main.cpp" &&
        Relative("./test%20image.png", "/work", true) == "test image.png", "file link normalization");
  Check(!Relative("/work-other/foo.cpp", "/work", true) && !Relative("../foo.cpp", "/work", true) &&
        !Relative("root2/foo.cpp", "/work", true) && !Relative("data:image/png,x", "/work", true) &&
        !Relative("src/../../foo.cpp", "/work", true) && !ExternalDocument("launch.cmd") &&
        !ExternalDocument("app.exe") && ExternalDocument("foo.cpp"), "unsafe file link");

  Fixture f(false, {}, nullptr, {1120, 780}, true);
  auto& ui = f.ui;
  auto key = [&](std::string value) { return ui.Find(UiSelector::Key(value)); };
  auto text = [&](std::string value) { return ui.Find(UiSelector::Text(value)); };
  const auto& workspace = f.probe->workspace;
  f.Send("https://example.com");
  const auto pane = workspace->Pane(*f.state);
  f.Wait([&] { return text("Echo: https://example.com").Exists() && !key("agent-chat-stop").Exists(); });
  auto user = key("chat-user-bubble").Find(UiSelector::Text("https://example.com")).One().visible_bounds;
  const Point at{user.x + 12, user.y + user.height / 2};
  PointerEvent click{.type = PointerEventType::Down, .pointer_id = 7, .position = at,
      .device_kind = PointerDeviceKind::Mouse, .changed_button = PointerButton::Secondary,
      .pressed_buttons = PointerButton::Secondary};
  ui.SendPointer(click);
  click.type = PointerEventType::Up;
  click.pressed_buttons = PointerButton::None;
  ui.SendPointer(click);
  f.Wait([&] { return text("Copy link").Exists() && text("Open in Ariamist").Exists(); });
  ui.PressKey(Key::Escape);
  f.Wait([&] { return !text("Copy link").Exists(); });
  f.Send("[Example](https://example.com/path)");
  f.Wait([&] { return text("Echo: Example").Exists() && !key("agent-chat-stop").Exists(); });
  ui.Pump(std::chrono::milliseconds(400));
  const auto reply = text("Echo: Example").One().visible_bounds;
  ui.TapAt({reply.x + 60, reply.y + reply.height / 2}, {.device_kind = PointerDeviceKind::Mouse});
  f.Wait([&] { return key("browser-address").Exists(); });
  Check(pane->tabs->size() == 3 && pane->tabs->back().target == "https://example.com/path",
        "wrong markdown destination");
  key("toggle-right-sidebar").Tap();
  f.Wait([&] { return !key("browser-address").Exists() && key("composer").One().enabled; });
  f.Send("![photo](https://example.com/photo.jpg)");
  f.Wait([&] { return key("chat-markdown-picture").Exists() && !key("agent-chat-stop").Exists(); });
  Check(pane->tabs->size() == 3 && !pane->shown.Get(), "image loaded without a click");
  const auto picture = key("chat-markdown-picture").All().back().visible_bounds;
  ui.TapAt({picture.x + 8, picture.y + picture.height / 2});
  f.Wait([&] { return pane->tabs->size() == 4; });
  Check(pane->tabs->back().target == "https://example.com/photo.jpg", "wrong remote image");
  key("toggle-right-sidebar").Tap();
  auto image = ImageAsset::FromFile(File(ARIAMIST_TEST_THUMBNAIL));
  auto& sources = workspace->drafts.at(f.state->active->value).sources;
  kit::AgentChatDraftSources staged;
  staged.attachments.push_back(std::make_shared<kit::AgentChatAttachment>(
      kit::AgentChatAttachment{{"sample"}, "test.png", image}));
  sources = std::move(staged);
  f.Wait([&] { return key("attachment-thumb/sample").Exists() && key("attachment-thumb/sample").One().enabled; });
  key("attachment-thumb/sample").Tap();
  f.Wait([&] { return key("chat-image-full").Exists(); });
  ui.PressKey(Key::Escape);
  f.Wait([&] { return !key("chat-image-full").Exists(); });
  sources = kit::AgentChatDraftSources{};
  f.Send("[first](https://example.com/a)\n\n[second](https://example.com/b)\n\n"
         "![one](https://example.com/one.jpg) ![two](https://example.com/one.jpg)");
  f.Wait([&] { return text("second").Exists() && !key("agent-chat-stop").Exists(); });
  text("Settings").Tap();
  f.Wait([&] { return key("settings-back").Exists(); });
  ui.Pump(std::chrono::milliseconds(400));
  key("settings-back").Tap();
  f.Wait([&] { return key("composer").Exists() && text("second").Exists(); });
  f.Close();
}

#if ARIAMIST_DESKTOP
void ConnectionsTest() {
  Fixture f(false, {}, nullptr, {1080, 1400}, true);
  auto& ui = f.ui;
  auto key = [&](const std::string& id) { return ui.Find(UiSelector::Key(id)); };
  auto tap = [&](std::string id) {
    f.Wait([&] { return key(id).Exists() && key(id).One().enabled; });
    ui.Pump(std::chrono::milliseconds(300));
    key(id).Tap();
    ui.Pump();
  };
  auto fill = [&](std::string id, std::string text) {
    tap(id);
    key(id).ReplaceText(std::move(text));
    ui.Pump();
  };
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready && key("composer").Exists(); });
  tap("sidebar-settings");
  tap("settings-nav-connections");
  tap("connection-add-ssh");
  fill("connection-host", "-oInvalid");
  tap("connection-add");
  Check(key("connection-invalid").Exists(), "SSH accepted an option as the destination");
  fill("connection-host", "build.local");
  fill("connection-port", "22x");
  tap("connection-add");
  Check(key("connection-invalid").Exists(), "SSH accepted an invalid port");
  fill("connection-port", "2222");
  tap("connection-add");
  f.Wait([&] { return !key("connection-host").Exists() && f.state->Preference("connections").contains("build.local"); });
  Check(ui.Find(UiSelector::Text("build.local:2222")).Exists(), "Saved SSH connection absent");
  fill("device-address", "0.0.0.0");
  tap("device-invite");
  Check(key("device-host-error").Exists() && !key("device-invitation").Exists(), "Shared on all interfaces");
  fill("device-code", "invalid");
  tap("device-join");
  Check(key("device-guest-error").Exists(), "Accepted invalid invitation");
  fill("device-address", "127.0.0.1");
  auto pair = [&] {
    tap("device-invite");
    f.Wait([&] { return key("device-invitation").Exists(); });
    auto code = key("device-invitation").One().text.value();
    Check(key("device-qr").Exists(), "Pairing QR missing");
    const auto qr = ariamist::EncodeInvitation(code);
    Check(qr && qr->Width() == qr->Height(), "Invitation does not fit a QR code");
    auto decoded = ariamist::DecodeInvitation(qr->Rasterize(4).View());
    Check(decoded == code, "Pairing QR did not round-trip");
    fill("device-code", *decoded);
    tap("device-join");
    f.Wait([&] { return key("device-allow").Exists(); });
    Check(!key("device-qr").Exists(), "QR still visible during approval");
    Check(key("device-fingerprint").Count() == 2 && !key("device-history").Exists(), "Data released before approval");
    auto peers = key("device-fingerprint").All();
    Check(peers[0].text == peers[1].text && !peers.front().text.value_or("").empty(), "Mismatched device IDs");
  };
  pair();
  tap("device-host-cancel");
  f.Wait([&] { return key("device-code").Exists() && !key("device-stop").Exists(); });
  pair();
  tap("device-allow");
  f.Wait([&] { return key("device-stop").Exists() && key("device-draft").Exists(); });
  Check(!key("device-new").Exists(), "Single-chat pairing exposed session controls");
  fill("device-draft", "paired message");
  tap("device-send");
  f.Wait([&] {
    auto snapshot = f.state->conversation.Get()->Snapshot();
    return snapshot && snapshot->messages.size() >= 2 && !snapshot->summary.active_run &&
           key("device-draft").Exists() && key("device-draft").One().value == "";
  });
  f.Wait([&] { return key("device-transcript").One().text.value_or("").contains("paired message"); });
  tap("device-stop");
  f.Wait([&] { return key("device-code").Exists() && key("device-multiple").Exists(); });
  const auto original = f.state->active.Get();
  tap("device-multiple");
  pair();
  tap("device-allow");
  tap("device-new");
  f.Wait([&] { return !f.state->busy && f.state->active.Get() != original &&
                       key("device-sessions").Exists() && key("device-sessions").One().enabled &&
                       !key("device-transcript").One().text.value_or("").contains("paired message"); });
  tap("device-sessions");
  tap("device-session/" + original.value);
  f.Wait([&] { return f.state->active.Get() == original &&
                       key("device-transcript").One().text.value_or("").contains("paired message"); });
  tap("settings-back");
  f.Wait([&] { return !key("device-stop").Exists() && !f.probe->workspace->sharing.Get(); });
  f.state->SetPreference("appearance", "dark");
  ui.SetWindowMetrics({.viewport = {360, 840}});
  f.probe->workspace->show_settings = true;
  f.Wait([&] { return key("settings-nav-connections").Exists() && key("device-code").Exists(); });
  Check(key("device-code").One().bounds.width <= 360, "Guest form exceeds the mobile viewport");
  f.Close();
}
#endif

void EchoTest(bool retry) {
  if (!retry) {
    CheckSlidingSelection();
    CheckWorkspaceColors();
  }
  Fixture f(retry);
  auto& ui = f.ui;
  f.state->Start();
  f.state->Start();
  if (retry) {
    ui.PumpUntil([&] { return ui.Find(UiSelector::Key("startup-issue")).Exists(); });
    Check(!ui.Find(UiSelector::Text("Startup failed once")).Exists(), "raw startup diagnostic shown");
    ui.Find(UiSelector::Text("Retry")).Tap();
  }
  if (!retry) {
    auto editor = ui.Find(UiSelector::Key("composer"));
    ui.PumpUntil([&] { return editor.Exists(); });
    editor.Tap();
    Check(ui.Find(UiSelector::Key("main-chat-greeting")).Count() == 1, "missing greeting on empty chat");
    editor.ReplaceText("输入中文");
    const auto chinese = editor.One().bounds;
    editor.ReplaceText("输入中文a");
    const auto mixed = editor.One().bounds;
    Check(std::abs(chinese.height - mixed.height) < 0.5F && std::abs(chinese.y - mixed.y) < 0.5F,
          "composer moved while mixing CJK and Latin");
    editor.ReplaceText("1\n2\n3\n4\n5\n6\n7\n8\n9\n10");
    ui.Pump();
    Check(editor.One().bounds.height > mixed.height, "composer did not expand for multiline text");
    const auto panel = ui.Find(UiSelector::Key("agent-chat-composer")).One().bounds;
    const auto field = editor.One().bounds;
    const auto toolbar = ui.Find(UiSelector::Key("agent-chat-toolbar")).One().bounds;
    Check(std::abs(field.x + field.width - panel.x - panel.width) <= 1.0F &&
          field.y + field.height <= toolbar.y, "composer scroll area must end at the right edge above the toolbar");
    const auto up = editor.ScrollBy({0.0F, -60.0F});
    const auto down = editor.ScrollBy({0.0F, 60.0F});
    Check(up.y < 0.0F || down.y > 0.0F, "long composer draft did not scroll");
    Check(ui.Find(UiSelector::Key("agent-chat-toolbar")).One().bounds == toolbar,
          "scrolling the draft moved the toolbar");
  }
  f.Send();
  f.Wait([&] { return !ui.Find(UiSelector::Key("main-chat-greeting")).Exists(); });
  const auto id = f.state->active.Get();
  auto chat = ui.Find(UiSelector::Key(id.value));
  auto hello = chat.Find(UiSelector::Text("hello"));
  auto echo = chat.Find(UiSelector::Text("Echo: hello"));
  ui.PumpUntil([&] { return echo.Count() == 1 && hello.Count() == 1 &&
                            chat.Find(UiSelector::Text("Completed")).Exists(); });
  Check(chat.Find(UiSelector::Key("composer-context")).Count() == 1, "missing or duplicate context meter");
  Check(!chat.Find(UiSelector::Key("chat-regenerate-answer")).Exists() &&
        chat.Find(UiSelector::Key("chat-run-time")).Exists(), "unexpected completed reply controls");
  if (!retry) {
#if ARIAMIST_DESKTOP
    const auto initial = chat.One().bounds.width;
    for (float width : {1110.0F, 1130.0F, 1150.0F}) {
      ui.SetWindowMetrics({.viewport = {width, 780}});
      ui.Pump(std::chrono::milliseconds(10));
      Check(std::abs(chat.One().bounds.width - initial) <= 1.0F, "chat reflowed during window resize");
    }
    f.Wait([&] { return chat.One().bounds.width > initial + 60.0F; });
    Check(echo.Count() == 1, "resize lost the conversation");
#endif
    const auto user_bubble = chat.Find(UiSelector::Key("chat-user-bubble")).One();
    const auto reply_text = echo.One();
    Check(user_bubble.bounds.x > reply_text.bounds.x,
          "user message should sit on the right of assistant message");
    Check(!chat.Find(UiSelector::Text("You")).Exists() &&
          !chat.Find(UiSelector::Text("Assistant")).Exists(),
          "speaker labels You/Assistant should be hidden in chat");
    ui.Find(UiSelector::Key("toggle-right-sidebar")).Tap();
    auto main_div = ui.Find(UiSelector::Key("main-header-divider"));
    auto right_div = ui.Find(UiSelector::Key("right-header-divider"));
    ui.PumpUntil([&] { return main_div.Exists() && right_div.Exists(); });
    const float diff = std::abs(main_div.One().bounds.y - right_div.One().bounds.y);
    Check(diff <= 0.1F, "main and right sidebar header dividers misaligned");
#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
    f.WaitForTools();
    ui.Find(UiSelector::Key("right-tab-add")).Tap();
    auto changes = ui.Find(UiSelector::Text("Changes"));
    f.Wait([&] { return changes.Exists(); });
    changes.Tap();
    // The menu still intercepts clicks during its exit animation. Wait for only the tab label to remain.
    f.Wait([&] {
      return changes.Count() == 1 &&
             ui.Find(UiSelector::Text("Allow folder access in Context to browse files.")).Exists();
    });
#endif
    ui.Find(UiSelector::Key("toggle-right-sidebar")).Tap();
    ui.PumpUntil([&] { return !right_div.Exists() && main_div.One().enabled; });
  }
  ui.Find(UiSelector::Key("sidebar-new-standalone-chat")).Tap();
  ui.PumpUntil([&] { return f.state->active.Get() != id && ui.Find(UiSelector::Key("composer")).Exists() &&
      !ui.Find(UiSelector::Text("Echo: hello")).Exists(); });
  if (!retry) {
    auto back = ui.Find(UiSelector::Key("nav-back"));
    auto forward = ui.Find(UiSelector::Key("nav-forward"));
    ui.PumpUntil([&] { return back.Exists() && back.One().enabled; });
    back.Tap();
    ui.PumpUntil([&] { return f.state->active.Get() == id; });
    ui.PumpUntil([&] { return forward.Exists() && forward.One().enabled; });
    forward.Tap();
    ui.PumpUntil([&] { return f.state->active.Get() != id; });
  }
  if (!retry) {
    auto history = ui.Find(UiSelector::Key("agent-chat-history"));
    auto jump = ui.Find(UiSelector::Key("jump-to-latest"));
    for (int i = 0; i < 7; ++i) {
      const auto line = "tail " + std::to_string(i);
      f.Send(line);
      auto reply = ui.Find(UiSelector::Text("Echo: " + line));
      f.Wait([&] { return reply.Exists() && reply.One().in_viewport && !jump.Exists(); });
    }
    // Allow the layout and any posted bottom correction to run between slow touchpad steps.
    const auto settle = [&] {
      for (int frame = 0; frame < 3; ++frame) ui.Pump(std::chrono::milliseconds(16));
    };
    settle();
    auto tail = ui.Find(UiSelector::Text("Echo: tail 6"));
    const auto bounds = tail.One().bounds;
    const Point cursor{bounds.x + 8.0F, bounds.y + bounds.height * 0.5F};
    ui.SendPointer({.type = PointerEventType::Move, .position = cursor, .device_kind = PointerDeviceKind::Mouse});
    settle();
    const float bottom = tail.One().bounds.y;
    for (int i = 0; i < 12; ++i) {
      ui.SendScroll({.position = cursor, .delta_y = -2.5F, .kind = ScrollInputKind::Gesture,
                     .phase = i == 0 ? ScrollPhase::Begin : ScrollPhase::Update});
      settle();
      Check(std::abs(tail.One().bounds.y - bottom - (i + 1) * 2.5F) < 1.0F,
            "small touchpad step snapped back to the bottom");
    }
    ui.SendScroll({.position = cursor, .kind = ScrollInputKind::Gesture, .phase = ScrollPhase::End});
    settle();
    Check(tail.One().bounds.y >= bottom + 29.0F && jump.Exists(),
          "ending the gesture lost the reading position");
    ui.SendScroll({.position = cursor, .delta_y = 40.0F});
    settle();
    Check(!jump.Exists() && std::abs(tail.One().bounds.y - bottom) < 1.0F, "could not scroll back to latest");
    history.ScrollBy({0.0F, -480.0F});
    f.Wait([&] { return jump.Exists(); });
    ui.Pump(std::chrono::milliseconds(200));
    Check(jump.Exists(), "reading an earlier response snapped back to the bottom");
    f.Send("return to bottom");
    auto latest = ui.Find(UiSelector::Text("Echo: return to bottom"));
    f.Wait([&] { return latest.Exists() && latest.One().in_viewport && !jump.Exists(); });
  }
  Check(f.attempts == (retry ? 2 : 1), "duplicate startup");
  f.Close();
}

void NotificationTest() {
  auto script = std::make_shared<test::Script>();
  Fixture f(false, script, nullptr, {1152, 950});
  auto& ui = f.ui;
  auto key = [&](std::string id) { return ui.Find(UiSelector::Key(id)); };
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready && !f.state->busy; });
  Check(f.state->Preference("task_notifications").empty(), "notifications should be opt-in");
  auto toggle = [&](bool enable) {
    ui.Find(UiSelector::Text("Settings")).Tap();
    f.Wait([&] { return key("setting-notifications").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    key("setting-notifications").Tap();
    f.Wait([&] { return f.state->Preference("task_notifications") == (enable ? "on" : "off"); });
    key("settings-back").Tap();
    f.Wait([&] { return key("composer").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
  };
  auto run = [&](bool background, bool cancel = false) {
    f.Send("private test message");
    f.Wait([&] { return key("agent-chat-stop").Exists(); });
    if (background) ui.UpdateWindowLifecycleState(WindowLifecycleState::Background);
    if (cancel) key("agent-chat-stop").Tap();
    f.Wait([&] { return !key("agent-chat-stop").Exists(); });
    ui.Pump(std::chrono::milliseconds(250));
    ui.UpdateWindowLifecycleState(WindowLifecycleState::Active);
    ui.Pump();
  };
  toggle(true);
  run(false);
  run(true, true);
  run(true);
  toggle(false);
  run(true);
  f.Close();
}

void StreamTest(std::string_view mode) {
  auto script = std::make_shared<test::Script>();
  script->fail = mode == "failure";
  Fixture f(false, script);
  auto& ui = f.ui;
  auto send_btn = ui.Find(UiSelector::Key("chat-send/Send"));
  ui.PumpUntil([&] { return send_btn.Exists(); });
  const auto send_bounds = send_btn.One().bounds;
  f.Send();
  auto stop = ui.Find(UiSelector::Key("agent-chat-stop"));
  ui.PumpUntil([&] { return stop.Exists() && ui.Find(UiSelector::Text("First chunk")).Exists(); });
  Check(!ui.Find(UiSelector::Key("send-mode")).Exists(), "send mode belongs in settings");
  const auto stop_bounds = stop.One().bounds;
  Check(std::abs(stop_bounds.x - send_bounds.x) <= 1.0F &&
        std::abs(stop_bounds.y - send_bounds.y) <= 1.0F &&
        std::abs(stop_bounds.width - send_bounds.width) <= 1.0F &&
        std::abs(stop_bounds.height - send_bounds.height) <= 1.0F,
        "stop button should replace send button in place at the bottom-right corner");
  Check(!ui.Find(UiSelector::Key("chat-sending-message")).Exists() &&
        !ui.Find(UiSelector::Key("chat-run-progress")).Exists() &&
        !ui.Find(UiSelector::Key("chat-work-progress")).Exists() &&
        !ui.Find(UiSelector::Key("chat-stop-progress")).Exists(),
        "redundant running status shown outside stop button");
  Check(!ui.Find(UiSelector::Key("chat-send/Send")).Exists(),
        "send and stop buttons should share one slot when input is empty");
  if (mode == "stream") {
    ui.Find(UiSelector::Key("composer")).ReplaceText("follow up while running");
    ui.Pump();
    Check(stop.Exists() && !ui.Find(UiSelector::Key("send-mode")).Exists() &&
          !ui.Find(UiSelector::Key("chat-send/Send")).Exists() &&
          !ui.Find(UiSelector::Key("chat-send/Queue message")).Exists(),
          "send button should not add a second slot while running");
    ui.Find(UiSelector::Key("composer")).ReplaceText("");
    ui.Pump();
  }
  Check(!ui.Find(UiSelector::Text("Running · script")).Exists(),
        "running model badge should not be shown in composer");
  if (mode == "cancel") stop.Tap();
  if (mode != "shutdown") {
    ui.PumpUntil([&] { return !stop.Exists(); }, {.timeout = std::chrono::seconds(5)});
    if (mode == "stream") Check(ui.Find(UiSelector::Text("First chunk and last")).Exists(), "missing final chunk");
    if (mode == "failure") Check(ui.Find(UiSelector::Text("Retry")).Exists(), "missing error recovery");
  }
  f.Close();
  Check(script->turns == 1, "unexpected replay");
  Check(script->completions == (mode == "stream" ? 1 : 0), "unexpected completion");
  if (mode == "cancel") Check(script->stops == 1, "stream was not stopped");
}

void QueueReorderTest(bool compact) {
  auto script = std::make_shared<test::Script>();
  Fixture f(false, script, nullptr, compact ? Size{420, 780} : Size{1080, 760});
  auto& ui = f.ui;
  auto key = [&](std::string id) { return ui.Find(UiSelector::Key(id)); };
  f.Wait([&] { return key("composer").Exists() && !f.state->busy; });
  f.state->SetPreference("appearance", compact ? "dark" : "light");
  ui.Pump(std::chrono::milliseconds(400));
  f.state->SetPreference("send_mode", "queue");
  f.Send("running");
  f.Wait([&] { return ui.Find(UiSelector::Text("First chunk")).Exists(); });
  script->echo = ariamist::EchoModel().provider;
  auto chat = f.state->conversation.Get();
  const auto active = chat->Snapshot()->summary.active_run;
  auto enqueue = [&](std::string text, std::size_t count) {
    f.Send(text);
    f.Wait([&] { return chat->Snapshot()->summary.queued_inputs == count; });
    ui.Pump();
    return chat->Snapshot()->queue.back().id;
  };
  auto grip = [&](kit::QueueItemId id) { return key("queue-grip/" + id.value); };
  const auto first = enqueue("first", 1);
  Check(!grip(first).Exists(), "single queued message has a reorder control");
  const auto space = key("queue-placeholder").One().bounds;
  const auto second = enqueue("second", 2);
  auto point = [&](kit::QueueItemId id) {
    const auto rect = grip(id).One().visible_bounds;
    Check(rect.height > 0 && rect.width > 0, "queue handle not visible");
    return Point{rect.x + rect.width / 2, rect.y + rect.height / 2};
  };
  f.Wait([&] { return grip(first).Exists() && grip(second).Exists(); });
  const auto handle = grip(first).One().bounds;
  Check(space.width == handle.width && space.x == handle.x, "queue handle moved text");
  const auto device = compact ? PointerDeviceKind::Touch : PointerDeviceKind::Mouse;
  ui.Drag(point(first), point(second), {.pointer = {.device_kind = device}});
  f.Wait([&] { return chat->Snapshot()->queue.front().id == second; });
  ui.Pump();
  Check(point(second).y < point(first).y && chat->Snapshot()->summary.active_run == active,
        "drop did not preserve the running task or move the visible row");
  ui.Drag(point(first), point(second), {.pointer = {.device_kind = device}});
  f.Wait([&] { return chat->Snapshot()->queue.front().id == first; });
  ui.Pump();
  ui.Drag(point(first), {point(first).x, point(first).y - 100}, {.pointer = {.device_kind = device}});
  Check(chat->Snapshot()->queue.front().id == first, "drop outside changed the queue");
  grip(first).Tap();
  auto down = ui.Find(UiSelector::Text("Move down"));
  f.Wait([&] { return down.Exists(); });
  down.Tap();
  f.Wait([&] { return chat->Snapshot()->queue.front().id == second; });
  f.Wait([&] { return !down.Exists(); });
  ui.Pump(std::chrono::milliseconds(250));
  enqueue("third", 3);
  bool moved = false;
  f.tasks.Launch([&, chat]() -> Task<void> {
    auto command = kit::NewCommandId();
    const auto third = chat->Snapshot()->queue.back().id;
    auto result = co_await chat->MoveQueuedInputAsync(command, third, second);
    auto replay = co_await chat->MoveQueuedInputAsync(command, third, second);
    moved = result.Succeeded() && replay.Succeeded();
  });
  f.Wait([&] { return moved; });
  Check(chat->Snapshot()->queue.front().id != second && chat->Snapshot()->queue.back().id == first,
        "move across two positions lost relative order");
  f.Wait([&] { return script->observed.size() == 3 && !chat->Snapshot()->summary.active_run; });
  std::vector<std::string> sent;
  for (const auto& request : script->observed) {
    for (auto it = request.items.rbegin(); it != request.items.rend(); ++it) {
      auto* message = std::get_if<kit::ModelContent>(&*it);
      if (!message || message->role != kit::ModelContent::Role::User) continue;
      sent.push_back(std::get<std::string>(message->body));
      break;
    }
  }
  Check(sent == std::vector<std::string>{"third", "second", "first"}, "wrong execution order after drag");
  f.Close();
}

void CompactStopTest() {
  auto script = std::make_shared<test::Script>();
  Fixture f(false, script);
  auto& ui = f.ui;
  ui.SetWindowMetrics({.viewport = {480, 360}});
  ui.Pump();
  auto visible = [&](const char* key) {
    const auto node = ui.Find(UiSelector::Key(key)).One();
    Check(node.in_viewport && node.bounds.x >= 0 && node.bounds.y >= 0 &&
          node.bounds.x + node.bounds.width <= 480 && node.bounds.y + node.bounds.height <= 360,
          "compact chat action clipped");
  };
  auto stop = ui.Find(UiSelector::Key("agent-chat-stop"));
  f.Wait([&] { return ui.Find(UiSelector::Key("composer")).Exists(); });
  visible("composer");
  visible("chat-send/Send");
  f.state->SetPreference("send_mode", "queue");
  f.Send("cancel in the compact window");
  ui.PumpUntil([&] { return stop.Exists() && ui.Find(UiSelector::Text("First chunk")).Exists(); });
  visible("agent-chat-stop");
  f.Send("queued follow-up");
  auto chat = f.state->conversation.Get();
  f.Wait([&] { return chat->Snapshot()->summary.queued_inputs == 1; });
  Check(!ui.Find(UiSelector::Key("send-mode")).Exists(), "compact composer has a mode picker");
  const auto id = chat->Snapshot()->queue.back().id;
  f.tasks.Launch([chat, id]() -> Task<void> {
    co_await chat->WithdrawQueuedInputAsync(kit::NewCommandId(), id);
  });
  f.Wait([&] { return chat->Snapshot()->summary.queued_inputs == 0; });
  stop.Tap();
  f.Wait([&] { return !stop.Exists() && script->stops == 1; });
  visible("chat-send/Send");
  f.Send("continue");
  f.Wait([&] { return ui.Find(UiSelector::Text("First chunk and last")).Exists(); });
  Check(script->turns == 2 && script->completions == 1, "compact cancellation affected the next run");
  f.Close();
}

void AutomaticCompactionTest(std::string mode, bool repeated) {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  kit::ModelContextLimits limits{.context_window = 6144, .max_output_tokens = 1024};
  ariamist::SetCompactionBudget(limits);
  Fixture f(false, script, nullptr, {1080, 760}, false, limits);
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready; });
  if (!mode.empty()) f.state->SetPreference("context_compaction", mode);
  bool compacted = false;
  for (int turn = 1; turn <= 5 && !compacted; ++turn) {
    std::string prompt = "必须保留用户的要求\n";
    if (repeated) {
      for (int i = 0; i < 90; ++i) prompt += "[INFO] repeated build output\n";
    } else {
      prompt += std::string(2100, char('a' + turn));
    }
    f.Send(prompt);
    f.Wait([&] {
      auto snapshot = f.state->conversation.Get()->Snapshot();
      return snapshot && snapshot->runs.size() == turn && !snapshot->summary.active_run;
    });
    auto snapshot = f.state->conversation.Get()->Snapshot();
    const auto& run = snapshot->runs.back();
    Check(run.state == kit::RunState::Succeeded && run.context_usage.has_value(), "Automatic compaction failed");
    const auto& usage = *run.context_usage;
    compacted = usage.before_compaction_tokens && *usage.before_compaction_tokens > usage.input_budget_tokens &&
                usage.estimated_input_tokens <= usage.input_budget_tokens;
    Check(snapshot->messages.size() == 2 * turn, "Compaction removed original messages");
    if (compacted) {
      const bool expect_model = mode == "model" || (mode.empty() && !repeated);
      Check((script->observed.size() > turn) == expect_model, "unexpected automatic summary request count");
      if (!expect_model) {
        bool found = false;
        for (const auto& item : script->observed.back().items) {
          auto content = std::get_if<kit::ModelContent>(&item);
          if (!content || content->role != kit::ModelContent::Role::Context) continue;
          auto text = std::get_if<std::string>(&content->body);
          if (text && text->contains("必须保留用户的要求") && text->size() < prompt.size()) found = true;
        }
        Check(found, "local extraction missed a constraint or failed to shorten history");
      }
    }
  }
  Check(compacted, "Long conversation never triggered automatic compaction");
  f.Close();
}

void ManualCompactionTest() {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  Fixture f(false, script);
  auto send = [&](std::string text, std::size_t turns) {
    f.Send(std::move(text));
    f.Wait([&] {
      auto snapshot = f.state->conversation.Get()->Snapshot();
      return snapshot && snapshot->runs.size() == turns && !snapshot->summary.active_run;
    });
  };
  auto compact = [&](std::size_t turns) {
    f.Send("/compact");
    f.Wait([&] { return !f.state->busy && f.ui.Find(UiSelector::Key("composer")).One().value == ""; });
    Check(!f.state->error->has_value() && script->observed.size() == turns, "unexpected manual summary request");
  };
  send("不要提交改动\n不要提交改动", 1);
  compact(1);
  send("TODO: 检查结果\n" + std::string(3000, 'x') + "\nError: E404", 2);
  f.state->SetPreference("context_compaction", "local");
  compact(2);
  send("继续", 3);
  bool found = false;
  for (const auto& item : script->observed.back().items) {
    auto content = std::get_if<kit::ModelContent>(&item);
    if (!content || content->role != kit::ModelContent::Role::Context) continue;
    auto text = std::get_if<std::string>(&content->body);
    if (text && text->contains("不要提交改动") && text->contains("TODO: 检查结果") &&
        text->contains("Error: E404") && !text->contains(std::string(1000, 'x'))) found = true;
  }
  Check(found && f.state->conversation.Get()->Snapshot()->messages.size() == 6, "manual rolling summary lost context");
  f.Close();
}

#if ARIAMIST_DESKTOP
void ComputerControlTest(const char* database, bool screen) {
  struct Device final : ariamist::ComputerDevice {
    std::atomic<int> calls{0};
    std::atomic<bool> cancelled{false};
    bool Start(bool, std::stop_token stop) override { return !stop.stop_requested(); }
    ariamist::ComputerResult Perform(const ariamist::ComputerAction& action, std::stop_token stop) override {
      if (stop.stop_requested()) return {};
      if (++calls == 2) {
        for (int i = 0; i < 500 && !stop.stop_requested(); ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        cancelled = stop.stop_requested();
        return {};
      }
      if (action.action == "inspect") return {"1 button demo"};
      if (action.action == "screenshot") {
        Bytes bytes(1600 * 40 * 4, std::byte{255});
        return {"", Bitmap::CopyPixels(1600, 40, bytes, 6400, Bitmap::PixelFormat::Rgba8888)};
      }
      return {};
    }
  };
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  script->computer = true;
  Fixture f(false, script, database, {1100, 1000});
  auto key = [&](std::string name) { return f.ui.Find(UiSelector::Key(name)); };
  f.Wait([&] { return key("composer").Exists() && !f.state->busy; });
  auto chat = f.state->conversation.Get();
  auto send = [&](std::string action) {
    auto turns = script->observed.size();
    if (!action.empty()) script->tool_request = R"({"action":")" + action + R"("})";
    f.Send("test control");
    f.Wait([&] { return script->observed.size() > turns && !chat->Snapshot()->summary.active_run; });
  };
  auto offered = [&] {
    return std::ranges::any_of(script->observed.back().tools, [](auto& spec) { return spec.name == "computer_use"; });
  };
  send("");
  Check(!offered() && !key("computer-stop").Exists(), "Computer access enabled before authorization");
  auto device = std::make_shared<Device>();
  Check(f.state->CanControlComputer() && f.state->CanUseImages() == screen, "Unexpected computer capabilities");
  f.tasks.Launch([&]() -> Task<void> {
    f.state->StartComputer(device, screen, [] { return false; });
    co_return;
  });
  f.Wait([&] { return f.state->CurrentComputer() && key("computer-stop").Exists(); });
  auto grant = f.state->CurrentComputer();
  send(screen ? "screenshot" : "inspect");
  Check(offered() && device->calls == 1, "Authorized computer action failed");
  auto& attachments = script->observed.back().attachments;
  Check(screen ? attachments.size() == 1 && attachments.front().media_type == "image/jpeg" : attachments.empty(),
        "Incorrect desktop image handoff");
  send("");
  Check(script->observed.back().attachments.empty(), "Screen image replayed");
  script->tool_request = R"({"action":"inspect"})";
  f.Send("stop in flight");
  f.Wait([&] { return device->calls == 2; });
  key("computer-stop").Tap();
  f.Wait([&] { return grant->revoke.stop_requested() && device->cancelled && !key("computer-stop").Exists() &&
                      !chat->Snapshot()->summary.active_run; });
  send("");
  Check(!offered() && device->calls == 2, "Computer access survived stop");
  f.tasks.Launch([&]() -> Task<void> {
    f.state->StartComputer(device, false, [] { return false; });
    co_return;
  });
  f.Wait([&] { return f.state->CurrentComputer() != nullptr; });
  Check(f.state->CurrentComputer()->nonce != grant->nonce, "Reused a revoked grant");
  grant = f.state->CurrentComputer();
  f.tasks.Launch([&]() -> Task<void> { f.state->NewChat(); co_return; });
  f.Wait([&] { return f.state->conversation.Get() != chat && !f.state->busy; });
  Check(!f.state->CurrentComputer() && grant->revoke.stop_requested(), "Grant followed chat switch");
  f.Close();
}
#endif

void BrowserControlTest(const char* database) {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  script->browser = true;
  int calls = 0;
  std::string document = "first";
  Fixture f(false, script, database, {1100, 1000}, false, {}, false, {
    .inspect = [&](bool) { return ariamist::BrowserControl::Target{document, "https://example.test"}; },
    .perform = [&](std::string, std::string action, std::string, std::stop_token) -> Task<std::optional<std::string>> {
      if (action == "read") ++calls;
      co_return std::string("test page");
    },
  });
  auto key = [&](std::string name) { return f.ui.Find(UiSelector::Key(name)); };
  auto tap = [&](const char* name) {
    f.Wait([&] { return !f.state->busy && key(name).Exists() && key(name).One().enabled; });
    f.ui.Pump(std::chrono::milliseconds(300));
    key(name).Tap();
    f.ui.Pump();
  };
  f.Wait([&] { return key("composer-context").Exists(); });
  auto chat = f.state->conversation.Get();
  f.Send("default");
  f.Wait([&] { return !script->observed.empty() && !chat->Snapshot()->summary.active_run; });
  auto offered = [&] {
    return std::ranges::any_of(script->observed.back().tools, [](auto& spec) { return spec.name == "browser_control"; });
  };
  Check(!offered(), "Browser enabled by default");
  tap("sidebar-settings");
  tap("setting-context-usage");
  tap("settings-nav-browser");
  tap("setting-browser-control");
  tap("settings-back");
  f.Wait([&] { return key("composer").Exists(); });
  Check(!key("composer-context").Exists() && key("composer-leading-actions").Exists(), "Meter switch hid other actions");
  auto request = [&](bool allow, bool stale) {
    script->tool_request = R"({"action":"read"})";
    f.Send("inspect");
    std::optional<kit::InteractionSnapshot> pending;
    f.Wait([&] {
      for (const auto& item : chat->Snapshot()->interactions)
        if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
          pending = item;
      return pending.has_value();
    });
    Check(offered() && std::get<kit::ToolApproval>(pending->body).preview.summary.contains("example.test"),
          "Browser target not disclosed");
    Check(calls == 0, "Browser ran before approval");
    if (stale) document = "next";
    bool submitted = false;
    f.tasks.Launch([&, allow]() -> Task<void> {
      kit::InteractionReply answer{pending->id, pending->version,
          allow ? kit::ApprovalDecision::Approve : kit::ApprovalDecision::Deny};
      submitted = (co_await chat->SubmitAsync(kit::NewCommandId(), answer)).Succeeded();
    });
    f.Wait([&] { return submitted && !chat->Snapshot()->summary.active_run; });
    Check(calls == (allow && !stale ? 1 : 0), "Browser execution ignored approval or document change");
  };
  request(false, false);
  request(true, true);
  request(true, false);
  f.Close();
}

void QuestionsTest() {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  script->questions = true;
  Fixture f(false, script, nullptr, {440, 780});
  auto key = [&](std::string name) { return f.ui.Find(UiSelector::Key(name)); };
  auto tap = [&](const char* name) {
    f.ui.Pump();
    f.Wait([&] { return key(name).Exists() && key(name).One().enabled && key(name).One().in_viewport; });
    key(name).Tap();
    f.ui.Pump();
  };
  f.Send("ask for choices");
  f.Wait([&] { return key("ask-next").Exists(); });
  Check(!key("ask-next").One().enabled, "recommendation submitted without user selection");
  tap("ask-option-0");
  tap("ask-option-1");
  tap("ask-next");
  tap("ask-option-0");
  tap("ask-option-2");
  tap("ask-custom");
  key("ask-custom").ReplaceText("额外说明");
  tap("ask-previous");
  tap("ask-next");
  Check(key("ask-custom").One().value == "额外说明", "navigation lost a custom answer");
  tap("ask-next");
  tap("ask-skip");
  tap("ask-option-0");
  tap("ask-custom");
  key("ask-custom").ReplaceText("我的方案");
  tap("ask-next");
  tap("ask-custom");
  key("ask-custom").ReplaceText("使用中文");
  tap("ask-submit");
  f.Wait([&] { return script->observed.size() == 2 && !f.state->conversation.Get()->Snapshot()->summary.active_run; });
  const auto& result = std::get<kit::ModelToolResult>(script->observed.back().items.back());
  using Json = kit::JsonValue;
  const auto& answers = std::get<Json::Array>(std::get<Json::Object>(result.value->value).at("answers").value);
  auto answer = [&](std::size_t i, const char* key) {
    return std::get<Json::Object>(answers.at(i).value).at(key);
  };
  Check(answers.size() == 5 && answer(0, "selected") == Json{Json::Array{Json{"B"}}}, "single choice not exclusive");
  Check(answer(1, "selected") == Json{Json::Array{Json{"X"}, Json{"Z"}}} && answer(1, "custom") == Json{"额外说明"},
        "multiple choices or note missing");
  Check(answer(2, "skipped") == Json{true} && answer(3, "selected") == Json{Json::Array{}} &&
        answer(3, "custom") == Json{"我的方案"} && answer(4, "custom") == Json{"使用中文"}, "wrong skip or custom answer");
  Check(!key("ask-submit").Exists(), "question stayed visible after submission");
  f.Close();
}

void CommandsTest() {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  Fixture f(false, script);
  auto& ui = f.ui;
  auto idle = [&] {
    auto chat = f.state->conversation.Get();
    auto snapshot = chat ? chat->Snapshot() : nullptr;
    return snapshot && !snapshot->summary.active_run && snapshot->summary.queued_inputs == 0;
  };
  auto editor = ui.Find(UiSelector::Key("composer"));
  f.Wait([&] { return editor.Exists(); });
  editor.Tap();
  auto hint = ui.Find(UiSelector::Key("inline-completion"));
  auto wait_prediction = [&](std::string_view suffix, std::source_location at = std::source_location::current()) {
    f.Wait([&] { return hint.Exists() && hint.One().in_viewport && hint.One().text == suffix; }, at);
    Check(editor.One().focused, "composer lost focus while showing prediction");
    const auto box = editor.One().bounds;
    const auto label = hint.One().bounds;
    Check(label.x > box.x && label.x + label.width <= box.x + box.width + 0.5F &&
          label.y >= box.y - 0.5F && label.y + label.height <= box.y + box.height + 0.5F,
          "prediction outside composer");
  };
  editor.ReplaceText("请帮我");
  wait_prediction("分析一下这个问题");
  Check(editor.One().value == "请帮我" && script->observed.empty(), "prediction changed or sent the draft");
  ui.PressKey(Key::Tab);
  ui.Pump();
  Check(editor.One().value == "请帮我分析一下这个问题", "Tab did not accept inline completion");
  Check(editor.One().focused && !hint.Exists(), "accepting prediction lost focus or left stale hint");
  editor.ReplaceText("第一行\n请帮我");
  wait_prediction("分析一下这个问题");
  ui.PressKey(Key::Tab);
  ui.Pump();
  Check(editor.One().value == "第一行\n请帮我分析一下这个问题", "multiline prediction lost earlier text");
  editor.ReplaceText("Please expl");
  wait_prediction("ain how this works");
  ui.PressKey(Key::Escape);
  f.Wait([&] { return !hint.Exists(); });
  ui.PressKey(Key::Tab);
  ui.Pump();
  Check(editor.One().value == "Please expl" && !editor.One().focused, "dismissed prediction captured Tab");
  editor.Tap();
  editor.ReplaceText("/");
  f.Wait([&] {
    return ui.Find(UiSelector::Key("slash-command-menu")).Exists() &&
        ui.Find(UiSelector::Key("slash-command-new")).Exists() &&
        ui.Find(UiSelector::Key("slash-command-compact")).Exists() &&
        ui.Find(UiSelector::Key("slash-command-goal")).Exists() &&
        ui.Find(UiSelector::Key("slash-command-settings")).Exists();
  });
  const auto menu = ui.Find(UiSelector::Key("slash-command-menu")).One();
  const auto composer = ui.Find(UiSelector::Key("agent-chat-composer")).One();
  Check(menu.bounds.y + menu.bounds.height <= composer.bounds.y + 0.5F, "command menu overlaps composer");
  Check(composer.bounds.height < 180.0F, "composer bubble stretched by header");
  Check(std::abs(menu.bounds.x - composer.bounds.x) < 0.5F &&
        std::abs(menu.bounds.width - composer.bounds.width) < 0.5F, "command list is not composer width");
  float bottom = 0;
  for (const auto* name : {"new", "compact", "goal", "settings"}) {
    const auto bounds = ui.Find(UiSelector::Key(std::string("slash-command-") + name)).One().bounds;
    Check(bounds.x > menu.bounds.x && bounds.width < menu.bounds.width, "missing command list inset");
    if (bottom) Check(std::abs(bounds.y - bottom) < 0.5F, "separated command rows");
    bottom = bounds.y + bounds.height;
  }
  ui.Find(UiSelector::Key("slash-command-goal")).Tap();
  f.Wait([&] { return editor.One().value == "/goal " && !ui.Find(UiSelector::Key("slash-command-menu")).Exists(); });
  f.state->SetPreference("context_compaction", "model");
  editor.ReplaceText("/co");
  f.Wait([&] {
    return ui.Find(UiSelector::Key("slash-command-compact")).Exists() &&
        !ui.Find(UiSelector::Key("slash-command-new")).Exists();
  });
  editor.ReplaceText("/bogus");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return ui.Find(UiSelector::Key("slash-command-error")).Exists(); });
  Check(script->observed.empty(), "unknown command was sent");
  Check(!ui.Find(UiSelector::Key("slash-command-menu")).Exists(), "duplicate unknown command hint");

  editor.ReplaceText("hello");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return ui.Find(UiSelector::Text("Echo: hello")).Exists() && idle(); });
  Check(script->observed.size() == 1, "normal message not sent");
  editor.Tap();
  editor.ReplaceText("hel");
  wait_prediction("lo");
  ui.PressKey(Key::Tab);
  ui.Pump();
  Check(editor.One().value == "hello" && script->observed.size() == 1, "local prediction missed this chat's history");

  editor.ReplaceText("/co");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return !f.state->busy && script->observed.size() == 2 && idle(); });
  editor.ReplaceText("after");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return ui.Find(UiSelector::Text("Echo: after")).Exists() && idle(); });
  Check(script->observed.size() == 3, "post-compact message not sent");
  bool compacted = false, kept_old = false;
  for (const auto& item : script->observed.back().items) {
    if (const auto* content = std::get_if<kit::ModelContent>(&item)) {
      if (const auto* text = std::get_if<std::string>(&content->body)) {
        if (content->role == kit::ModelContent::Role::Context &&
            text->find("Summary of earlier conversation:") != std::string::npos) compacted = true;
        if (*text == "hello" || *text == "Echo: hello") kept_old = true;
      }
    }
  }
  Check(compacted && !kept_old, "compaction summary not applied to next turn");

  editor.Tap();
  auto recall = [&](Key key, std::string_view expected, std::source_location at = std::source_location::current()) {
    ui.PressKey(key);
    ui.Pump();
    if (editor.One().value != expected || !editor.One().focused)
      throw std::runtime_error("Incorrect composer history at line " + std::to_string(at.line()) +
                               ", got " + editor.One().value.value_or("<empty>"));
  };
  ui.PressKey(Key::ArrowUp, {.shift = true});
  ui.Pump();
  Check(editor.One().value.value_or("").empty(), "modified arrow entered history");
  recall(Key::ArrowUp, "after");
  recall(Key::ArrowUp, "hello");
  recall(Key::ArrowUp, "hello");
  recall(Key::ArrowDown, "after");
  recall(Key::ArrowDown, "");
  recall(Key::ArrowUp, "after");
  editor.ReplaceText("after!");
  recall(Key::ArrowUp, "after!");
  editor.ReplaceText("after");
  recall(Key::ArrowDown, "after");
  editor.ReplaceText("line 1\nline 2");
  recall(Key::ArrowUp, "line 1\nline 2");
  f.state->SetPreference("draft_prediction", "off");
  editor.ReplaceText("");
  recall(Key::ArrowUp, "after");
  Check(script->observed.size() == 3, "browsing history sent a request");

  editor.ReplaceText("/goal finish task");
  ui.PressKey(Key::Enter);
  f.Wait([&] {
    auto chat = f.state->conversation.Get();
    auto snapshot = chat ? chat->Snapshot() : nullptr;
    return !f.state->busy && script->observed.size() >= 4 && snapshot && !snapshot->summary.active_run;
  });
  bool goal = false;
  for (const auto& item : script->observed.back().items) {
    if (const auto* content = std::get_if<kit::ModelContent>(&item)) {
      const auto* text = std::get_if<std::string>(&content->body);
      if (text && content->role == kit::ModelContent::Role::Context && text->find("finish task") != std::string::npos)
        goal = true;
    }
  }
  Check(goal, "goal context not sent");

  const auto previous = f.state->active.Get();
  editor.ReplaceText("/new");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return f.state->active.Get() != previous && ui.Find(UiSelector::Key("composer")).Exists(); });
  Check(script->observed.size() == 4, "new command sent a message");

  editor = ui.Find(UiSelector::Key("composer"));
  editor.Tap();
  recall(Key::ArrowUp, "");
  editor.ReplaceText("/settings");
  ui.PressKey(Key::Enter);
  f.Wait([&] { return ui.Find(UiSelector::Key("settings-page")).Exists(); });
  Check(script->observed.size() == 4, "settings command sent a message");
  f.Close();
}

void RetryInputTest(const char* path, bool reopen) {
  auto script = std::make_shared<test::Script>();
  script->reject_first = 2;
  Fixture f(false, script, path);
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready; });
  auto message = f.ui.Find(UiSelector::Key("agent-chat-retry"));
  auto prompt = f.ui.Find(UiSelector::Key(f.state->active->value)).Find(UiSelector::Text("unique question"));
  if (!reopen) {
    f.Send("unique question");
    for (int i = 1; i <= 2; ++i) {
      f.Wait([&] { return script->turns == i && message.Exists() && message.One().enabled; });
      Check(prompt.Count() == 1, "repeated prompt before retry");
      message.Tap();
    }
  }
  f.Wait([&] { return f.ui.Find(UiSelector::Text("First chunk and last")).Exists(); });
  Check(prompt.Count() == 1 && script->turns == (reopen ? 0 : 3), "duplicate question or unexpected replay");
  f.Wait([&] { return f.ui.Find(UiSelector::Text("Completed")).Exists(); });
  Check(!f.ui.Find(UiSelector::Key("chat-regenerate-answer")).Exists(), "regeneration shown after retry");
  f.Close();
}

void RecoveryTest(std::string_view mode, const char* path) {
  auto script = std::make_shared<test::Script>();
  script->malformed = mode == "malformed";
  script->fail = mode == "partial" || script->malformed;
  script->rejection = mode == "limited" ? kit::ErrorCode::RateLimited : kit::ErrorCode::DeadlineExceeded;
  script->reject_first = script->fail ? 0 : mode == "limited" ? 3 : 1;
  const char* advice = script->malformed ? "模型返回的流式响应无法解析。"
                       : script->fail ? "回复已中断，请核对已收到的内容后再决定是否重试。"
                       : mode == "limited" ? "已触发限流，请稍后再点击重试。"
                                           : "连接超时，请检查接口地址和网络。";
  Fixture f(false, script, path);
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready; });
  f.state->SetPreference("language", "zh");
  f.Wait([&] { return !f.state->busy && f.ui.Find(UiSelector::Text("设置")).Exists(); });
  f.Send("recover");
  auto retry = f.ui.Find(UiSelector::Key("agent-chat-retry"));
  f.Wait([&] { return retry.Exists() && f.ui.Find(UiSelector::Text(advice)).Exists(); });
  auto history = f.ui.Find(UiSelector::Key("agent-chat-history"));
  Check(history.Find(UiSelector::Key("agent-chat-run-error")).Count() == 1 &&
        history.Find(UiSelector::Key("agent-chat-retry")).Exists() &&
        history.Find(UiSelector::Text(advice)).Exists(), "Run diagnostic outside the transcript");
  const auto attempts = mode == "limited" ? 3 : 1;
  auto chat = f.state->conversation.Get();
  auto before = chat->Snapshot();
  Check(script->turns == attempts && before->runs.size() == 1 && before->runs.front().state == kit::RunState::Failed,
        "unexpected replay before manual retry");
  Check(f.ui.Find(UiSelector::Text("First chunk")).Exists() == script->fail, "partial response lost");
  script->fail = false;
  script->malformed = false;
  retry.Tap();
  f.Wait([&] { return f.ui.Find(UiSelector::Text("First chunk and last")).Exists() && !retry.Exists(); });
  auto after = chat->Snapshot();
  Check(after->runs.size() == 2 && after->runs.back().retry_of == before->runs.front().id &&
        script->turns == attempts + 1 && !f.ui.Find(UiSelector::Text(advice)).Exists(), "incorrect retry");
  if (mode != "partial" && mode != "malformed") {
    auto prompt = f.ui.Find(UiSelector::Key(f.state->active->value)).Find(UiSelector::Text("recover"));
    Check(prompt.Count() == 1, "duplicated user message");
  }
  f.Close();
}

void SwitchTest() {
  auto script = std::make_shared<test::Script>();
  Fixture f(false, script);
  auto state = f.state;
  f.Send();
  const auto first = state->active.Get();
  f.Wait([&] { return f.ui.Find(UiSelector::Text("First chunk")).Exists(); });
  state->NewChat();
  f.Wait([&] { return !state->busy && state->active.Get() != first; });
  const auto second = state->active.Get();
  auto editor = f.ui.Find(UiSelector::Key("composer"));
  f.Wait([&] { return editor.Exists() && !f.ui.Find(UiSelector::Text("First chunk")).Exists(); });
  editor.Tap();
  editor.ReplaceText("private draft");
  state->Open(first);
  state->Open(second);
  f.Wait([&] { return !state->busy && state->active.Get() == second && script->completions == 1; });
  Check(!f.ui.Find(UiSelector::Text("First chunk and last")).Exists(), "cross-session response");
  state->Open(first);
  f.Wait([&] { return f.ui.Find(UiSelector::Text("First chunk and last")).Exists(); });
  state->Open(second);
  f.Wait([&] { return !state->busy && editor.Exists() && !f.ui.Find(UiSelector::Text("First chunk and last")).Exists(); });
  editor.Tap();
  f.ui.PressKey(Key::Enter);
  f.Wait([&] { return f.ui.Find(UiSelector::Key(second.value)).Find(UiSelector::Text("private draft")).Exists(); });
  f.Close();
}

void SidebarSwipeTest() {
  Fixture f(false, {}, nullptr, {390, 844});
  auto key = [&f](const std::string& id) { return f.ui.Find(UiSelector::Key(id)); };
  auto chat = key("composer");
  auto left = key("sidebar-settings");
  auto right = key("right-header-divider");
  auto wait_chat = [&] { f.Wait([&] { return chat.Exists() && !left.Exists() && !right.Exists(); }); };
  wait_chat();
  f.ui.SetWindowMetrics({.viewport = {390, 844}, .safe_area = {.top = 48, .bottom = 34}});
  f.ui.Pump();
  auto check_header = [&] {
    f.ui.Pump();
    f.ui.Pump(std::chrono::milliseconds(300));
    const auto start = key("toggle-sidebar").One().bounds;
    const auto end = key("toggle-right-sidebar").One().bounds;
    Check(start.x <= 12 && start.y >= 48 && end.y == start.y && end.x + end.width >= 378,
          "compact corner buttons missed the safe area");
    Check(!key("nav-back").Exists() && !key("nav-forward").Exists() && !key("global-search").Exists(),
          "desktop controls leaked into compact navigation");
  };
  check_header();
  Check(!key("main-header-divider").Exists() && !key("project-search").Exists() &&
        chat.One().bounds.y + chat.One().bounds.height <= 810, "compact chat overlaps system bars");
  chat.Tap();
  chat.ReplaceText("unsent draft");
  f.ui.Drag({170, 320}, {310, 320});
  f.ui.Drag({15, 320}, {20, 120});
  f.ui.Drag({15, 320}, {44, 320});
  f.ui.Pump();
  Check(chat.Exists(), "non-edge, vertical or short swipe opened a pane");
  f.ui.Drag({15, 320}, {180, 330});
  f.Wait([&] { return left.Exists() && !right.Exists(); });
  check_header();
  auto search = key("project-search");
  search.Tap();
  search.ReplaceText("unmatched-query");
  f.Wait([&] { return f.ui.Find(UiSelector::Text("No matching conversations or projects.")).Exists(); });
  search.ReplaceText("");
  f.Wait([&] { return key("sidebar-new-standalone-chat").Exists(); });
  f.ui.Drag({380, 320}, {210, 320});
  wait_chat();
  f.ui.Drag({375, 320}, {180, 320});
  f.Wait([&] { return right.Exists() && !left.Exists(); });
  check_header();
  Check(!search.Exists() && key("right-tab-add").One().in_viewport, "compact tools header clipped");
  const auto compact_tab = key("right-tab-1").One().bounds;
  Check(std::abs(compact_tab.y + compact_tab.height + 6.0F - right.One().bounds.y) <= 0.5F,
        "compact tab lost its bottom inset");
  f.ui.Drag({15, 320}, {200, 320});
  wait_chat();
  Check(chat.One().value == "unsent draft", "sidebar switch discarded draft");
  key("toggle-right-sidebar").Tap();
  f.Wait([&] { return right.Exists(); });
  key("toggle-sidebar").Tap();
  f.Wait([&] { return left.Exists() && !right.Exists(); });
  f.ui.Pump(std::chrono::milliseconds(300));
  search.Tap();
  search.ReplaceText("conversation");
  auto result = key("open-" + f.state->active.Get().value);
  f.Wait([&] { return result.Exists(); });
  result.Tap();
  wait_chat();
  Check(chat.One().value == "unsent draft", "search navigation discarded draft");
  f.ui.SetWindowMetrics({.viewport = {568, 340}, .safe_area = {.right = 48, .left = 52}});
  f.ui.Pump();
  f.ui.Drag({72, 180}, {221, 185});
  f.Wait([&] { return search.Exists(); });
  f.ui.Drag({500, 180}, {340, 183});
  wait_chat();
  f.ui.Drag({500, 180}, {345, 182});
  f.Wait([&] { return right.Exists(); });
  f.ui.Drag({72, 180}, {220, 184});
  wait_chat();

  // The desktop title bar stays live while the workbench moves. Reverse
  // each side mid-flight and check both the final layout and the draft.
  f.ui.SetWindowMetrics({.viewport = {1080, 760}});
  f.Wait([&] { return left.Exists() && key("main-header-divider").Exists(); });
  f.ui.Pump(std::chrono::milliseconds(300));
  const auto initial = key("main-header-divider").One().bounds;
  for (auto button : {"toggle-sidebar", "toggle-right-sidebar"}) {
    key(button).Tap();
    f.ui.Pump();
    for (int frame = 0; frame < 9; ++frame) f.ui.Pump(std::chrono::milliseconds(16));
    const auto moving = key("main-header-divider").One().bounds;
    if (right.Exists()) {
      Check(moving.width > initial.width - 300.0F && moving.width < initial.width - 20.0F,
            "right sidebar skipped intermediate widths");
    }
    Check(std::abs(moving.width - initial.width) > 20.0F && key(button).One().enabled,
          "sidebar did not resize main or blocked its toggle");
    key(button).Tap();
    f.Wait([&] {
      return left.Exists() && !right.Exists() && key("main-header-divider").One().bounds == initial;
    });
    const auto restored = key("main-header-divider").One().bounds;
    Check(std::abs(restored.x - initial.x) < 0.5F && std::abs(restored.width - initial.width) < 0.5F,
          "interrupted sidebar transition changed main bounds");
    Check(chat.One().value == "unsent draft", "desktop sidebar toggle lost the draft");
  }

  // Closing must widen the real chat continuously. A stretched snapshot
  // can conceal a layout jump until the frame where it is removed.
  auto toggle = key("toggle-right-sidebar");
  auto header = key("main-header-divider");
  toggle.Tap();
  f.WaitForTools();
  // Exercise both directions with the opposite sidebar visible. The card's
  // left edge and the composer should move together without shifting the tools.
  const auto with_tools = header.One().bounds;
  const auto fixed_tools = right.One().bounds;
  const auto input_start = chat.One().bounds;
  auto left_toggle = key("toggle-sidebar");
  for (bool opening : {false, true}) {
    float last_x = header.One().bounds.x;
    int moving_frames = 0;
    left_toggle.Tap();
    for (int frame = 0; frame < 28; ++frame) {
      f.ui.Pump(std::chrono::milliseconds(16));
      const auto current = header.One().bounds;
      const float distance = (current.x - last_x) * (opening ? 1.0F : -1.0F);
      Check(distance >= -0.5F, "left sidebar reversed unexpectedly");
      if (distance > 0.5F) ++moving_frames;
      const auto tools = right.One().bounds;
      Check(std::abs(current.x + current.width - with_tools.x - with_tools.width) < 0.01F &&
            std::abs(tools.x - fixed_tools.x) < 0.01F && std::abs(tools.width - fixed_tools.width) < 0.01F,
            "left sidebar shifted the right sidebar");
      Check(std::abs(chat.One().bounds.x - input_start.x - current.x + with_tools.x) < 1.0F,
            "composer did not follow the left edge");
      if (!opening && !left.Exists()) {
        Check(distance < 2.0F, "left gutter was added after the animation");
        break;
      }
      last_x = current.x;
    }
    Check(moving_frames >= 3 && left.Exists() == opening, "left sidebar skipped animation frames");
    const auto settled = header.One().bounds;
    f.ui.Pump(std::chrono::milliseconds(400));
    Check(header.One().bounds == settled && (!opening || settled == with_tools),
          "left sidebar changed main bounds after settling");
  }
  const float narrow = header.One().bounds.width;
  const auto composer = chat.One().bounds;
  float previous = narrow;
  int intermediate = 0;
  toggle.Tap();
  for (int frame = 0; frame < 24 && right.Exists(); ++frame) {
    f.ui.Pump(std::chrono::milliseconds(16));
    const auto current = header.One().bounds;
    const auto input = chat.One().bounds;
    Check(current.width >= previous - 0.5F && current.width <= initial.width + 0.5F,
          "main moved backwards while closing tools");
    Check(std::abs(input.width - composer.width - (current.width - narrow)) < 1.0F,
          "composer did not follow the closing divider");
    if (current.width > narrow + 1 && current.width < initial.width - 1) ++intermediate;
    previous = current.width;
  }
  Check(!right.Exists() && intermediate >= 3, "right sidebar skipped the close animation");
  const auto final_input = chat.One().bounds;
  f.ui.Pump(std::chrono::milliseconds(400));
  Check(header.One().bounds == initial && chat.One().bounds == final_input,
        "main changed layout after tools disappeared");
  f.Close();
}

void CheckProjectDraft() {
  const File first("work/我的项目.v2");
  const File second("work/another folder");
  ariamist::ProjectDraft draft;
  draft.SelectFolder(first);
  Check(draft.name.text == "我的项目.v2" && draft.folders.front() == first.Path(), "missing folder name");
  draft.EditName(draft.name);
  draft.SelectFolder(second);
  draft.SelectFolder(first);
  Check(draft.name.text == first.Name() && draft.folders == std::vector{first.Path(), second.Path()},
        "adding a folder changed the primary or inserted a duplicate");
  const File third("work/third");
  draft.SelectFolder(third);
  draft.PlaceFolder(third.Path(), first.Path(), false);
  Check(draft.name.text == third.Name() && draft.folders == std::vector{third.Path(), first.Path(), second.Path()},
        "moving folder to top did not update primary and name");
  draft.PlaceFolder(third.Path(), second.Path(), true);
  Check(draft.name.text == first.Name() && draft.folders == std::vector{first.Path(), second.Path(), third.Path()},
        "moving primary down lost order");
  draft.RemoveFolder(third.Path());
  draft.RemoveFolder(first.Path());
  Check(draft.name.text == second.Name() && draft.folders == std::vector{second.Path()}, "missing next primary");
  draft.EditName(TextEditingValue::FromText("custom"));
  draft.SelectFolder(first);
  draft.PlaceFolder(first.Path(), second.Path(), false);
  Check(draft.name.text == "custom" && draft.folders.front() == first.Path(), "reordering replaced custom name");
  draft.RemoveFolder(second.Path());
  draft.RemoveFolder(first.Path());
  Check(draft.name.text == "custom" && draft.folders.empty(), "custom project name lost");
  draft.EditName({});
  draft.SelectFolder(second);
  Check(draft.name.text == "another folder", "cleared name did not resume folder suggestions");
  draft.RemoveFolder(second.Path());
  Check(draft.name.text.empty(), "removed folder left a stale name suggestion");
}

void SidebarDragTest() {
  Fixture f;
  auto state = f.state;
  auto key = [&](std::string id) { return f.ui.Find(UiSelector::Key(std::move(id))); };
  f.Wait([&] { return !state->busy && state->sessions->size() == 1; });
  state->NewChat();
  f.Wait([&] { return !state->busy && state->sessions->size() == 2; });
  auto tree = state->Projects();
  const auto project = tree.Add("", "Example", false);
  const auto other = tree.Add("", "Another", false);
  const auto group = tree.Add("", "Group", true);
  const auto a = state->sessions->front().id.value;
  const auto b = state->sessions->back().id.value;
  Check(!tree.PlaceChat(a, group, {}, {}, false), "group accepted a chat");
  state->SaveProjects(tree);
  f.Wait([&] { return !state->busy && key("toggle-" + project).Exists(); });

  const auto active = state->active.Get();
  auto check_menu = [&](std::string target, std::string action,
                        std::source_location at = std::source_location::current()) {
    f.ui.Pump(std::chrono::milliseconds(300));
    const auto bounds = key(target).One().visible_bounds;
    PointerEvent event{.type = PointerEventType::Down, .pointer_id = 8,
        .position = {bounds.x + 24, bounds.y + bounds.height / 2},
        .device_kind = PointerDeviceKind::Mouse, .changed_button = PointerButton::Secondary,
        .pressed_buttons = PointerButton::Secondary};
    f.ui.SendPointer(event);
    event.type = PointerEventType::Up;
    event.pressed_buttons = PointerButton::None;
    f.ui.SendPointer(event);
    auto item = f.ui.Find(UiSelector::Text(action));
    f.Wait([&] { return item.Exists(); }, at);
    Check(state->active.Get() == active && !state->busy && !key("chat-drag-preview").Exists() &&
          !key("project-drag-preview").Exists(), "right click activated or dragged the target");
    f.ui.PressKey(Key::Escape);
    f.Wait([&] { return !item.Exists(); }, at);
  };
  check_menu("open-" + (a == active.value ? b : a), "Archive");
  check_menu("toggle-" + project, "Edit project");
  check_menu("toggle-" + group, "New group");
  check_menu("toggle-section-projects", "New project");
  check_menu("toggle-", "New chat");

  auto check_preview = [&](const std::string& id, bool node = false) {
    f.ui.Pump(std::chrono::milliseconds(300));
    auto row = key((node ? "branch-" : "row-") + id);
    auto preview = key(node ? "project-drag-preview" : "chat-drag-preview");
    const auto source = row.One().bounds;
    PointerEvent pointer{.type = PointerEventType::Down, .pointer_id = 7,
        .position = {source.x + source.width * 0.6F, source.y + source.height * 0.3F},
        .device_kind = PointerDeviceKind::Mouse, .changed_button = PointerButton::Primary,
        .pressed_buttons = PointerButton::Primary};
    f.ui.SendPointer(pointer);
    pointer.type = PointerEventType::Move;
    pointer.changed_button = PointerButton::None;
    pointer.position.x += 280;
    pointer.position.y += 48;
    f.ui.SendPointer(pointer);
    f.Wait([&] { return preview.Exists(); });
    const auto lifted = preview.One().bounds;
    Check(lifted.width == source.width && lifted.height == source.height, "preview changed row size");
    Check(std::abs(lifted.x - source.x - 280) < 0.01F && std::abs(lifted.y - source.y - 48) < 0.01F,
          "preview shifted relative to the grab point");
    Check(row.One().bounds == source, "drag changed the original row slot");
    pointer.type = PointerEventType::Cancel;
    pointer.pressed_buttons = PointerButton::None;
    f.ui.SendPointer(pointer);
    f.Wait([&] { return !preview.Exists(); });
    Check(row.One().bounds == source, "cancel moved the row");
  };
  check_preview(a);
  check_preview(project, true);
  auto drag_node = [&](const std::string& from, const std::string& to, float fraction) {
    f.ui.Pump(std::chrono::milliseconds(300));
    const auto start = key("branch-" + from).One().bounds;
    const auto end = key(to).One().bounds;
    f.ui.Drag({start.x + 50, start.y + start.height / 2},
              {end.x + 50, end.y + end.height * fraction},
              {.pointer = {.device_kind = PointerDeviceKind::Mouse}});
    f.ui.Pump();
    f.Wait([&] { return !state->busy; });
  };
  auto before = [&](const std::string& first, const std::string& second) {
    return key("branch-" + first).One().bounds.y < key("branch-" + second).One().bounds.y;
  };
  drag_node(project, "branch-" + other, 0.8F);
  Check(before(other, project), "could not move project down");
  drag_node(project, "branch-" + other, 0.2F);
  Check(before(project, other), "could not move project up");
  drag_node(other, "branch-" + group, 0.5F);
  Check(state->Projects().Find(other)->parent == group, "group center did not accept project");
  const auto nested = state->Projects();
  drag_node(group, "branch-" + other, 0.2F);
  Check(state->Projects() == nested, "group moved inside itself");
  drag_node(project, "branch-" + group, 0.9F);
  Check(before(group, project) && state->Projects().Find(project)->parent.empty(), "group edge nested project");
  auto drag = [&](const std::string& from, const std::string& to, float fraction = 0.5F) {
    f.ui.Pump(std::chrono::milliseconds(300));
    auto start = key("open-" + from).One().bounds;
    auto end = key(to).One().bounds;
    f.ui.Drag({start.x + 50, start.y + start.height / 2},
              {end.x + 50, end.y + end.height * fraction},
              {.pointer = {.device_kind = PointerDeviceKind::Mouse}});
    f.ui.Pump();
    f.Wait([&] { return !state->busy; });
  };
  auto above = [&](std::string first, std::string second) {
    return key("open-" + first).One().bounds.y < key("open-" + second).One().bounds.y;
  };
  drag(a, "open-" + b, 0.8F);
  f.Wait([&] { return above(b, a); });
  drag(b, "toggle-" + project);
  f.Wait([&] { return state->Projects().Of(b).project == project; });
  const auto assigned = state->Projects().Of(b);
  drag_node(project, "branch-" + other, 0.2F);
  Check(before(project, other) && state->Projects().Find(project)->parent == group, "cross-group insertion failed");
  drag_node(project, "section-projects", 0.5F);
  Check(state->Projects().Find(project)->parent.empty() && state->Projects().Of(b) == assigned,
        "moving project to root changed chat membership");
  check_preview(b);
  drag(a, "open-" + b, 0.2F);
  f.Wait([&] { return state->Projects().Of(a).project == project && above(a, b); });
  const auto membership = state->Projects().Of(a);
  drag(a, "open-" + b, 0.8F);
  f.Wait([&] { return above(b, a); });
  Check(state->Projects().Of(a) == membership, "sorting changed session membership");
  Check(ariamist::ProjectTree::Decode(state->Projects().Encode()) == state->Projects(), "lost chat order");
  drag(b, "toggle-");
  auto confirm = f.ui.Find(UiSelector::Text("Move to"));
  f.Wait([&] { return confirm.Exists(); });
  Check(state->Projects().Of(b).project == project, "chat moved before confirmation");
  confirm.Tap();
  f.Wait([&] { return !state->busy && state->Projects().Of(b).project.empty(); });

  f.Wait([&] { return !confirm.Exists(); });
  f.ui.Pump(std::chrono::milliseconds(300));
  key("sidebar-ami").Tap();
  f.Wait([&] { return key("ami-manage").Exists(); });
  Check(!key("toggle-right-sidebar").Exists() && !key("composer").Exists(), "Ami still inside chat");
  Check(key("ami-connect").Exists() && !key("cloud-prompt").Exists(), "Ami requires a connection");
  key("ami-connect").Tap();
  f.Wait([&] { return key("cloud-url").Exists(); });
  state->SetPreference("cloud_agents", R"({"http://127.0.0.1:8765/rpc":"Demo","https://example.org/rpc":"Other"})");
  f.Wait([&] { return key("cloud-token-http://127.0.0.1:8765/rpc").Exists(); });
  key("settings-back").Tap();
  f.Wait([&] { return key("cloud-prompt").Exists(); });
  key("cloud-prompt").Tap();
  key("cloud-prompt").ReplaceText("Private draft");
  f.Wait([&] { return key("cloud-prompt").One().value == "Private draft"; });
  key("ami-new").Tap();
  f.Wait([&] { return key("cloud-prompt").One().value == ""; });
  key("ami-history").Tap();
  f.Wait([&] { return key("ami-history-0").Exists(); });
  key("ami-history-0").Tap();
  f.Wait([&] { return key("cloud-prompt").One().value == "Private draft" && !key("ami-history-0").Exists(); });
  key("cloud-select-https://example.org/rpc").Tap();
  f.ui.Pump();
  Check(key("cloud-prompt").One().value == "", "draft leaked between Ami services");
  key("open-" + b).Tap();
  f.Wait([&] { return key("composer").Exists() && state->active->value == b; });
  f.Close();
}

void PaginationTest() {
  SidebarDragTest();
  CheckProjectDraft();
  Fixture f;
  auto state = f.state;
  f.Wait([&] { return state->sessions->size() == 1; });
  for (int i = 1; i < 55; ++i) {
    state->NewChat();
    f.Wait([&] { return !state->busy; });
  }
  f.Wait([&] { return state->sessions->size() == 50 && state->has_more; });
  state->LoadMore();
  f.Wait([&] { return state->sessions->size() == 55 && !state->has_more; });
  const auto last = state->sessions->back().id;
  state->Open(last);
  f.Wait([&] { return !state->busy && state->active.Get() == last; });
  f.Send();
  f.Wait([&] { return state->sessions->front().id == last && f.ui.Find(UiSelector::Text("Echo: hello")).Exists(); });
  std::set<kit::SessionId> ids;
  for (const auto& row : state->sessions.Get()) ids.insert(row.id);
  Check(ids.size() == 55 && state->sessions->size() == 55, "missing or duplicate session after reorder");
  auto deep = state->sessions->back();
  state->Update(deep, kit::RenameSession{"Nested needle"});
  f.Wait([&] {
    if (state->busy) return false;
    for (const auto& row : state->sessions.Get())
      if (row.id == deep.id) return row.title == "Nested needle";
    return false;
  });
  auto tree = state->Projects();
  auto top = tree.Add("", "HuxerUI", true);
  auto middle = tree.Add(top, "Libraries", true);
  auto bottom = tree.Add(middle, "Tools", true);
  auto first = tree.Add(bottom, "First", false);
  for (int i = 1; i < 50; ++i) tree.Add(bottom, "Project " + std::to_string(i), false);
  Check(!tree.Move(top, bottom) && tree.Shift(first, 1), "cycle or sibling order");
  Check(tree.Attach(first, "one", "app") && tree.Attach(first, "two", "kit") &&
        !tree.Attach(first, "one", "other") && !tree.Attach(first, "three", "kit"), "duplicate folder or alias");
  for (const auto& row : state->sessions.Get()) tree.Assign(row.id.value, first, {});
  auto second = tree.nodes.back().id;
  Check(tree.Attach(second, "two", "kit"), "cannot share a folder across projects");
  auto edited = tree;
  const auto roots = tree.Find(first)->roots;
  Check(!edited.SetFolders(first, {"one", "one"}) && !edited.SetFolders(top, {"one"}) && edited == tree,
        "invalid folder edits changed a project or group");
  Check(edited.SetFolders(first, {"two", "three", "one"}) && edited.Find(first)->roots[0] == roots[1] &&
        edited.Find(first)->roots[2] == roots[0] && edited.Valid(), "edit lost custom aliases or root IDs");
  Check(edited.SetFolders(first, {"three"}) && edited.Find(second)->roots == tree.Find(second)->roots &&
        edited.Of(last.value).current.empty(), "edit redirected a chat or affected a shared folder");
  Check(!tree.Detach(first, "one") && tree.Detach(first, "two") && tree.Find(second)->roots.size() == 1,
        "primary removal or shared folder isolation");
  tree.Find(top)->collapsed = true;
  Check(ariamist::ProjectTree::Decode(tree.Encode()) == tree, "project metadata roundtrip failed");
  state->SaveProjects(tree);
  f.Wait([&] { return !state->busy; });
  Check(state->Projects() == tree, "session assignment failed");
  auto search_btn = f.ui.Find(UiSelector::Key("global-search"));
  f.Wait([&] { return search_btn.Exists(); });
  search_btn.Tap();
  auto search = f.ui.Find(UiSelector::Key("project-search"));
  f.Wait([&] { return search.Exists(); });
  search.Tap();
  search.ReplaceText("Nested needle");
  auto match = f.ui.Find(UiSelector::Key("open-" + deep.id.value));
  f.Wait([&] { return match.Exists(); });
  match.Tap();
  f.Wait([&] { return !state->busy && state->active.Get() == deep.id && !search.Exists(); });
  auto filter_btn = f.ui.Find(UiSelector::Key("sidebar-filter"));
  f.Wait([&] { return filter_btn.Exists(); });
  tree.Remove(middle);
  Check(tree.Find(bottom)->parent == top && tree.Valid(), "group promotion");
  tree.Remove(first);
  Check(tree.chats.empty() && tree.Valid(), "orphaned sessions");
  f.Close();
}

void LocaleTest(std::string_view mode, const char* path) {
  Fixture f(false, {}, path);
  auto state = f.state;
  auto& ui = f.ui;
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && !state->busy; });
  auto text = [&ui](const std::string& label) { return ui.Find(UiSelector::Text(label)); };
  auto key = [&ui](const std::string& id) { return ui.Find(UiSelector::Key(id)); };
  if (mode == "locale") {
    f.Wait([&] { return text("Settings").Exists(); });
    key("app-menu").Tap();
    f.Wait([&] { return text("Keyboard shortcuts").Exists(); });
    text("Keyboard shortcuts").Tap();
    f.Wait([&] { return key("shortcut-5").Exists(); });
    ui.Pump(std::chrono::milliseconds(350));
#if defined(__APPLE__)
    constexpr KeyModifiers primary{.meta = true};
#else
    constexpr KeyModifiers primary{.control = true};
#endif
    // Finish the menu dismissal before targeting controls under the popup.
    ui.Pump(std::chrono::milliseconds(350));
    key("shortcut-5").Tap();
    Check(key("shortcut-5").One().focused, "shortcut recorder did not acquire focus");
    ui.PressKey(Key::K, primary);
    f.Wait([&] { return key("shortcut-conflict").Exists(); });
    ui.PressKey(Key::J, primary);
    f.Wait([&] { return !state->busy && !state->Preference("shortcuts").empty(); });
    key("settings-back").Tap();
    f.Wait([&] { return !key("settings-page").Exists(); });
    ui.PressKey(Key::J, primary);
    f.Wait([&] { return key("setting-language").Exists(); });
    key("settings-nav-shortcuts").Tap();
    f.Wait([&] { return key("shortcut-reset").Exists(); });
    key("shortcut-0").Tap();
    ui.PressKey(Key::Backspace);
    f.Wait([&] { return !state->busy && text("Unassigned").Exists(); });
    key("shortcut-reset").Tap();
    f.Wait([&] { return !state->busy && state->Preference("shortcuts").empty(); });
    ui.PressKey(Key::Comma, primary);
    f.Wait([&] { return key("setting-language").Exists(); });
    ui.Pump(std::chrono::milliseconds(350));
#if ARIAMIST_DESKTOP
    Check(!key("setting-minimize-tray").Exists(), "Minimize should always use the system action");
    Check(key("setting-close-action").Exists() && text("Hide to tray").Exists(), "Expected close to tray by default");
#endif
    key("setting-send-mode").Tap();
    f.Wait([&] { return key("send-mode-queue").Exists(); });
    key("send-mode-queue").Tap();
    f.Wait([&] { return !state->busy && state->Preference("send_mode") == "queue" &&
                        !key("send-mode-steer").Exists(); });
    key("setting-compaction").Tap();
    f.Wait([&] { return key("compaction-local").Exists() && key("compaction-model").Exists(); });
    key("compaction-local").Tap();
    f.Wait([&] { return !state->busy && state->Preference("context_compaction") == "local" &&
                        !key("compaction-model").Exists(); });
#if ARIAMIST_DESKTOP
    key("settings-nav-skills").Tap();
    f.Wait([&] { return key("skills-project").Exists(); });
    if (state->PersonalSkillDirectory()) {
      f.Wait([&] { return key("personal-skills-open").Exists(); });
      key("skills-project").Tap();
    }
    f.Wait([&] { return key("skills-open-folder").Exists(); });
    Check(!key("skills-refresh").Exists(), "Skills scanned without a folder");
    key("settings-nav-terminal").Tap();
    f.Wait([&] { return key("setting-default-shell").Exists() && key("setting-default-shell").One().enabled; });
    key("setting-default-shell").Tap();
    f.Wait([&] { return key("shell-0").Exists(); });
    const auto shell = key("shell-0").One().text.value_or("");
    const auto shells = ariamist::desktop::ListShells();
    Check(!shell.empty() && (shell.find_first_of("/\\(") == std::string::npos ||
          std::ranges::count_if(shells, [&](const auto& item) {
            return std::filesystem::path(item.id).filename() == std::filesystem::path(shell).filename();
          }) > 1), "shell menu exposed an unnecessary path");
    Check(!shells.empty() && shell == shells.front().label, "wrong shell label");
    key("shell-0").Tap();
    f.Wait([&] { return !state->busy && !state->Preference("default_shell").empty() &&
                        !key("shell-system").Exists(); });
    Check(state->Preference("default_shell") == shells.front().id, "shell executable path lost");
    if (!shells.front().aliases.empty()) {
      state->SetPreference("default_shell", shells.front().aliases.front());
      f.Wait([&] { return !state->busy && state->Preference("default_shell") == shells.front().aliases.front(); });
      Check(key("shell-0").One().text == shell && !key("shell-missing").Exists() &&
            !key("shell-missing-banner").Exists(), "shell alias marked missing");
    }
    key("settings-nav-about").Tap();
    f.Wait([&] { return key("update-action").Exists(); });
    Check(key("update-action").One().enabled && text("Check for updates").Exists(), "missing desktop updater");
    Check(text("Ariamist " ARIAMIST_VERSION).Exists(), "wrong app version");
#endif
    key("settings-nav-mcp").Tap();
    f.Wait([&] { return key("mcp-settings").Exists(); });
    key("mcp-settings").Tap();
    f.Wait([&] { return key("mcp-url").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    Check(!key("mcp-stdio").Exists() && !key("mcp-connect").One().enabled, "unguarded MCP transport");
    key("mcp-url").Tap();
    key("mcp-url").ReplaceText("http://example.invalid/mcp");
    ui.Pump();
    key("mcp-connect").Tap();
    f.Wait([&] { return key("mcp-error").Exists(); });
    Check(text("Retry").Exists(), "MCP retry unavailable");
    key("mcp-close").Tap();
    f.Wait([&] { return !key("mcp-url").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    key("settings-nav-general").Tap();
    f.Wait([&] { return key("setting-language").Exists(); });
    key("setting-language").Tap();
    f.Wait([&] { return key("lang-zh").Exists(); });
    key("lang-zh").Tap();
    f.Wait([&] { return !state->busy && state->Preference("language") == "zh"; });
    f.Wait([&] { return text("返回对话").Exists(); });
    f.Wait([&] { return !key("lang-en").Exists(); });
#if ARIAMIST_DESKTOP
    key("settings-nav-mcp").Tap();
    f.Wait([&] { return text("管理 MCP 服务").Exists(); });
    key("settings-nav-about").Tap();
    f.Wait([&] { return text("检查更新").Exists(); });
#endif
    key("settings-back").Tap();
    ui.Pump(std::chrono::milliseconds(400));
    f.Wait([&] { return text("项目").Exists() && text("设置").Count() == 1; });
    key("toggle-sidebar").Tap();
    f.Wait([&] { return !state->busy && !text("设置").Exists(); });
    state->SetPreference("appearance", "dark");
    f.Wait([&] { return !state->busy; });
  } else {
    Check(state->Preference("send_mode") == "queue", "lost send mode on restart");
    Check(state->Preference("context_compaction") == "local", "lost compaction mode on restart");
    Check(state->Preference("language") == "zh" && state->Preference("sidebar") == "hidden" &&
          state->Preference("appearance") == "dark", "lost locale or appearance settings");
    f.Wait([&] { return text("新对话").Exists() && key("composer").Exists(); });
    ui.SetWindowMetrics({.viewport = {480, 600}});
    ui.Pump();
    Check(text("新对话").One().in_viewport && key("composer").One().in_viewport, "compact view clipped");
    key("toggle-sidebar").Tap();
    f.Wait([&] { return text("设置").Exists(); });
    Check(text("设置").One().in_viewport, "compact settings out of view");
    ui.SetWindowMetrics({.viewport = {480, 360}});
    ui.Pump();
    text("设置").Tap();
    f.Wait([&] { return key("settings-nav-models").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    Check(!text("添加供应商").Exists(), "add model button should only appear in models section");
    key("settings-nav-models").Tap();
    f.Wait([&] { return text("添加供应商").Exists(); });
    f.Wait([&] { return key("provider-gallery").Exists() && key("provider-search").One().in_viewport; });
    ui.Pump(std::chrono::milliseconds(400));
    Check(key("settings-back").One().in_viewport && !text("保存").Exists() && !text("关闭").Exists(),
          "Compact provider navigation clipped or old footer still visible");
    key("settings-back").Tap();
    f.Wait([&] { return !key("settings-page").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    if (!key("composer").Exists()) key("toggle-sidebar").Tap();
    f.Wait([&] { return key("composer").Exists(); });
    ui.SetWindowMetrics({.viewport = {480, 600}});
    ui.Pump();
    state->SetPreference("language", "system");
    f.Wait([&] { return !state->busy; });
    ui.UpdateResourceConfiguration({.locale = Locale::FromLanguageTag("zh-CN")});
    f.Wait([&] { return text("新对话").Exists(); });
    ui.UpdateResourceConfiguration({.locale = Locale::FromLanguageTag("en-US")});
    f.Wait([&] { return text("New conversation").Exists(); });
    f.Send();
    f.Wait([&] { return text("Echo: hello").Exists(); });
  }
  f.Close();
}

void SubagentHistoryTest(const char* path) {
  Fixture f(false, {}, path);
  auto add = f.ui.Find(UiSelector::Key("composer-add"));
  auto activity = f.ui.Find(UiSelector::Text("Agent activity"));
  f.Wait([&] { return add.Exists() && !f.state->busy; });
  Check(!f.ui.Find(UiSelector::Key("agents")).Exists(), "Unexpected sidebar preset button");
  add.Tap();
  f.Wait([&] { return activity.Exists(); });
  f.ui.Pump(std::chrono::milliseconds(400));
  activity.Tap();
  f.Wait([&] {
    return f.ui.Find(UiSelector::Text("Review sample")).Exists() &&
           f.ui.Find(UiSelector::Text("Review sample complete")).Exists();
  });
  f.ui.Pump(std::chrono::milliseconds(400));
  f.ui.Find(UiSelector::Text("Done")).Tap();
  auto settings = f.ui.Find(UiSelector::Key("sidebar-settings"));
  f.Wait([&] { return settings.Exists() && !activity.Exists(); });
  f.ui.Pump(std::chrono::milliseconds(400));
  settings.Tap();
  auto models = f.ui.Find(UiSelector::Key("settings-nav-models"));
  f.Wait([&] { return models.Exists(); });
  models.Tap();
  auto presets = f.ui.Find(UiSelector::Key("settings-presets"));
  f.Wait([&] { return presets.Exists() && presets.One().in_viewport; });
  presets.Tap();
  f.Wait([&] { return f.ui.Find(UiSelector::Key("preset-add")).Exists(); });
  f.Close();
}

void DeleteDialogTest() {
  Fixture f;
  auto state = f.state;
  f.Wait([&] { return state->sessions->size() == 1; });
  auto id = state->active.Get();
  auto button = f.ui.Find(UiSelector::Key("actions-" + id.value));
  auto confirm = f.ui.Find(UiSelector::AllOf(UiSelector::Text("Delete"), UiSelector::Enabled(true)));
  auto cancel = f.ui.Find(UiSelector::Text("Cancel"));
  for (bool remove : {false, true}) {
    f.Wait([&] { return button.Exists(); });
    if (!remove) {
      for (int i = 0; i < 16 && !button.One().focused; ++i) f.ui.PressKey(Key::Tab);
      Check(button.One().focused, "chat actions unreachable by keyboard");
      f.ui.PressKey(Key::Enter);
    } else {
      const auto row = f.ui.Find(UiSelector::Key("row-" + id.value)).One().bounds;
      const auto before = button.One().bounds;
      const auto y = row.y + row.height * 0.5F;
      for (const float x : {row.x + 4.0F, row.x + row.width * 0.5F, before.x + before.width * 0.5F}) {
        f.ui.SendPointer({.type = PointerEventType::Move, .position = {x, y}, .device_kind = PointerDeviceKind::Mouse});
        f.ui.Pump();
        Check(button.One().bounds == before, "chat actions shifted on hover");
      }
      button.Tap({.device_kind = PointerDeviceKind::Mouse});
    }
    f.Wait([&] { return confirm.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    confirm.Tap();
    f.Wait([&] { return cancel.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    if (remove) confirm.Tap();
    else cancel.Tap();
    f.ui.Pump(std::chrono::milliseconds(400));
    f.Wait([&] { return !state->busy && !cancel.Exists(); });
    Check((state->active.Get() != id) == remove, "delete confirmation ignored");
  }
  f.Close();
}

void SkillSettingsTest(const char* path) {
  Fixture f(false, {}, path, {1080, 760}, false, {}, true);
  auto state = f.state;
  auto key = [&](const std::string& id) { return f.ui.Find(UiSelector::Key(id)); };
  auto tap = [&](const std::string& id) {
    f.Wait([&] { return key(id).Exists() && key(id).One().in_viewport && key(id).One().enabled; });
    key(id).Tap();
  };
  f.Wait([&] { return !state->busy && state->Folder() && state->Folder()->supported; });
  auto folder = *state->Folder();
  tap("sidebar-settings");
  tap("settings-nav-skills");
  f.Wait([&] { return key("folder-read").Exists(); });
  Check(!key("skills-refresh").Exists(), "Skill settings bypassed authorization");
  tap("skills-personal");
  f.Wait([&] { return key("personal-skills-open").Exists() && key("skill-enabled-format").Exists(); });
  Check(state->SkillEnabled({}, "format") && !state->SkillEnabled(folder.id, "format"),
        "Personal and folder settings collided");
  tap("skill-preview-format");
  f.Wait([&] { return key("skill-instructions-format").Exists(); });
  Check(key("skill-instructions-format").One().text == "personal-preview", "Leaked project skill preview");
  tap("skill-enabled-format");
  f.Wait([&] { return !state->busy && !state->SkillEnabled({}, "format"); });
  tap("skills-project");
  f.Wait([&] { return key("folder-read").Exists(); });
  state->SetFolderRead(folder, true);
  f.Wait([&] { return !state->busy && key("skill-enabled-format").Exists(); });
  Check(!state->SkillEnabled(folder.id, "format"), "Disabled skill setting not restored");
  tap("skill-preview-format");
  f.Wait([&] { return key("skill-instructions-format").Exists(); });
  Check(!key("skill-use-format").Exists(), "Offered disabled skill to composer");
  tap("skill-enabled-format");
  f.Wait([&] { return !state->busy && state->SkillEnabled(folder.id, "format"); });
  tap("skills-search");
  key("skills-search").ReplaceText("Form");
  f.Wait([&] { return key("skill-row-format").Exists() && !key("skill-row-unselected").Exists(); });
  tap("skills-refresh");
  f.Wait([&] { return key("skill-row-format").Exists(); });
  if (!key("skill-use-format").Exists()) tap("skill-preview-format");
  tap("skill-use-format");
  f.Wait([&] { return !key("settings-page").Exists(); });
  tap("sidebar-settings");
  tap("settings-nav-skills");
  tap("skill-enabled-format");
  f.Wait([&] { return !state->busy && !state->SkillEnabled(folder.id, "format"); });
  tap("settings-back");
  tap("remove-blocked-skill");
  f.Wait([&] { return !key("remove-blocked-skill").Exists(); });
  f.Close();
}

void ShellLogTest(const char* path, std::string call) {
  Fixture f(false, {}, path);
  auto state = f.state;
  auto& ui = f.ui;
  auto key = [&](std::string name) { return ui.Find(UiSelector::Key(name)); };
  f.Wait([&] { return !state->busy && state->conversation.Get() && state->conversation.Get()->Snapshot(); });
  f.Wait([&] { return key("agent-chat-history").Exists(); });
  ui.Pump(std::chrono::milliseconds(350));
  auto toggle = key("agent-chat-history").ScrollUntil(UiSelector::Key("chat-tool-toggle/" + call),
      {.step = {0, -260}, .maximum_steps = 50});
  toggle.Tap();
  f.Wait([&] { return key("shell-output/" + call).Exists(); });
  Check(key("shell-command/" + call).One().text.value_or("").contains("exit 7") &&
        key("shell-output/" + call).One().text == "shell-fail" && key("shell-copy/" + call).Exists(),
        "History did not show the approved command and captured output");
  f.Close();
}

void ScheduleTest(const char* path) {
  Fixture f(false, {}, path);
  auto state = f.state;
  auto key = [&](const std::string& id) { return f.ui.Find(UiSelector::Key(id)); };
  auto tap = [&](const std::string& id) {
    f.Wait([&] { return key(id).Exists() && key(id).One().in_viewport; });
    f.ui.Pump(std::chrono::milliseconds(300));
    key(id).Tap();
  };
  f.Wait([&] { return !state->busy && !state->sessions->empty(); });
  const auto target = state->active.Get();
  tap("toggle-right-sidebar");
  f.WaitForTools();
  tap("right-tab-close-1");
  f.Wait([&] { return !key("right-tab-1").Exists() && !state->Preference("right_sidebar/" + target.value).empty(); });
  tap("sidebar-settings");
  Check(!key("toggle-sidebar").Exists() && !key("toggle-right-sidebar").Exists() &&
        !key("setting-sidebar").Exists() && !key("setting-right-sidebar").Exists(), "Settings sidebar toggles");
  tap("settings-nav-schedules");
  tap("schedule-add");
  tap("schedule-prompt");
  key("schedule-prompt").ReplaceText("send once");
  tap("schedule-save");
  f.Wait([&] { return !state->busy && state->Schedules().size() == 1 && !key("schedule-save").Exists(); });
  auto once = state->Schedules().front();
  Check(once.session == target.value && once.enabled && !once.interval_minutes &&
        once.due > std::time(nullptr), "Unexpected schedule defaults");
  tap("settings-back");
  f.Wait([&] { return !key("settings-page").Exists(); });
  state->NewChat();
  f.Wait([&] { return !state->busy && state->active.Get() != target; });
  const auto foreground = state->active.Get();
  Check(!key("right-tab-add").Exists(), "New session inherited previous tools");
  tap("toggle-right-sidebar");
  f.Wait([&] { return key("right-tab-1").Exists(); });
  once.due = std::time(nullptr) - 1;
  state->SaveSchedule(once);
  f.Wait([&] { return !state->busy && state->Schedules().front().status == "sent"; });
  Check(!state->Schedules().front().enabled, "One-shot task remained active");
  state->SaveSchedule({{}, target.value, "repeat", std::time(nullptr) - 605, 1});
  f.Wait([&] { return !state->busy && state->Schedules().back().status == "sent" && state->Schedules().size() == 2; });
  auto repeat = state->Schedules().back();
  Check(repeat.enabled && repeat.due > std::time(nullptr) && repeat.due <= std::time(nullptr) + 60 &&
        state->active.Get() == foreground, "Schedule stole focus or replayed missed intervals");
  repeat.enabled = false;
  state->SaveSchedule(repeat);
  f.Wait([&] { return !state->busy && !state->Schedules().back().enabled; });
  state->RemoveSchedule(once.id);
  f.Wait([&] { return !state->busy && state->Schedules().size() == 1; });
  state->Open(target);
  f.Wait([&] {
    auto snapshot = state->conversation.Get()->Snapshot();
    return !state->busy && snapshot && !snapshot->summary.active_run && snapshot->runs.size() == 2;
  });
  f.Wait([&] { return key("right-tab-2").Exists() && !key("right-tab-1").Exists(); });
  tap("sidebar-settings");
  tap("settings-nav-usage");
  f.Wait([&] { return key("usage-report").Exists(); });
  Check(key("usage-trend").Exists() && key("usage-share").Exists(), "Missing usage charts");
  tap("usage-month");
  tap("usage-tokens");
  tap("usage-week");
  tap("usage-calls");
  std::optional<ariamist::UsageReport> usage;
  f.tasks.Launch([&]() -> Task<void> { usage = co_await state->ReadUsage(); });
  f.Wait([&] { return usage.has_value(); });
  Check(!usage->incomplete && usage->sessions == 2 && usage->total.runs == 2 &&
        usage->total.tokens.model_turns == 2 && usage->models.size() == 1 &&
        usage->models.begin()->second.runs == 2, "Incorrect scheduled usage totals");
  std::uint64_t runs = 0, calls = 0;
  for (const auto& [day, daily] : usage->days) {
    Check(day <= usage->today && day >= usage->today - 1, "Wrong date for scheduled usage");
    runs += daily.runs;
    calls += daily.tokens.model_turns;
  }
  Check(runs == 2 && calls == 2, "Incorrect daily usage totals");
  Check(state->active.Get() == target, "Usage scan switched sessions");
  f.Close();
}

void ProviderTest(const char* path) {
  Check(ariamist::EffortShortcut("N K B Shift+B L , Shift+K") == ariamist::EffortShortcut("") &&
        ariamist::EffortShortcut("T K B Shift+B L , Shift+K").empty(),
        "Effort shortcut conflicted with a legacy binding");
  Fixture f(false, {}, path);
  auto state = f.state;
  auto& ui = f.ui;
  auto key = [&](const std::string& name) { return ui.Find(UiSelector::Key(name)); };
  auto tap = [&](const std::string& name, std::source_location at = std::source_location::current()) {
    f.Wait([&] { return key(name).Exists() && key(name).One().in_viewport; }, at);
    ui.Pump(std::chrono::milliseconds(250));
    key(name).Tap();
  };
  f.Wait([&] { return !state->busy && !state->sessions->empty(); });
  tap("sidebar-settings");
  tap("settings-nav-models");
  f.Wait([&] { return key("provider-list").Exists(); });
  Check(key("provider-divider").One().bounds.height > 100, "missing vertical provider divider");
  const auto list = key("provider-list").One().bounds;
  Check(list.x > 0 && list.x + list.width <= key("settings-detail").One().bounds.x + 0.5F,
        "provider navigation overlaps detail pane");
  tap("add-model");
  tap("model-provider-custom");
  Check(key("settings-page").Find(UiSelector::Key("provider-editor")).Exists(), "Desktop provider not embedded");
  Check(!key("provider-save").Exists() && !key("provider-close").Exists() && !key("probe").Exists(),
        "Provider footer is still present");
  tap("model-url");
  key("model-url").ReplaceText(std::string(std::getenv("ARIAMIST_TEST_URL")) + "/catalog/chat/completions");
  tap("model-secret");
  key("model-secret").ReplaceText(std::getenv("ARIAMIST_TEST_TOKEN"));
  ui.Pump();
  for (const auto* wire : {"model-wire-messages", "model-wire-chat-completions"}) {
    tap("model-protocol-select");
    f.Wait([&] { return key(wire).Exists() && key(wire).One().enabled; });
    tap(wire);
    ui.Pump(std::chrono::milliseconds(350));
    Check(key("fetch-models").One().enabled, "Protocol change lost the API key");
  }
  const auto area = key("model-secret").One().bounds;
  ui.SendScroll({.position = {area.x + 12, area.y + 5}, .delta_y = 260});
  ui.Pump(std::chrono::milliseconds(400));
  Check(key("fetch-models").One().enabled, "Model lookup button disabled");
  tap("fetch-models");
  tap("provider-pick/alpha");
  tap("provider-pick/beta");
  tap("apply-models");
  f.Wait([&] { return key("provider-model/alpha").Exists() && key("provider-model/beta").Exists(); });
  f.Wait([&] { return !key("apply-models").Exists(); });
  Check(!key("model-context-window").Exists() && !key("model-max-output").Exists() &&
        !key("model-images").Exists(), "Provider still shows shared model options");
  auto expand = [&](const std::string& id) {
    tap("provider-model/" + id);
    f.Wait([&] { return key("model-options/" + id).Exists(); });
    const auto row = key("provider-model/" + id).One().bounds;
    ui.SendScroll({.position = {row.x + 10, row.y + 8}, .delta_y = 420});
    ui.Pump(std::chrono::milliseconds(400));
  };
  auto set_limit = [&](const std::string& field, const std::string& value) {
    tap(field);
    key(field).ReplaceText(value);
    ui.Pump();
  };
  tap("model-enabled/alpha");
  expand("alpha");
  set_limit("model-context-window", "65536");
  set_limit("model-max-output", "8192");
  tap("model-images");
  tap("provider-model/alpha");
  expand("beta");
  Check(key("model-context-window").One().value == "" && key("model-max-output").One().value == "",
        "New model inherited another model's limits");
  set_limit("model-context-window", "32768");
  set_limit("model-max-output", "32768");
  tap("provider-model/beta");
  f.Wait([&] { return key("model-error/beta").Exists(); });
  Check(!key("probe/beta").One().enabled && key("probe/alpha").One().enabled, "Invalid limits leaked across rows");
  tap("settings-nav-general");
  auto keep = ui.Find(UiSelector::Text("Keep editing"));
  f.Wait([&] { return keep.Exists(); });
  keep.Tap();
  f.Wait([&] { return !keep.Exists() && key("model-error/beta").Exists(); });
  expand("beta");
  set_limit("model-max-output", "4096");
  f.Wait([&] { return key("effort-medium").Exists(); });
  Check(!key("effort-xhigh").Exists(), "Wrong model levels");
  tap("effort-medium");
  tap("provider-custom-effort");
  key("provider-custom-effort").ReplaceText("turbo");
  tap("add-effort");
  f.Wait([&] { return key("effort-turbo").Count() == 1; });
  tap("provider-model/beta");
  f.Wait([&] { return !key("model-options/beta").Exists(); });
  Check(key("probe/beta").One().enabled, "Valid draft probe is disabled");
  tap("probe/beta");
  // UiTest lacks a native HTTP transport. The failure belongs to the clicked row.
  f.Wait([&] { return !state->busy && state->notice.Get() == ariamist::ModelNotice::Failed; });
  Check(key("probe-result/beta").Exists() && !key("probe-result/alpha").Exists(),
        "Testing did not target the selected draft");
  tap("provider-model/beta");
  tap("fetch-models");
  tap("apply-models");
  f.Wait([&] { return !key("apply-models").Exists(); });
  Check(key("effort-turbo").Count() == 1, "Refreshing the catalog lost a custom effort");
  ui.Pump(std::chrono::seconds(1));
  f.Wait([&] { return !state->busy && !state->Providers().empty() &&
                      state->Providers().front().info.custom_efforts.contains("beta"); });
  Check(!key("provider-edit").Exists() && key("model-name").Exists(), "Autosave left the editor");
  tap("settings-nav-general");
  tap("settings-nav-models");
  f.Wait([&] { return key("provider-model/alpha").Exists(); });
  Check(state->Providers().size() == 1 && state->Providers().front().models.size() == 2,
        "Multiple IDs did not become one provider");
  const auto saved_models = state->Providers().front().models;
  for (const auto& model : saved_models) {
    const bool alpha = model.endpoint.model == "alpha";
    Check(state->Disabled(model.ref.id) == alpha, "Initial model switch was not saved");
    if (alpha) {
      tap("model-enabled/alpha");
      f.Wait([&] { return !state->busy && !state->Disabled(model.ref.id); });
      tap("probe/alpha");
      f.Wait([&] { return !state->busy && state->notice.Get() == ariamist::ModelNotice::Failed &&
                           key("probe-result/alpha").Exists(); });
    }
    Check(model.context_window == (alpha ? 65536U : 32768U) &&
          model.max_output_tokens == (alpha ? 8192U : 4096U) && model.image_input == alpha,
          "Provider save mixed model limits or image input");
  }
  Check(key("provider-select/" + state->Providers().front().info.id).One().in_viewport,
        "new provider absent from side list");
  Check(!key("provider-default").Exists() &&
        !key("make-default/" + state->Providers().front().models.front().ref.id.value).Exists(),
        "provider settings still contain default model controls");
  Check(state->next->model->id.value == "ariamist.echo", "Adding a provider changed the open chat");
  tap("fetch-balance");
  f.Wait([&] { return ui.Find(UiSelector::Text("10.5 CNY")).Exists(); });
  Check(!key("provider-edit").Exists(), "Unexpected intermediate provider page");
  Check(key("provider-model/alpha").Exists() && key("provider-model/beta").Exists(), "Provider editor lost IDs");
  tap("provider-model/beta");
  f.Wait([&] { return key("effort-turbo").Exists() && key("effort-medium").Exists(); });
  Check(key("model-context-window").One().value == "32768" && key("model-max-output").One().value == "4096",
        "Reopening provider lost beta limits");
  tap("provider-model/alpha");
  f.Wait([&] { return key("model-options/alpha").Exists(); });
  Check(key("model-context-window").One().value == "65536" && key("model-max-output").One().value == "8192",
        "Reopening provider lost alpha limits");
  Check(!state->Providers().front().info.EffortEnabled("beta", "medium"), "Disabled level not saved");
  Check(state->Providers().front().info.efforts.size() == 2, "Missing fetched reasoning levels");
  auto text = [&](const std::string& name) { return ui.Find(UiSelector::Text(name)); };
  auto pick = [&](const std::string& label, std::source_location at = std::source_location::current()) {
    auto item = key(key("provider-model-menu").Exists() ? "provider-model-menu" : "model-popup")
        .Find(UiSelector::Text(label));
    f.Wait([&] { return item.Count() == 1 && item.One().in_viewport; }, at);
    ui.Pump(std::chrono::milliseconds(250));
    item.Tap();
    f.Wait([&] { return !state->busy; }, at);
    ui.Pump(std::chrono::milliseconds(250));
    Check(key("model-popup").Exists() && key("model-popup").One().enabled, "Selection closed the combined picker");
  };
  const auto alpha_version = std::ranges::find_if(saved_models, [](const auto& m) {
    return m.endpoint.model == "alpha";
  })->ref.version;
  const auto beta_version = std::ranges::find_if(saved_models, [](const auto& m) {
    return m.endpoint.model == "beta";
  })->ref.version;
  tap("settings-back");
  f.Wait([&] { return !key("settings-page").Exists(); });
  tap("model-picker");
  Check(!text("Use default").Exists(), "Default model item still in menu");
  const auto group = std::string(std::getenv("ARIAMIST_TEST_URL")) + "/catalog";
  const auto group_key = "picker-provider/" + state->Providers().front().info.id;
  f.Wait([&] { return key(group_key).Exists(); });
  Check(!key("model-popup").Find(UiSelector::Text("alpha")).Exists(), "Provider expanded inline");
  const auto provider_row = key(group_key).One().bounds;
  const auto hover = [&](Rect row) {
    ui.SendPointer({.type = PointerEventType::Move, .pointer_id = 1,
                    .position = {row.x + 12, row.y + 8}, .device_kind = PointerDeviceKind::Mouse});
    ui.Pump();
  };
  const auto original_model = state->next->model;
  hover(provider_row);
  f.Wait([&] { return key("provider-model-menu").Exists(); });
  ui.Pump(std::chrono::milliseconds(250));
  hover(key("provider-model-menu").One().bounds);
  ui.Pump(std::chrono::milliseconds(300));
  Check(key("provider-model-menu").Exists(), "Moving into the submenu dismissed it");
  hover(key("picker-layout").One().bounds);
  f.Wait([&] { return !key("provider-model-menu").Exists(); });
  Check(key("model-popup").Exists() && state->next->model == original_model, "Hover changed the model or closed the picker");
  hover(provider_row);
  f.Wait([&] { return key("provider-model-menu").Exists(); });
  pick("alpha");
  f.Wait([&] { return !state->busy && state->model_label.Get() == "alpha" &&
                      state->next->model && state->next->model->version == alpha_version; });
  f.Wait([&] { return key("picker-effort").Exists() && key("effort-slider").Exists(); });
  ui.PressKey(Key::Escape);
  f.Wait([&] { return !key("model-popup").Exists(); });
  const auto send = key("chat-send/Send").One().bounds;
  for (const auto* action : {"composer-add", "composer-context", "permissions-button", "voice-button", "chat-send/Send"}) {
    const auto slot = key(action).One().bounds;
    Check(std::abs(slot.width - ariamist::kComposerActionSize) <= 0.5F &&
          std::abs(slot.height - ariamist::kComposerActionSize) <= 0.5F &&
          std::abs(slot.y - send.y) <= 0.5F, "composer icons must occupy equal aligned slots");
  }
  Check(std::abs(key("model-picker").One().bounds.height - ariamist::kComposerActionSize) <= 0.5F &&
        !key("effort-picker").Exists(), "Expected one combined composer picker");
  const auto labels = key("model-picker").Find(UiSelector::Type<Text>()).All();
  Check(labels.size() == 2 && labels[1].bounds.x > labels[0].bounds.x + labels[0].bounds.width &&
        !key("model-picker").Find(UiSelector::Type<Image>()).Exists(),
        "model picker should display only the model and effort with a space between them");
  auto effort_is = [&](const std::string& name) {
    return key("effort-value").Exists() && key("effort-value").One().text == name;
  };
  auto pick_effort = [&](float fraction, const std::string& name) {
    ui.Pump(std::chrono::milliseconds(250));
    const auto bounds = key("effort-slider").One().bounds;
    ui.TapAt({bounds.x + bounds.width * fraction, bounds.y + bounds.height / 2});
    f.Wait([&] { return !state->busy && effort_is(name); });
  };
  auto close_picker = [&] {
    Check(key("effort-slider").Exists(), "Switching effort closed the popup");
    ui.TapAt({110, 320});
    f.Wait([&] { return !key("model-popup").Exists(); });
  };
  auto editor = key("composer");
  tap("composer");
  f.Wait([&] { return editor.One().focused; });
  editor.ReplaceText("Keep this draft");
  ui.Pump();
  const auto editor_bounds = editor.One().bounds;
  const auto picker_bounds = key("model-picker").One().bounds;
  auto check_composer = [&] {
    Check(editor.One().value == "Keep this draft" && editor.One().bounds == editor_bounds &&
          key("model-picker").One().bounds == picker_bounds, "effort change shifted the composer or reset its draft");
    Check(key("model-picker").One().enabled &&
          key("composer-add").One().enabled, "effort change disabled the toolbar");
  };
  tap("model-picker");
  f.Wait([&] { return effort_is("Auto"); });
  Check(key("effort-shortcut").Exists(), "Missing effort shortcut");
  Check(!text("Custom…").Exists() && !key("custom-effort").Exists(), "Chat offers custom effort editing");
  ui.Pump(std::chrono::milliseconds(250));
  const auto track = key("effort-slider").One().bounds;
  Check(track.height >= 42 && track.width > track.height * 4, "Expected a wide touch slider");
  // Hold the pending frame explicitly. A fast SQLite commit can otherwise finish
  // before the test observes HuxerUI's disabled opacity on the popup controls.
  const auto panel = key("model-popup").One().bounds;
  const auto chosen = key(group_key);
  const auto local = key("picker-model/ariamist.echo");
  const auto layout = key("picker-layout");
  state->pending_effort = std::string("low");
  state->busy = true;
  ui.Pump();
  Check(effort_is("Low") && chosen.One().enabled && local.One().enabled && layout.One().enabled,
        "saving effort dimmed the model list or grouping button");
  Check(key("model-popup").One().bounds == panel && key("effort-slider").One().bounds == track,
        "saving effort shifted the model popup");
  state->pending_effort = std::nullopt;
  state->busy = false;
  ui.Pump();
  Check(effort_is("Auto") && key("model-popup").One().bounds == panel, "effort rollback shifted the popup");
  const float y = track.y + track.height / 2;
  PointerEvent drag{.type = PointerEventType::Down, .pointer_id = 7, .position = {track.x + 8, y},
      .device_kind = PointerDeviceKind::Touch, .changed_button = PointerButton::Primary,
      .pressed_buttons = PointerButton::Primary};
  ui.SendPointer(drag);
  ui.Pump();
  drag.type = PointerEventType::Move;
  drag.changed_button = PointerButton::None;
  drag.position.x = track.x + track.width / 2;
  ui.SendPointer(drag);
  f.Wait([&] { return effort_is("Low"); });
  Check(state->SelectedModel()->reasoning_effort.empty(), "Preview wrote an intermediate effort");
  drag.type = PointerEventType::Cancel;
  drag.pressed_buttons = PointerButton::None;
  ui.SendPointer(drag);
  f.Wait([&] { return effort_is("Auto"); });
  ui.Drag({track.x + 8, y}, {track.x + track.width - 8, y});
  check_composer();
  f.Wait([&] { return !state->busy && state->model_label.Get() == "alpha" &&
                      state->next->model && state->next->model->version == alpha_version + 1; });
  check_composer();
  Check(state->SelectedModel()->reasoning_effort == "xhigh", "Drag failed to commit the last level");
#if defined(__APPLE__)
  ui.PressKey(Key::T, {.meta = true});
#else
  ui.PressKey(Key::T, {.control = true});
#endif
  f.Wait([&] { return !state->busy && effort_is("Auto"); });
  check_composer();
  Check(state->SelectedModel()->reasoning_effort.empty(), "Auto did not clear effort");
  pick_effort(0.95F, "xhigh");
  Check(std::abs(key("effort-slider").One().bounds.x - track.x) <= 0.5F, "Effort slider moved between choices");
  close_picker();
  check_composer();
  tap("composer");
  f.Wait([&] { return editor.One().focused; });
#if defined(__APPLE__)
  ui.PressKey(Key::T, {.meta = true});
#else
  ui.PressKey(Key::T, {.control = true});
#endif
  f.Wait([&] { return !state->busy && state->SelectedModel()->reasoning_effort.empty(); });
  check_composer();
  Check(editor.One().focused, "changing effort via shortcut dropped text input focus");
  tap("model-picker");
  f.Wait([&] { return effort_is("Auto"); });
  pick_effort(0.95F, "xhigh");
  pick("Show flat list");
  f.Wait([&] { return !state->busy && state->Preference("model_layout") == "flat"; });
  pick("beta");
  f.Wait([&] { return !state->busy && state->model_label.Get() == "beta" &&
                      state->next->model && state->next->model->version == beta_version; });
  f.Wait([&] { return effort_is("Auto"); });
  const auto slider = ui.FindSemantics(UiSemanticSelector::Role(SemanticRole::Slider)).One();
  Check(slider.range && slider.range->maximum == 2, "Disabled or unrelated efforts leaked into the slider");
  pick_effort(0.95F, "turbo");
  pick("alpha");
  Check(effort_is("xhigh"), "Returning to alpha lost its effort");
  pick("Echo (local)");
  Check(!key("effort-slider").Exists(), "Local echo retained another model's effort");
  pick("beta");
  Check(effort_is("turbo") && editor.One().value == "Keep this draft", "Model switch lost effort or draft");
  f.Wait([&] { return !state->busy && state->model_label.Get() == "beta" &&
                      state->next->model && state->next->model->version == beta_version + 1; });
  for (const auto& model : state->Models()) {
    if (model.endpoint.model == "alpha") Check(model.reasoning_effort == "xhigh", "Changed another model");
    if (model.endpoint.model == "beta") Check(model.reasoning_effort == "turbo", "Custom effort missing");
  }
  pick("Group by provider");
  f.Wait([&] { return !state->busy && state->Preference("model_layout") == "grouped"; });
  pick(group);
  f.Wait([&] { return key("provider-model-menu").Exists(); });
  pick("beta");
  close_picker();
  tap("composer");
  f.Wait([&] { return editor.One().focused; });
  editor.ReplaceText("");

  const auto first = state->Providers().front();
  const auto previous = state->active.Get();
  const auto original = *state->SelectedModel();
  auto extra = original;
  extra.ref = {};
  extra.credential_ref.clear();
  extra.reasoning_effort.clear();
  state->SaveProvider({{.name = "Second provider"}, {extra}}, std::getenv("ARIAMIST_TEST_TOKEN"));
  f.Wait([&] { return !state->busy && state->Providers().size() == 2; });
  const auto accounts = state->Providers();
  const auto& second = accounts[0].info.id == first.info.id ? accounts[1] : accounts[0];
  tap("model-picker");
  const auto second_group = "picker-provider/" + second.info.id;
  f.Wait([&] { return key(group_key).Exists() && key(second_group).Exists(); });
  ui.Pump(std::chrono::milliseconds(250));
  hover(key(group_key).One().bounds);
  f.Wait([&] { return key("picker-model/" + original.ref.id.value).Exists(); });
  hover(key(second_group).One().bounds);
  const auto second_model = "picker-model/" + second.models.front().ref.id.value;
  f.Wait([&] { return key(second_model).Exists(); });
  ui.Pump(std::chrono::milliseconds(300));
  Check(key(second_model).Exists() && state->next->model == original.ref, "Provider hover did not keep the new submenu open");
  hover(key("picker-layout").One().bounds);
  f.Wait([&] { return !key("provider-model-menu").Exists(); });
  close_picker();
  state->NewChat();
  f.Wait([&] { return !state->busy && state->active.Get() != previous; });
  state->SelectModel(second.models.front().ref.id, "low");
  f.Wait([&] { return !state->busy; });
  Check(state->SelectedModel()->credential_ref == second.models.front().credential_ref &&
        state->SelectedModel()->reasoning_effort == "low", "Same-name model selected the wrong provider");
  state->Open(previous);
  f.Wait([&] { return !state->busy && state->active.Get() == previous; });
  Check(state->next->model == original.ref && state->SelectedModel()->reasoning_effort == "turbo",
        "A same-name model from another provider changed the original chat");
  tap("sidebar-settings");
  tap("settings-nav-models");
  tap("provider-select/" + first.info.id);
  tap("remove-model/alpha");
  tap("provider-select/" + second.info.id);
  f.Wait([&] { return keep.Exists(); });
  keep.Tap();
  f.Wait([&] { return !keep.Exists() && key("provider-model/beta").Exists(); });
  Check(state->Providers().size() == 2 && state->Models().size() == 4, "Cancel removed a saved model");
  tap("model-name");
  key("model-name").ReplaceText("alpha");
  tap("add-model-id");
  tap("provider-select/" + second.info.id);
  f.Wait([&] { return key("provider-account").Exists() && key("provider-account").One().value == "Second provider"; });
  tap("model-enabled/beta");
  f.Wait([&] { return !state->busy && state->Disabled(second.models.front().ref.id); });
  Check(key("provider-model/beta").One().enabled && state->Models().size() == 3,
        "Disabled provider is not editable or its model is still selectable");
  Check(!key("provider-model/alpha").Exists(), "another provider leaked into details");
  ui.SetWindowMetrics({.viewport = {480, 720}});
  f.Wait([&] { return key("provider-picker").Exists() && !key("provider-list").Exists() &&
                      key("provider-account").Exists(); });
  Check(key("provider-account").One().value == "Second provider", "resize lost provider selection");
  Check(key("provider-id").One().text == second.info.id, "Missing stable provider ID");
  const auto before = state->Providers();
  tap("provider-account");
  key("provider-account").ReplaceText("Renamed");
  ui.Pump();
  ui.Pump(std::chrono::seconds(1));
  f.Wait([&] { return !state->busy && std::ranges::any_of(state->Providers(), [&](const auto& row) {
    return row.info.id == second.info.id && row.info.name == "Renamed";
  }); });
  const auto after = state->Providers();
  Check(std::ranges::equal(before, after, [](const auto& a, const auto& b) {
    return a.info.id == b.info.id && std::ranges::equal(a.models, b.models, [](const auto& x, const auto& y) {
      return x.ref == y.ref && x.credential_ref == y.credential_ref;
    });
  }), "Rename replaced model or key");
  tap("model-protocol-select");
  f.Wait([&] { return key("model-wire-messages").Exists() && key("model-wire-messages").One().enabled; });
  tap("model-wire-messages");
  ui.Pump();
  ui.Pump(std::chrono::seconds(1));
  f.Wait([&] { return !state->busy && std::ranges::any_of(state->Providers(), [&](const auto& row) {
    return row.info.id == second.info.id && row.models.front().endpoint.protocol == "messages" &&
           row.models.front().credential_ref == second.models.front().credential_ref;
  }); });
  Check(key("fetch-models").One().enabled, "Switching a saved provider cleared the key field");
  f.Close();
}

void ModelTest(std::string_view mode, const char* path) {
  Fixture f(false, {}, path);
  auto state = f.state;
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && !state->sessions->empty(); });
  if (mode == "remembered") {
    Check(state->SelectedModel() && state->SelectedModel()->reasoning_effort == "high",
          "restart lost the chat's effort");
    const auto old = state->active.Get();
    state->NewProjectChat(state->Projects().nodes.front().id);
    f.Wait([&] { return !state->busy && state->active.Get() != old; });
    Check(state->SelectedModel() && state->SelectedModel()->reasoning_effort == "low" &&
          state->next->model->version == 3, "project effort was not restored from the existing binding");
    const auto project_chat = state->active.Get();
    state->NewChat();
    f.Wait([&] { return !state->busy && state->active.Get() != project_chat; });
    Check(state->next->model->id.value == "ariamist.echo", "restoring a project overwrote the global choice");
  } else if (mode == "configure") {
    auto settings = f.ui.Find(UiSelector::Text("Settings"));
    f.Wait([&] { return settings.Exists(); });
    settings.Tap();
    auto models_nav = f.ui.Find(UiSelector::Key("settings-nav-models"));
    f.Wait([&] { return models_nav.Exists(); });
    Check(!f.ui.Find(UiSelector::Key("add-model")).Exists(), "add model button visible outside models section");
    models_nav.Tap();
    auto add = f.ui.Find(UiSelector::Key("add-model"));
    f.Wait([&] { return add.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    add.Tap();
    auto search = f.ui.Find(UiSelector::Key("provider-search"));
    f.Wait([&] { return search.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(350));
    const auto field = search.One().bounds;
    const auto gallery = f.ui.Find(UiSelector::Key("provider-gallery-scroll")).One().bounds;
    Check(std::abs(gallery.y - field.y - field.height) < 1.0F, "Gap outside provider scroll area");
    search.Tap();
    search.ReplaceText("DeEpSeEk");
    f.Wait([&] { return !f.ui.Find(UiSelector::Key("model-provider-openai")).Exists(); });
    auto protocol_select = f.ui.Find(UiSelector::Key("model-protocol-select"));
    auto deepseek_preset = f.ui.Find(UiSelector::Key("model-provider-deepseek"));
    f.Wait([&] { return deepseek_preset.Exists() && deepseek_preset.One().in_viewport; });
    deepseek_preset.Tap();
    f.ui.Pump(std::chrono::milliseconds(300));
    auto url_field = f.ui.Find(UiSelector::Key("model-url"));
    f.Wait([&] { return url_field.Exists() && url_field.One().value.value_or("") == "https://api.deepseek.com"; });
    auto switch_protocol = [&](std::string wire) {
      auto option = f.ui.Find(UiSelector::Key("model-wire-" + wire));
      for (int i = 0; i < 3 && !(option.Exists() && option.One().enabled && option.One().in_viewport); ++i) {
        protocol_select.Tap();
        f.ui.Pump(std::chrono::milliseconds(250));
      }
      f.Wait([&] { return option.Exists() && option.One().enabled && option.One().in_viewport; });
      option.Tap();
      f.ui.Pump(std::chrono::milliseconds(250));
    };
    switch_protocol("messages");
    Check(url_field.One().value == "https://api.deepseek.com/anthropic/v1", "DeepSeek Messages path");
    switch_protocol("chat-completions");
    Check(url_field.One().value == "https://api.deepseek.com", "DeepSeek Chat path");
    for (int i = 0; i < 3 && !url_field.One().focused; ++i) {
      url_field.Tap();
      f.ui.Pump(std::chrono::milliseconds(200));
    }
    f.Wait([&] { return url_field.One().focused; });
    url_field.ReplaceText("https://proxy.example.test/v1");
    f.Wait([&] { return url_field.One().value.value_or("") == "https://proxy.example.test/v1"; });
    switch_protocol("messages");
    f.Wait([&] { return !f.ui.Find(UiSelector::Key("model-chat-dialect")).Exists(); });
    url_field = f.ui.Find(UiSelector::Key("model-url"));
    Check(url_field.One().value.value_or("") == "https://proxy.example.test/v1",
          "protocol change overwrote custom base URL");
    switch_protocol("chat-completions");
    f.Wait([&] { return f.ui.Find(UiSelector::Key("model-chat-dialect")).Exists(); });
    auto name = f.ui.Find(UiSelector::Key("model-name"));
    for (int i = 0; i < 3 && !name.One().focused; ++i) {
      name.Tap();
      f.ui.Pump(std::chrono::milliseconds(200));
    }
    f.Wait([&] { return name.One().focused; });
    name.ReplaceText("model-a");
    Check(!search.Exists() && !deepseek_preset.Exists(), "editor still shows presets");
    auto add_id = f.ui.Find(UiSelector::Key("add-model-id"));
    f.Wait([&] { return add_id.Exists() && add_id.One().enabled; });
    f.ui.Pump(std::chrono::milliseconds(350));
    Check(add_id.One().in_viewport, "Add ID button clipped");
    add_id.Tap();
    f.ui.Pump(std::chrono::milliseconds(300));
    Check(name.One().value == "", "Add ID did not accept pending text");
    Check(f.ui.Find(UiSelector::Key("provider-model/model-a")).Exists(), "Add ID did not display row");
    f.Wait([&] { return f.ui.Find(UiSelector::Key("effort-high")).Exists(); });
    Check(f.ui.Find(UiSelector::Key("model-context-window")).Exists() &&
          f.ui.Find(UiSelector::Key("model-max-output")).Exists(), "missing token limits");
    auto secret = f.ui.Find(UiSelector::Key("model-secret"));
    f.Wait([&] { return secret.Exists() && secret.One().in_viewport; });
    for (int i = 0; i < 3 && !secret.One().focused; ++i) {
      secret.Tap();
      f.ui.Pump(std::chrono::milliseconds(200));
    }
    f.Wait([&] { return secret.One().focused; });
    const std::string key = std::getenv("ARIAMIST_TEST_TOKEN");
    secret.ReplaceText(key);
    f.ui.Pump();
    Check(!secret.One().value.has_value() && !f.ui.Find(UiSelector::Text(key)).Exists(), "exposed token");
    const auto password = secret.One().bounds;
    const Point eye{password.x + password.width - 20, password.y + password.height / 2};
    f.ui.TapAt(eye);
    f.Wait([&] { return secret.One().value == key; });
    f.ui.TapAt(eye);
    f.Wait([&] { return !secret.One().value.has_value(); });
    f.ui.Pump(std::chrono::seconds(1));
    f.Wait([&] { return !state->busy && state->Models().size() == 2; });
    Check(name.Exists(), "Saving closed the editor");
    f.ui.Pump(std::chrono::milliseconds(300));
    const auto stored = secret.One().bounds;
    const Point reveal{stored.x + stored.width - 20, stored.y + stored.height / 2};
    f.ui.TapAt(reveal);
    f.Wait([&] { return secret.One().value == key; });
    f.ui.TapAt(reveal);
    f.Wait([&] { return !secret.One().value.has_value(); });
    Check(state->notice.Get() == ariamist::ModelNotice::MemoryOnly, "missing memory-only notice");
    auto edited = state->Models().back();
    Check(edited.ref.version == 1 && edited.endpoint.model == "model-a" && edited.reasoning_effort.empty(),
          "invalid initial model or reasoning effort");
    state->SelectModel(edited.ref.id);
    f.Wait([&] { return !state->busy && state->next->model == edited.ref; });
    Check(state->side_chat_needs_restart, "missing side chat restart notice");
    edited.context_window = 65536;
    edited.max_output_tokens = 4096;
    edited.endpoint.model = "model-b";
    edited.reasoning_effort = "low";
    state->SaveModel(edited, key);
    f.Wait([&] { return !state->busy && state->next->model->version == 2; });
    Check(state->Describe(edited.ref) == "DeepSeek / model-a · v1" && state->Models().back().reasoning_effort == "low",
          "old version discarded or reasoning effort lost");
    state->SetPreference("appearance", "light");
    f.Wait([&] { return !state->busy && state->Preference("appearance") == "light"; });
    state->SelectModel({"ariamist.echo"});
    f.Wait([&] { return !state->busy && state->next->model->id.value == "ariamist.echo"; });
  } else {
    Check(state->Models().size() == 2 && state->Preference("appearance") == "light", "lost settings");
    Check(state->next->model->id.value == "ariamist.echo", "lost session preference");
    const auto old = state->active.Get();
    state->NewChat();
    f.Wait([&] { return !state->busy && state->active.Get() != old; });
    Check(state->next->model->id.value == "ariamist.echo", "lost explicit Echo choice after restart");
    state->SelectModel(state->Models().back().ref.id);
    f.Wait([&] { return !state->busy && state->model_label.Get() == "DeepSeek / model-b" &&
                        state->next->model && state->next->model->version == 2; });
    Check(!state->side_chat_needs_restart, "missing selection assistant after restart");
    Check(state->Describe({state->next->model->id, 1}) == "DeepSeek / model-a · v1", "lost historical version");
    Check(state->Models().back().reasoning_effort == "low", "lost persisted reasoning effort");
    f.ui.Find(UiSelector::Text("Settings")).Tap();
    auto models_nav = f.ui.Find(UiSelector::Key("settings-nav-models"));
    f.Wait([&] { return models_nav.Exists() && models_nav.One().in_viewport; });
    models_nav.Tap();
    f.Wait([&] { return f.ui.Find(UiSelector::Key("provider-editor")).Exists(); });
    Check(f.ui.Find(UiSelector::Key("fetch-balance")).Exists(), "missing provider balance");
    Check(!f.ui.Find(UiSelector::Key("provider-search")).Exists() &&
          !f.ui.Find(UiSelector::Key("model-provider-select")).Exists(), "Presets on reopen");
    auto reopened_effort = f.ui.Find(UiSelector::Key("model-reasoning-effort"));
    f.Wait([&] { return reopened_effort.Exists() && f.ui.Find(UiSelector::Key("effort-low")).Exists(); });
    auto output = f.ui.Find(UiSelector::Key("model-max-output"));
    auto window = f.ui.Find(UiSelector::Key("model-context-window"));
    f.ui.Pump(std::chrono::milliseconds(300));
    if (!output.One().in_viewport) {
      const auto bounds = f.ui.Find(UiSelector::Key("model-secret")).One().bounds;
      f.ui.SendScroll({.position = {bounds.x + 10, bounds.y + 8}, .delta_y = 520});
      f.ui.Pump(std::chrono::milliseconds(300));
    }
    Check(window.One().value == "65536" && output.One().value == "4096", "token limits not restored");
    output.Tap();
    output.ReplaceText("65536");
    f.ui.Pump();
    auto probe = f.ui.Find(UiSelector::Key("probe/model-b"));
    Check(!probe.One().enabled, "invalid output limit accepted");
    output.ReplaceText("2048");
    f.ui.Pump();
    Check(!probe.One().enabled && state->MissingKey(), "Cannot probe with an expired in-memory key");
    const auto credential = state->Models().back().credential_ref;
    f.ui.Find(UiSelector::Key("settings-nav-general")).Tap();
    f.Wait([&] { return !reopened_effort.Exists() && !state->busy; });
    Check(state->Models().back().credential_ref == credential && state->Models().back().max_output_tokens == 2048,
          "limit change failed or replaced credentials");
    f.ui.Find(UiSelector::Key("settings-back")).Tap();
    f.Wait([&] { return !f.ui.Find(UiSelector::Key("settings-page")).Exists(); });
    const auto before_quick_effort = state->Models().back();
    auto effort_menu = f.ui.Find(UiSelector::Key("model-picker"));
    f.Wait([&] { return effort_menu.Exists(); });
    effort_menu.Tap();
    auto quick = f.ui.Find(UiSelector::Key("effort-slider"));
    auto level = f.ui.Find(UiSelector::Key("effort-value"));
    f.Wait([&] { return quick.Exists() && level.One().text == "Low"; });
    f.ui.Pump(std::chrono::milliseconds(250));
    const auto track = quick.One().bounds;
    f.ui.TapAt({track.x + track.width - 10, track.y + track.height / 2});
    f.Wait([&] { return !state->busy && state->Models().back().ref.version == before_quick_effort.ref.version + 1; });
    Check(level.One().text == "High", "New effort not shown");
    f.ui.TapAt({110, 320});
    f.Wait([&] { return !f.ui.Find(UiSelector::Key("model-popup")).Exists(); });
    Check(state->Models().back().reasoning_effort == "high" &&
          state->Models().back().credential_ref == before_quick_effort.credential_ref &&
          state->next->model == state->Models().back().ref,
          "composer effort changed credentials or selection");
    auto enter = f.ui.Find(UiSelector::Key("enter-key"));
    f.Wait([&] { return enter.Exists(); });
    auto ref = *state->next->model;
    const std::string key = std::getenv("ARIAMIST_TEST_TOKEN");
    Check(!state->UseTemporaryKey({ref.id, 1}, key), "accepted a key for another version");
    enter.Tap();
    auto secret = f.ui.Find(UiSelector::Key("restore-secret"));
    f.Wait([&] { return secret.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    secret.Tap();
    secret.ReplaceText(key);
    f.ui.Pump();
    Check(!secret.One().value && !f.ui.Find(UiSelector::Text(key)).Exists(), "exposed temporary token");
    f.ui.PressKey(Key::Enter);
    f.Wait([&] { return !enter.Exists() && !state->MissingKey(); });
    Check(state->next->model == ref && state->Models().back().ref == ref, "restored a different revision");
    const auto high = state->active.Get();
    auto tree = state->Projects();
    const auto project = tree.Add({}, "Remember", false);
    state->SaveProjects(std::move(tree));
    f.Wait([&] { return !state->busy; });
    state->NewProjectChat(project);
    f.Wait([&] { return !state->busy && state->active.Get() != high; });
    state->SelectModel(ref.id, "low");
    f.Wait([&] { return !state->busy && state->next->model->version == 3; });
    state->NewChat();
    f.Wait([&] { return !state->busy && state->Projects().Of(state->active->value).project.empty(); });
    state->SelectModel({"ariamist.echo"});
    f.Wait([&] { return !state->busy; });
    state->Open(high);
    f.Wait([&] { return !state->busy && state->next->model == ref; });

    f.ui.SetWindowMetrics({.viewport = {320, 680}});
    f.ui.Pump();
    f.Wait([&] {
      if (!effort_menu.Exists()) return false;
      const auto bounds = effort_menu.One().bounds;
      return bounds.x >= 0 && bounds.x + bounds.width <= 320.5F && bounds.y + bounds.height <= 680.5F;
    });
    effort_menu.Tap();
    f.Wait([&] { return quick.Exists() && level.One().text == "High"; });
    f.Wait([&] {
      const auto bar = f.ui.Find(UiSelector::Key("model-popup")).One().bounds;
      const auto button = quick.One().bounds;
      return bar.x >= 0 && bar.x + bar.width <= 320.5F && button.width > 0 &&
             button.x >= bar.x && button.x + button.width <= bar.x + bar.width + 0.5F;
    });
    f.ui.PressKey(Key::Escape);
    f.Wait([&] { return !f.ui.Find(UiSelector::Key("model-popup")).Exists(); });
  }
  f.Close();
}

#if ARIAMIST_DESKTOP
void FailureTest(const char* path) {
  namespace diag = ariamist::diagnostics;
  diag::Start(std::filesystem::path(path).parent_path() / "logs");
  constexpr auto failure = "HuxerUI recomposition failed in virtual item 0: HuxerUI Environment node cannot declare view behavior";
  diag::Action("open", "123-456-789");
  const auto report = diag::Report(failure);
  Check(report.starts_with(failure), "diagnostic lost the component or exception");
  auto sensitive = diag::Report("HuxerUI recomposition failed in virtual item 0: Authorization: Bearer private-sentinel");
  Check(sensitive.contains("item 0: [redacted]") && !sensitive.contains("private-sentinel"), "sensitive diagnostic");
  struct Probe { std::string report, copied; };
  auto probe = std::make_shared<Probe>(report);
  Application app([] {
    auto probe = UseService<Probe>();
    return ariamist::FailureDetails(probe->report, [probe](std::string_view value) {
      probe->copied = value;
      return true;
    });
  }, {.application_hooks = {[probe](ApplicationContext& context) { context.Provide(probe); }}});
  UiTest ui(app, {.resource_provider = std::make_shared<TestResources>()});
  ui.Pump();
  auto details = ui.Find(UiSelector::Key("failure-details"));
  Check(!ui.Find(UiSelector::Text(report)).Exists(), "error details exposed before expansion");
  details.Tap();
  Check(ui.Find(UiSelector::Text(report)).Exists(), "missing error details");
  ui.Find(UiSelector::Key("failure-copy")).Tap();
  Check(probe->copied == report, "wrong diagnostic copied");
  details.Tap();
  Check(!ui.Find(UiSelector::Text(report)).Exists(), "details did not collapse");
  auto skip = ui.Find(UiSelector::Key("failure-skip"));
  skip.Tap();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (skip.Exists() && std::chrono::steady_clock::now() < deadline) ui.Pump(std::chrono::milliseconds(10));
  Check(!skip.Exists() && diag::ShouldSkip("123-456-789") && !diag::ShouldSkip("123-456-789"), "skip once failed");
}
#endif

void RewindTest(std::string_view mode, const char* path) {
#if ARIAMIST_DESKTOP
  ariamist::diagnostics::Start(std::filesystem::path(path).parent_path() / "logs");
#endif
  Fixture f(false, {}, path);
  auto& ui = f.ui;
  auto state = f.state;
  auto key = [&](std::string name) { return ui.Find(UiSelector::Key(name)); };
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && key("composer").Exists(); });
  const auto original = state->active.Get();
  if (mode == "skip-rewind") {
    f.Wait([&] { return state->sessions->size() == 2; });
    std::cout << original.value << '\n';
    f.Close();
    return;
  }
  if (mode == "rewind") {
    f.Send("rewind 0");
    f.Wait([&] { return ui.Find(UiSelector::Text("Echo: rewind 0")).Exists() && !key("agent-chat-stop").Exists(); });
    auto first = key("msg-rewind-" + state->conversation.Get()->Snapshot()->messages.front().ref.message.value);
    ui.Pump(std::chrono::milliseconds(350));
    first.Tap();
    f.Wait([&] { return key("rewind-confirm").Exists(); });
    key("rewind-confirm").Tap();
    f.Wait([&] { return !state->busy && key("composer").Exists() && key("composer").One().value == "rewind 0"; });
    Check(state->conversation.Get()->Snapshot()->messages.empty() && state->active.Get() == original,
          "rewinding the first message did not clear the original conversation");
    f.Wait([&] { return !key("rewind-confirm").Exists(); });
    f.Send("after first");
    f.Wait([&] { return ui.Find(UiSelector::Text("Echo: after first")).Exists() && !key("agent-chat-stop").Exists(); });
    Check(state->active.Get() == original && state->sessions->size() == 1, "first resend created a branch");
    // Keep more than one history page after the rewind.
    for (int i = 0; i < 27; ++i) {
      const auto text = "rewind " + std::to_string(i);
      f.Send(text);
      f.Wait([&] { return ui.Find(UiSelector::Text("Echo: " + text)).Exists() && !key("agent-chat-stop").Exists(); });
    }
    const auto snapshot = state->conversation.Get()->Snapshot();
    const auto& user = snapshot->messages.at(snapshot->messages.size() - 2);
    auto rewind = key("msg-rewind-" + user.ref.message.value);
    ui.Pump(std::chrono::milliseconds(350));
    rewind.Tap();
    f.Wait([&] { return key("rewind-confirm").Exists(); });
    key("rewind-confirm").Tap();
    f.Wait([&] { return !state->busy && key("composer").Exists() && key("composer").One().value == "rewind 26"; });
    Check(state->active.Get() == original && state->sessions->size() == 1, "rewind created a branch");
    f.Wait([&] { return !key("rewind-confirm").Exists(); });
    f.Send("replacement");
  }
  f.Wait([&] { return ui.Find(UiSelector::Text("Echo: replacement")).Exists() && !key("agent-chat-stop").Exists(); });
  Check(state->active.Get() == original && state->sessions->size() == 1, "resend switched conversations");
  const auto current = state->conversation.Get()->Snapshot();
  Check(current->older_history.has_value(), "rewind lost the earlier page");
  Check(std::ranges::none_of(current->messages, [](const auto& m) {
    return std::ranges::any_of(m.blocks, [](const auto& b) {
      auto text = std::get_if<kit::TextBlock>(&b.body);
      return text && text->text.contains("rewind 26");
    });
  }), "rewound messages reappeared");
  if (mode == "reopen-rewind") {
    auto earlier = key("agent-chat-history").ScrollUntil(UiSelector::Key("earlier-messages"),
        {.step = {0, -280}, .maximum_steps = 60});
    earlier.Tap();
    f.Wait([&] { return !key("earlier-messages").Exists(); });
#if ARIAMIST_DESKTOP
    Check(ariamist::diagnostics::SkipOnRestart(), "skip marker failed");
#endif
  }
  std::cout << state->active->value << '\n';
  f.Close();
}

void SidePromptTest(const char* path) {
  auto script = std::make_shared<test::Script>();
  script->echo = ariamist::EchoModel().provider;
  script->main_prompt = true;
  Fixture f(false, script, path);
  auto host = f.state;
  f.Wait([&] { return !host->busy && host->conversation.Get() && host->next->model; });
  const auto main = host->conversation.Get();
  const auto owner = host->active.Get();
  host->SetApprovalMode(ariamist::SessionApproval::AllowAll);
  std::shared_ptr<kit::Conversation> side;
  f.tasks.Launch([&]() -> Task<void> {
    auto opened = co_await host->CreateSideChatAsync("Send to main chat");
    if (opened.Succeeded()) side = opened.Value();
  });
  f.Wait([&] { return side != nullptr; });
  auto propose = [&](bool approve, bool switch_chat) {
    script->tool_request = R"({"prompt":"Please review the tests."})";
    bool started = false;
    f.tasks.Launch([&]() -> Task<void> {
      kit::SendInput input{.text = "private side conversation"};
      started = (co_await side->SendAsync(kit::NewCommandId(), std::move(input), host->next.Get())).Succeeded();
    });
    std::optional<kit::InteractionSnapshot> pending;
    f.Wait([&] {
      if (!started) return false;
      const auto snapshot = side->Snapshot();
      for (const auto& item : snapshot->interactions)
        if (item.state == kit::InteractionState::Pending && std::holds_alternative<kit::ToolApproval>(item.body))
          pending = item;
      return pending.has_value();
    });
    const auto& offered = script->observed.back().tools;
    Check(offered.size() == 1 && offered.front().name == "send_to_main", "Side chat tool scope");
    const auto& preview = std::get<kit::ToolApproval>(pending->body).preview;
    Check(preview.summary == "Please review the tests." && preview.title == "Send to main chat · " + main->Snapshot()->summary.title,
          "Approval did not disclose the target and full prompt");
    Check(main->Snapshot()->runs.empty(), "Sent before approval");
    if (switch_chat) {
      host->NewChat();
      f.Wait([&] { return !host->busy && host->active.Get() != owner; });
    }
    bool submitted = false;
    f.tasks.Launch([&, approve]() -> Task<void> {
      kit::InteractionReply answer{pending->id, pending->version,
          approve ? kit::ApprovalDecision::Approve : kit::ApprovalDecision::Deny};
      submitted = (co_await side->SubmitAsync(kit::NewCommandId(), answer)).Succeeded();
    });
    f.Wait([&] { return submitted && !side->Snapshot()->summary.active_run && !main->Snapshot()->summary.active_run; });
    if (switch_chat) {
      Check(host->conversation.Get()->Snapshot()->runs.empty(), "Prompt reached another chat");
      host->Open(owner);
      f.Wait([&] { return !host->busy && host->active.Get() == owner; });
    }
    if (!approve || switch_chat) Check(main->Snapshot()->runs.empty(), "Denied or stale prompt sent");
  };
  propose(false, false);
  propose(true, true);
  propose(true, false);
  f.Wait([&] { return f.ui.Find(UiSelector::Text("Echo: Please review the tests.")).Exists(); });
  Check(host->conversation.Get()->Snapshot()->runs.size() == 1, "Duplicate prompt");

  auto key = [&](const char* name) { return f.ui.Find(UiSelector::Key(name)); };
  key("composer").Tap();
  key("composer").ReplaceText("unsent main draft");
  key("toggle-right-sidebar").Tap();
  f.WaitForTools();
  auto panel = key("right-tab-page-1");
  auto editor = panel.Find(UiSelector::Key("composer"));
  f.Wait([&] { return editor.Exists() && editor.One().enabled; });
  script->tool_request = R"({"prompt":"请再检查一次。"})";
  editor.Tap();
  editor.ReplaceText("send the follow-up");
  f.ui.PressKey(Key::Enter);
  auto approve = panel.Find(UiSelector::AllOf(UiSelector::Type<Button>(), UiSelector::Text("Approve")));
  f.Wait([&] { return approve.Exists() && approve.One().in_viewport; });
  Check(panel.Find(UiSelector::Text("请再检查一次。")).Exists(), "Prompt preview absent from sidebar");
  approve.Tap();
  f.Wait([&] { return f.ui.Find(UiSelector::Text("Echo: 请再检查一次。")).Exists(); });
  Check(key("composer").All().front().value == "unsent main draft", "Sending overwrote the main draft");
  f.Close();
}

void SideChatTest(std::string_view mode, const char* path) {
  auto probe = std::make_shared<test::Script>();
  probe->echo = ariamist::EchoModel().provider;
  Fixture f(false, probe, path);
  auto state = f.state;
  auto& ui = f.ui;
  auto key = [&](std::string name) { return ui.Find(UiSelector::Key(name)); };
  auto text = [&](std::string name) { return ui.Find(UiSelector::Text(name)); };
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && state->sessions->size() == (mode == "side-chat" ? 1 : 2); });
  const auto parent = state->active.Get();
  if (mode == "side-chat") f.Send("alpha outside");
  auto reply = text("Echo: alpha outside");
  f.Wait([&] { return reply.Exists() && !key("agent-chat-stop").Exists(); });
  if (mode == "side-chat") {
    auto editor = key("composer");
    editor.Tap();
    editor.ReplaceText("main draft");
    auto select = [&](std::string action_name, int count) {
      auto bounds = reply.One().visible_bounds;
      ui.TapAt({bounds.x + 1, bounds.y + 6}, {.device_kind = PointerDeviceKind::Mouse, .pointer_id = 1});
      ui.PressKey(Key::Home);
      for (int i = 0; i < 6; ++i) ui.PressKey(Key::ArrowRight);
      for (int i = 0; i < count; ++i) ui.PressKey(Key::ArrowRight, {.shift = true});
      auto button = ui.Find(UiSelector::AllOf(UiSelector::Type<Button>(), UiSelector::Text(action_name)));
      f.Wait([&] { return button.Exists() && button.One().in_viewport; });
      ui.Pump(std::chrono::milliseconds(300));
      auto action = ui.FindSemantics(UiSemanticSelector::AllOf(UiSemanticSelector::Role(SemanticRole::Button),
                                                              UiSemanticSelector::Label(action_name)));
      action.PerformSemanticAction({SemanticActionKind::Activate, {}});
    };
    select("Quote", 5);
    auto quote = key("composer-draft-quote");
    f.Wait([&] { return quote.Exists() && quote.Find(UiSelector::Text("alpha")).Exists(); });
    quote.Find(UiSelector::Text("Remove quote")).Tap();
    f.Wait([&] { return !quote.Exists(); });
    ui.Pump(std::chrono::milliseconds(300));
    select("Side chat", 5);
    auto question = key("side-chat-question");
    f.Wait([&] { return question.Exists(); });
    ui.Pump(std::chrono::milliseconds(300));
    auto dialog = key("side-chat-dialog");
    Check(dialog.Find(UiSelector::Text("alpha")).Exists(), "side chat did not use the exact selection");
    question.Tap();
    question.ReplaceText("temporary followup");
    auto ask = dialog.Find(UiSelector::Text("Ask"));
    f.Wait([&] { return ask.Exists() && ask.One().enabled; });
    ask.Tap();
    try {
      f.Wait([&] { return dialog.Find(UiSelector::Text("Echo: temporary followup")).Exists(); });
    } catch (...) {
      for (const auto& node : dialog.Find(UiSelector::Type<Text>()).All())
        if (node.text) std::cerr << *node.text << '\n';
      throw;
    }
    Check(state->sessions->size() == 1 && state->active.Get() == parent, "side chat leaked into directory");
    auto inspect = [&] {
      const auto& request = probe->observed.back();
      Check(request.tools.empty() && request.attachments.empty() && request.available_skills.empty() &&
            request.skill_instructions.empty() && !request.continuation, "unrequested side chat capabilities");
      std::string content = request.instructions;
      for (const auto& item : request.items) {
        const auto* input = std::get_if<kit::ModelContent>(&item);
        Check(input && std::holds_alternative<std::string>(input->body), "unexpected model input");
        content += "\n" + std::get<std::string>(input->body);
      }
      return content;
    };
    auto selected = inspect();
    Check(selected.contains("alpha") && selected.contains("temporary followup") && !selected.contains("outside")
          && !selected.contains("main draft"), "unselected data in side chat request");
    dialog.Find(UiSelector::Text("Close")).Tap();
    f.Wait([&] { return !dialog.Exists() && editor.Exists(); });
    ui.Pump(std::chrono::milliseconds(300));
    editor.Tap();
    ui.PressKey(Key::Enter);
    f.Wait([&] { return text("Echo: main draft").Exists() && !key("agent-chat-stop").Exists(); });
    Check(!inspect().contains("temporary followup"), "closed side chat affected normal input");
    ui.Pump(std::chrono::milliseconds(300));
    select("Side chat", 4);
    f.Wait([&] { return question.Exists(); });
    ui.Pump(std::chrono::milliseconds(300));
    question.Tap();
    question.ReplaceText("chosen conclusion");
    f.Wait([&] { return ask.Exists() && ask.One().enabled; });
    ask.Tap();
    auto bring = key("side-chat-return-reply");
    f.Wait([&] { return bring.Exists() && bring.One().enabled; });
    Check(!inspect().contains("outside") && !inspect().contains("main draft"), "second side chat leaked context");
    bring.Tap();
    f.Wait([&] { return !dialog.Exists() && editor.Exists(); });
    ui.Pump(std::chrono::milliseconds(300));
    f.Send("use conclusion");
    f.Wait([&] { return text("Echo: use conclusion").Exists() && !key("agent-chat-stop").Exists(); });
    Check(inspect().contains("Echo: chosen conclusion") && !inspect().contains("temporary followup"),
          "missing explicit conclusion or leaked unrelated side chat");
    state->NewChat();
    f.Wait([&] { return !state->busy && state->active.Get() != parent && state->sessions->size() == 2; });
    const auto extra = state->active.Get();
    for (auto row : state->sessions.Get()) if (row.id == extra) state->Update(row, kit::ArchiveSession{});
    f.Wait([&] { return !state->busy && state->active.Get() == parent; });
    std::cout << extra.value << '\n';
  } else {
    Check(!text("Echo: temporary followup").Exists() && state->sessions->size() == 2, "restored temporary history");
    key("toggle-right-sidebar").Tap();
    auto panels = key("agent-chat-composer");
    f.Wait([&] { return panels.Count() == 2; });
    f.WaitForTools();
    const auto tab = key("right-tab-1").One().bounds;
    Check(std::abs(tab.y + tab.height + 6.0F - key("right-header-divider").One().bounds.y) <= 0.5F,
          "desktop tab lost its bottom inset");
    const auto boxes = panels.All();
    const auto main = boxes.front().bounds;
    const auto side = boxes.back().bounds;
    Check(std::abs(main.y - side.y) <= 0.5F &&
          std::abs((main.y + main.height) - (side.y + side.height)) <= 0.5F,
          "main and side chat composers are misaligned");
    auto side_input = key("right-tab-page-1").Find(UiSelector::Key("composer"));
    side_input.Tap();
    side_input.ReplaceText("independent draft");
    key("toggle-right-sidebar").Tap();
    f.Wait([&] { return panels.Count() == 1; });
    key("toggle-right-sidebar").Tap();
    f.Wait([&] { return panels.Count() == 2 && side_input.One().value == "independent draft"; });
    f.WaitForTools();
    key("right-tab-close-1").Tap();
    f.Wait([&] { return !key("right-tab-1").Exists() && panels.Count() == 1; });
  }
  f.Close();
}

void MetadataTest(std::string_view mode, const char* path) {
  Fixture f(false, {}, path);
  auto state = f.state;
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && !state->sessions->empty(); });
  const auto first = state->active.Get();
  auto find = [&](kit::SessionId id) -> std::optional<kit::SessionSummary> {
    for (const auto& row : state->sessions.Get()) if (row.id == id) return row;
    return {};
  };
  if (mode == "archive") {
    auto before = find(first).value();
    state->Update(before, kit::RenameSession{"Pinned title"});
    f.Wait([&] { return !state->busy && find(first)->title == "Pinned title"; });
    state->Update(before, kit::RenameSession{"stale"});
    f.Wait([&] { return !state->busy && state->error->has_value(); });
    f.Wait([&] { return f.ui.Find(UiSelector::Text("This item changed. Reopen it before trying again.")).Exists(); });
    Check(find(first)->title == "Pinned title", "stale rename overwrote title");
    state->NewChat();
    f.Wait([&] { return !state->busy && state->sessions->size() == 2; });
    const auto second = state->active.Get();
    state->Update(find(first).value(), kit::ArchiveSession{});
    f.Wait([&] { return !state->busy && find(first)->lifecycle == kit::SessionLifecycle::Archived; });
    Check(state->active.Get() == second, "archive moved unrelated chat");
    std::cout << first.value << '\n';
  } else if (mode == "unarchive") {
    Check(state->sessions->size() == 2 && find(first)->lifecycle == kit::SessionLifecycle::Open, "restored archived chat");
    for (auto row : state->sessions.Get()) {
      if (row.id == first) continue;
      Check(row.title == "Pinned title", "lost title on restart");
      state->Update(row, kit::UnarchiveSession{});
      f.Wait([&] { return !state->busy && find(row.id)->lifecycle == kit::SessionLifecycle::Open; });
      state->Open(row.id);
      f.Wait([&] { return !state->busy && state->active.Get() == row.id; });
      state->Update(find(first).value(), kit::DeleteSession{});
      f.Wait([&] { return !state->busy && !find(first); });
      break;
    }
  } else {
    Check(state->sessions->size() == 1 && find(first)->title == "Pinned title", "deleted chat reappeared");
  }
  f.Close();
}

void PersistenceTest(std::string_view name, const char* path) {
  Fixture f(false, {}, path);
  f.Wait([&] { return !f.state->busy && f.state->phase.Get() != ariamist::Phase::Idle; });
  if (name == "invalid") {
    Check(f.state->phase.Get() == ariamist::Phase::Failed && !f.state->conversation.Get(), "silent storage fallback");
    f.Wait([&] { return f.ui.Find(UiSelector::Text("Retry")).Exists(); });
    return;
  }
  if (f.state->phase.Get() != ariamist::Phase::Ready) throw std::runtime_error(f.state->error->value_or(kit::AgentError{}).message);
  f.Wait([&] { return f.ui.Find(UiSelector::Key("composer")).Exists(); });
  for (auto text : {"first", "second"}) {
    if (name == "write") f.Send(text);
    f.Wait([&] { return f.ui.Find(UiSelector::Text(std::string("Echo: ") + text)).Count() == 1 &&
                         !f.ui.Find(UiSelector::Key("agent-chat-stop")).Exists(); });
  }
  Check(!f.state->active->value.empty(), "missing session ID");
  std::cout << f.state->active->value << '\n';
  f.Close();
}

Task<void> StoreTestAsync(const char* path, bool interrupt) {
  auto echo = ariamist::EchoModel();
  ariamist::ModelVersion current{echo.ref, echo.endpoint, ""};
  auto opened = co_await ariamist::OpenProfileAsync(File(path), current);
  if (!opened.Succeeded()) throw std::runtime_error(opened.Error().message);
  auto store = opened.Value()->store;
  std::vector<std::byte> bytes{std::byte{1}};
  kit::StoreTransaction batch{{"initial"}, 0, {{"test", "a", {}, bytes}, {"test", "b", {}, bytes}}};
  auto first = co_await store->CommitAsync(batch);
  Check(first.Succeeded() && first.Value() == 1, "initial commit failed");
  if (interrupt) {
    kit::StoreTransaction interrupted{{"interrupted"}, 1, {{"test", "a", 1, std::nullopt}, {"test", "c", {}, bytes}}};
    auto result = co_await store->CommitAsync(std::move(interrupted));
    throw std::runtime_error(result.Succeeded() ? "Missed interruption" : result.Error().message);
  }
  auto replay = co_await store->CommitAsync(batch);
  Check(replay.Succeeded() && replay.Value() == first.Value(), "replay changed revision");
  batch.writes.back().key = "c";
  auto changed = co_await store->CommitAsync(batch);
  Check(!changed.Succeeded(), "reused commit ID accepted different content");
  batch.commit.value = "stale";
  auto stale = co_await store->CommitAsync(batch);
  Check(!stale.Succeeded() && stale.Error().code == kit::ErrorCode::Conflict, "stale revision accepted");
  batch.expected_store_revision = 1;
  batch.writes.front().key = "0";
  batch.writes.back().expected = 1;
  auto conflict = co_await store->CommitAsync(batch);
  Check(!conflict.Succeeded() && conflict.Error().code == kit::ErrorCode::Conflict, "bad record revision accepted");
  auto closed = co_await opened.Value()->close();
  Check(closed.Succeeded(), "store close failed");
  auto reopened = co_await ariamist::OpenProfileAsync(File(path), current);
  Check(reopened.Succeeded(), "store reopen failed");
  store = reopened.Value()->store;
  kit::CommitId id{"initial"};
  auto found = co_await store->FindCommitAsync(id);
  auto absent = co_await store->FindCommitAsync(batch.commit);
  auto image = co_await store->LoadAsync();
  Check(found.Succeeded() && found.Value() == 1 && absent.Succeeded() && !absent.Value(), "incorrect receipts");
  Check(image.Succeeded() && image.Value().revision == 1 && image.Value().records.size() == 2 &&
        image.Value().records.front().key == "a" && image.Value().records.back().key == "b", "partial write");
  auto done = co_await reopened.Value()->close();
  Check(done.Succeeded(), "store close failed");
}

void StoreTest(const char* path, bool interrupt) {
  Fixture f;
  bool done = false;
  std::exception_ptr failure;
  f.tasks.Launch([&]() -> Task<void> {
    try { co_await StoreTestAsync(path, interrupt); }
    catch (...) { failure = std::current_exception(); }
    done = true;
  });
  f.Wait([&] { return done; });
  if (failure) std::rethrow_exception(failure);
  f.Close();
}

void CapabilitiesTest() {
  using enum ariamist::HostCapability;
  ariamist::HostOptions host;
  for (auto capability : {Storage, Credentials, Workspace, Process, McpStdio}) {
    Check(!host.available(capability), "unsupported feature advertised");
    auto result = host.Require(capability);
    Check(!result.Succeeded() && result.Error().code == kit::ErrorCode::Unsupported, "unsupported request accepted");
  }
}

} // namespace

#if defined(__linux__) && !defined(__ANDROID__)
int RunProtocolTests(bool live);
#endif

#if ARIAMIST_DESKTOP
void TestDirectories();
namespace test { Task<void> DesktopPolicy(); }

void TestDirectoryPolicy() {
  Fixture f;
  bool done = false;
  std::exception_ptr failure;
  f.tasks.Launch([&]() -> Task<void> {
    try { co_await test::DesktopPolicy(); }
    catch (...) { failure = std::current_exception(); }
    done = true;
  });
  f.Wait([&] { return done; });
  if (failure) std::rethrow_exception(failure);
  f.Close();
}
#endif

int main(int argc, char** argv) {
  try {
    if (argc != 2 && argc != 3 && !(argc == 4 && std::string_view(argv[1]) == "shell-log-ui")) throw std::invalid_argument("expected a test name");
    std::string_view name = argv[1];
#if ARIAMIST_DESKTOP
#if ARIAMIST_HAS_GIT
    if (name == "changes" && argc == 3) { ChangesTest(argv[2]); return 0; }
#endif
    if (name == "directories") { TestDirectories(); return 0; }
    if (name == "directory_policy") { TestDirectoryPolicy(); return 0; }
#endif
#if defined(__linux__) && !defined(__ANDROID__)
    if (name == "protocols" || name == "live-probe") return RunProtocolTests(name == "live-probe");
#endif
    if (argc == 3 && (name == "store" || name == "interrupt")) StoreTest(argv[2], name == "interrupt");
    else if (argc == 3 && name == "skills-ui") SkillSettingsTest(argv[2]);
    else if (argc == 4 && name == "shell-log-ui") ShellLogTest(argv[2], argv[3]);
    else if (argc == 3 && name == "schedules") ScheduleTest(argv[2]);
    else if (argc == 3 && name == "provider-ui") ProviderTest(argv[2]);
#if ARIAMIST_DESKTOP
    else if (argc == 3 && (name == "computer-control" || name == "computer-screen"))
      ComputerControlTest(argv[2], name == "computer-screen");
#endif
    else if (argc == 3 && name == "browser-control") BrowserControlTest(argv[2]);
    else if (name == "chat-media") ChatMediaTest();
    else if (name == "notifications") NotificationTest();
#if ARIAMIST_DESKTOP
    else if (name == "connections") ConnectionsTest();
#endif
    else if (name == "switch") SwitchTest();
    else if (name == "queue-reorder" || name == "queue-touch") QueueReorderTest(name == "queue-touch");
    else if (name == "compact-stop") CompactStopTest();
    else if (name == "commands") {
      AutomaticCompactionTest("", true);
      AutomaticCompactionTest("", false);
      AutomaticCompactionTest("local", false);
      AutomaticCompactionTest("model", true);
      ManualCompactionTest();
      QuestionsTest();
      CommandsTest();
    }
    else if (name == "delete-dialog") DeleteDialogTest();
    else if (argc == 3 && name == "subagent-history") SubagentHistoryTest(argv[2]);
    else if (argc == 3 && (name == "locale" || name == "localized")) LocaleTest(name, argv[2]);
    else if (name == "pagination") PaginationTest();
    else if (name == "sidebar-swipe") SidebarSwipeTest();
    else if (argc == 3 && (name == "configure" || name == "configured" || name == "remembered")) ModelTest(name, argv[2]);
    else if (argc == 3 && name == "side-prompt") SidePromptTest(argv[2]);
    else if (argc == 3 && (name == "side-chat" || name == "after-side-chat")) SideChatTest(name, argv[2]);
#if ARIAMIST_DESKTOP
    else if (argc == 3 && name == "failure-details") FailureTest(argv[2]);
#endif
    else if (argc == 3 && (name == "rewind" || name == "reopen-rewind" || name == "skip-rewind")) RewindTest(name, argv[2]);
    else if (argc == 3 && (name == "limited" || name == "timeout" || name == "partial" || name == "malformed"))
      RecoveryTest(name, argv[2]);
    else if (argc == 3 && (name == "retry-input" || name == "retried")) RetryInputTest(argv[2], name == "retried");
    else if (argc == 3 && (name == "archive" || name == "unarchive" || name == "deleted")) MetadataTest(name, argv[2]);
    else if (argc == 3) PersistenceTest(name, argv[2]);
    else if (name == "echo" || name == "retry") EchoTest(name == "retry");
    else if (name == "capabilities") CapabilitiesTest();
    else StreamTest(name);
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
