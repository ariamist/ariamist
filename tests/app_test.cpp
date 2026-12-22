#include "ui/shell.h"
#include "ui/workspace.h"
#include "agent/runtime.h"
#include "scripted_model.h"
#include "storage/profile.h"

#include <thread>
#include <set>
#include <source_location>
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

struct Fixture {
  std::shared_ptr<ariamist::AgentAppState> state;
  int attempts = 0;
  TaskScope tasks;
  Application app;
  UiTest ui;

  explicit Fixture(bool fail_once = false, std::shared_ptr<test::Script> script = {}, const char* database = nullptr)
      : app(App, {.application_hooks = {[this, fail_once, script, database](ApplicationContext& context) {
          tasks = UseApplicationTaskScope();
          ariamist::HostOptions host;
          if (database) {
            host.bind_selection = ariamist::InstallSelection(context);
            host.database = File(database);
            host.available = [](auto capability) { return capability == ariamist::HostCapability::Storage; };
          }
          host.model = [this, fail_once, script] {
            using Result = kit::AgentResult<kit::ModelRegistration>;
            if (++attempts == 1 && fail_once) {
              return Result::Failure({kit::ErrorCode::InvalidState, "Startup failed once"});
            }
            if (script) {
              return Result::Success({
                  .ref = {.id = {"test"}, .version = 1},
                  .endpoint = {.provider = "test", .model = "script", .protocol = "test"},
                  .provider = std::make_shared<test::Model>(script),
              });
            }
            return Result::Success(ariamist::EchoModel());
          };
          state = std::make_shared<ariamist::AgentAppState>(UseApplicationTaskScope(), std::move(host));
          context.Provide(state);
        }, ariamist::InstallShell}}),
        ui(app, {.viewport = {1080, 760}, .resource_provider = std::make_shared<TestResources>()}) {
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

void EchoTest(bool retry) {
  Fixture f(retry);
  auto& ui = f.ui;
  f.state->Start();
  f.state->Start();
  if (retry) {
    ui.PumpUntil([&] { return ui.Find(UiSelector::Key("startup-issue")).Exists(); });
    Check(!ui.Find(UiSelector::Text("Startup failed once")).Exists(), "raw startup diagnostic shown");
    ui.Find(UiSelector::Text("Retry")).Tap();
  }
  f.Send();
  const auto id = f.state->active.Get();
  auto chat = ui.Find(UiSelector::Key(id.value));
  auto hello = chat.Find(UiSelector::Text("hello"));
  auto echo = chat.Find(UiSelector::Text("Echo: hello"));
  ui.PumpUntil([&] { return echo.Count() == 1 && hello.Count() == 1; });
  ui.Find(UiSelector::Text("New chat")).Tap();
  ui.PumpUntil([&] { return f.state->active.Get() != id && ui.Find(UiSelector::Key("composer")).Exists() &&
      !ui.Find(UiSelector::Text("Echo: hello")).Exists(); });
  Check(f.attempts == (retry ? 2 : 1), "duplicate startup");
  f.Close();
}

void StreamTest(std::string_view mode) {
  auto script = std::make_shared<test::Script>();
  script->fail = mode == "failure";
  Fixture f(false, script);
  f.Send();
  auto& ui = f.ui;
  auto stop = ui.Find(UiSelector::Key("agent-chat-stop"));
  ui.PumpUntil([&] { return stop.Exists() && ui.Find(UiSelector::Text("First chunk")).Exists(); });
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
  f.Send("cancel in the compact window");
  ui.PumpUntil([&] { return stop.Exists() && ui.Find(UiSelector::Text("First chunk")).Exists(); });
  visible("agent-chat-stop");
  stop.Tap();
  f.Wait([&] { return !stop.Exists() && script->stops == 1; });
  visible("chat-send/Send");
  f.Send("continue");
  f.Wait([&] { return ui.Find(UiSelector::Text("First chunk and last")).Exists(); });
  Check(script->turns == 2 && script->completions == 1, "compact cancellation affected the next run");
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
  f.Close();
}

void RecoveryTest(std::string_view mode, const char* path) {
  auto script = std::make_shared<test::Script>();
  script->fail = mode == "partial";
  script->rejection = mode == "limited" ? kit::ErrorCode::RateLimited : kit::ErrorCode::DeadlineExceeded;
  script->reject_first = script->fail ? 0 : mode == "limited" ? 3 : 1;
  const char* advice = script->fail ? "回复已中断，请核对已收到的内容后再决定是否重试。"
                       : mode == "limited" ? "已触发限流，请稍后再点击重试。"
                                           : "连接超时，请检查接口地址和网络。";
  Fixture f(false, script, path);
  f.Wait([&] { return f.state->phase.Get() == ariamist::Phase::Ready; });
  f.state->SetPreference("language", "zh");
  f.Wait([&] { return !f.state->busy && f.ui.Find(UiSelector::Text("新建对话")).Exists(); });
  f.Send("recover");
  auto retry = f.ui.Find(UiSelector::Key("agent-chat-retry"));
  f.Wait([&] { return retry.Exists() && f.ui.Find(UiSelector::Text(advice)).Exists(); });
  const auto attempts = mode == "limited" ? 3 : 1;
  auto chat = f.state->conversation.Get();
  auto before = chat->Snapshot();
  Check(script->turns == attempts && before->runs.size() == 1 && before->runs.front().state == kit::RunState::Failed,
        "unexpected replay before manual retry");
  Check(f.ui.Find(UiSelector::Text("First chunk")).Exists() == script->fail, "partial response lost");
  script->fail = false;
  retry.Tap();
  f.Wait([&] { return f.ui.Find(UiSelector::Text("First chunk and last")).Exists() && !retry.Exists(); });
  auto after = chat->Snapshot();
  Check(after->runs.size() == 2 && after->runs.back().retry_of == before->runs.front().id &&
        script->turns == attempts + 1 && !f.ui.Find(UiSelector::Text(advice)).Exists(), "incorrect retry");
  if (mode != "partial") {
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

void PaginationTest() {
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
  Check(!tree.Detach(first, "one") && tree.Detach(first, "two") && tree.Find(second)->roots.size() == 1,
        "primary removal or shared folder isolation");
  tree.Find(top)->collapsed = true;
  Check(ariamist::ProjectTree::Decode(tree.Encode()) == tree, "project metadata roundtrip failed");
  state->SaveProjects(tree);
  f.Wait([&] { return !state->busy; });
  Check(state->Projects() == tree, "session assignment failed");
  auto search = f.ui.Find(UiSelector::Key("project-search"));
  f.Wait([&] { return search.Exists(); });
  search.Tap();
  search.ReplaceText("Nested needle");
  auto match = f.ui.Find(UiSelector::Key("open-" + deep.id.value));
  f.Wait([&] { return match.Exists() && f.ui.Find(UiSelector::Key("toggle-" + first)).Exists(); });
  match.Tap();
  f.Wait([&] { return !state->busy && state->active.Get() == deep.id; });
  search.Tap();
  search.ReplaceText("");
  f.Wait([&] { return !f.ui.Find(UiSelector::Key("toggle-" + first)).Exists(); });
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
    text("Settings").Tap();
    f.Wait([&] { return key("lang-zh").Exists(); });
    ui.Pump(std::chrono::milliseconds(350));
#if ARIAMIST_DESKTOP
    Check(key("update-action").One().enabled && text("Check for updates").Exists(), "missing desktop updater");
    Check(text("Ariamist " ARIAMIST_VERSION).Exists(), "wrong app version");
#endif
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
    key("lang-zh").Tap();
    f.Wait([&] { return !state->busy && state->Preference("language") == "zh"; });
    f.Wait([&] { return text("完成").Exists(); });
#if ARIAMIST_DESKTOP
    Check(text("MCP 服务").Exists(), "MCP settings did not switch language");
    Check(text("检查更新").Exists(), "update action did not switch language");
#endif
    text("完成").Tap();
    ui.Pump(std::chrono::milliseconds(400));
    f.Wait([&] { return text("新建对话").Exists() && text("设置").Count() == 1; });
    key("toggle-sidebar").Tap();
    f.Wait([&] { return !state->busy && !text("设置").Exists(); });
    state->SetPreference("appearance", "dark");
    f.Wait([&] { return !state->busy; });
  } else {
    Check(state->Preference("language") == "zh" && state->Preference("sidebar") == "hidden" &&
          state->Preference("appearance") == "dark", "lost locale or appearance settings");
    f.Wait([&] { return text("新建对话").Exists() && key("composer").Exists(); });
    ui.SetWindowMetrics({.viewport = {480, 600}});
    ui.Pump();
    Check(text("新建对话").One().in_viewport && key("composer").One().in_viewport, "compact view clipped");
    key("toggle-sidebar").Tap();
    f.Wait([&] { return text("设置").Exists(); });
    Check(text("设置").One().in_viewport, "compact settings out of view");
    ui.SetWindowMetrics({.viewport = {480, 360}});
    ui.Pump();
    text("设置").Tap();
    f.Wait([&] { return text("完成").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    auto visible = [&](const std::string& label) {
      const auto node = text(label).One();
      Check(node.in_viewport && node.bounds.y >= 0 && node.bounds.y + node.bounds.height <= 360,
            "compact dialog action clipped");
    };
    visible("完成");
    visible("添加模型");
    text("添加模型").Tap();
    f.Wait([&] { return text("关闭").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    visible("保存");
    visible("关闭");
    text("关闭").Tap();
    f.Wait([&] { return !text("关闭").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    text("完成").Tap();
    f.Wait([&] { return !text("完成").Exists(); });
    ui.Pump(std::chrono::milliseconds(400));
    if (!key("composer").Exists()) key("toggle-sidebar").Tap();
    f.Wait([&] { return key("composer").Exists(); });
    ui.SetWindowMetrics({.viewport = {480, 600}});
    ui.Pump();
    state->SetPreference("language", "system");
    f.Wait([&] { return !state->busy; });
    ui.UpdateResourceConfiguration({.locale = Locale::FromLanguageTag("zh-CN")});
    f.Wait([&] { return text("新建对话").Exists(); });
    ui.UpdateResourceConfiguration({.locale = Locale::FromLanguageTag("en-US")});
    f.Wait([&] { return text("New chat").Exists(); });
    f.Send();
    f.Wait([&] { return text("Echo: hello").Exists(); });
  }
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
    button.Tap();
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

void ModelTest(std::string_view mode, const char* path) {
  Fixture f(false, {}, path);
  auto state = f.state;
  f.Wait([&] { return state->phase.Get() == ariamist::Phase::Ready && !state->sessions->empty(); });
  if (mode == "configure") {
    auto settings = f.ui.Find(UiSelector::Text("Settings"));
    f.Wait([&] { return settings.Exists(); });
    settings.Tap();
    auto add = f.ui.Find(UiSelector::Text("Add model"));
    f.Wait([&] { return add.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    add.Tap();
    auto name = f.ui.Find(UiSelector::Key("model-name"));
    f.Wait([&] { return name.Exists(); });
    f.ui.Pump(std::chrono::milliseconds(400));
    name.Tap();
    name.ReplaceText("model-a");
    auto secret = f.ui.Find(UiSelector::Key("model-secret"));
    secret.Tap();
    const std::string key = std::getenv("ARIAMIST_TEST_TOKEN");
    secret.ReplaceText(key);
    f.ui.Pump();
    Check(!secret.One().value.has_value() && !f.ui.Find(UiSelector::Text(key)).Exists(), "exposed token");
    f.ui.Find(UiSelector::Text("Save")).Tap();
    f.Wait([&] { return !state->busy && state->Models().size() == 2; });
    Check(state->notice.Get() == ariamist::ModelNotice::MemoryOnly, "missing memory-only notice");
    auto edited = state->Models().back();
    Check(edited.ref.version == 1 && edited.endpoint.model == "model-a", "invalid initial model");
    state->SelectModel(edited.ref.id, false);
    f.Wait([&] { return !state->busy && state->next->model == edited.ref; });
    Check(state->side_chat_needs_restart, "missing side chat restart notice");
    edited.endpoint.model = "model-b";
    state->SaveModel(edited, key);
    f.Wait([&] { return !state->busy && state->next->model->version == 2; });
    Check(state->Describe(edited.ref) == "model-a · v1", "old version discarded");
    state->SetPreference("appearance", "light");
    f.Wait([&] { return !state->busy && state->Preference("appearance") == "light"; });
    state->SelectModel({"ariamist.echo"}, true);
    f.Wait([&] { return !state->busy && state->next->model->id.value == "ariamist.echo"; });
  } else {
    Check(state->Models().size() == 2 && state->Preference("appearance") == "light", "lost settings");
    Check(state->next->model->id.value == "ariamist.echo", "lost session preference");
    state->NewChat();
    f.Wait([&] { return !state->busy && state->model_label.Get() == "model-b · v2"; });
    Check(!state->side_chat_needs_restart, "missing selection assistant after restart");
    Check(state->Describe({state->next->model->id, 1}) == "model-a · v1", "lost historical version");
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
  }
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
    if (argc != 2 && argc != 3) throw std::invalid_argument("expected a test name");
    std::string_view name = argv[1];
#if ARIAMIST_DESKTOP
    if (name == "directories") { TestDirectories(); return 0; }
    if (name == "directory_policy") { TestDirectoryPolicy(); return 0; }
#endif
#if defined(__linux__) && !defined(__ANDROID__)
    if (name == "protocols" || name == "live-probe") return RunProtocolTests(name == "live-probe");
#endif
    if (argc == 3 && (name == "store" || name == "interrupt")) StoreTest(argv[2], name == "interrupt");
    else if (name == "switch") SwitchTest();
    else if (name == "compact-stop") CompactStopTest();
    else if (name == "delete-dialog") DeleteDialogTest();
    else if (argc == 3 && (name == "locale" || name == "localized")) LocaleTest(name, argv[2]);
    else if (name == "pagination") PaginationTest();
    else if (argc == 3 && (name == "configure" || name == "configured")) ModelTest(name, argv[2]);
    else if (argc == 3 && (name == "side-chat" || name == "after-side-chat")) SideChatTest(name, argv[2]);
    else if (argc == 3 && (name == "limited" || name == "timeout" || name == "partial")) RecoveryTest(name, argv[2]);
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
