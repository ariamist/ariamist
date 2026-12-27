#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"
#include <algorithm>
#include <chrono>
#include <huxerui/transfer.h>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;
namespace {

[[huxerui::composable]]
View ShellDetails(kit::SessionId session, std::string call, bool executing) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto clipboard = UseApplication().Clipboard();
  auto scroll = UseScrollController();
  auto result = UseState(std::optional<ShellLog>{});
  auto loading = UseState(true);
  auto stopping = UseState(false);
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      for (;;) {
        auto log = co_await state->CommandLog(session, call);
        const bool updating = log ? log->running : executing;
        if (log != result.Get()) {
          const auto before = scroll.Metrics();
          const bool live = (log && log->running) || (result.Get() && result->value().running);
          result = std::move(log);
          if (live && before.maximum_offset - before.offset <= 2.0F) {
            // Wait for layout, and leave the viewport alone if the reader scrolled back.
            co_await Delay(std::chrono::milliseconds(40));
            if (scroll.IsConnected() && scroll.Offset() + 2.0F >= before.offset)
              scroll.ScrollTo(scroll.MaxOffset());
          }
        }
        loading = updating;
        if (!updating) break;
        co_await Delay(std::chrono::milliseconds(400));
      }
    });
    return [worker] { worker.Cancel(); };
  }, session.value, call, executing);
  if (!result.Get()) return Text(loading.Get() ? app::strings::starting : app::strings::shell_unavailable,
                                 TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant));
  const auto& log = result->value();
  const auto& colors = UseTheme().colors;
  StringVariant status = log.running ?
      StringVariant(stopping.Get() ? app::strings::shell_stopping :
                    log.background ? app::strings::shell_background : app::strings::shell_running) :
      log.exit_code ? StringVariant::Format(app::strings::shell_exit, *log.exit_code) :
      log.status.empty() ? StringVariant(app::strings::shell_ended) : StringVariant(log.status);
  auto output = log.output;
  // Keep the live layout small. Copy includes the full retained buffer.
  const bool tail = log.running && output.size() > 16384;
  if (tail) {
    auto begin = output.size() - 16384;
    while (begin < output.size() && (static_cast<unsigned char>(output[begin]) & 0xc0) == 0x80) ++begin;
    output.erase(0, begin);
  }
  return Column {
    Row {
      Text(std::move(status), TextRole::Label)
          .With(Grow(), Foreground(log.exit_code && *log.exit_code != 0 ? colors.error : colors.on_surface_variant)),
      log.background && log.running ? SecondaryButton(app::strings::shell_stop, [=] {
        stopping = true;
        state->StopCommand(session, call);
      }, !stopping.Get(), "shell-stop/" + call) : View{},
      ActionIcon(app::images::ic_copy, app::strings::shell_copy, [clipboard, tasks, result] {
        if (!clipboard || !result.Get()) return;
        const auto& value = result->value();
        auto text = "$ " + value.command + "\n" + value.output;
        if (clipboard->SupportsSynchronousText() && clipboard->WriteText(text)) return;
        tasks.Launch([write = clipboard->WriteItemAsync({.text = std::move(text)})]() mutable -> Task<void> {
          co_await std::move(write);
        });
      }, false, true, "shell-copy/" + call, 26.0F),
    }.With(CrossAlign(CrossAxisAlignment::Center), Spacing(6.0F)),
    Text("$ " + log.command).Style({Font::Monospace(12.5F), colors.on_surface}).Key("shell-command/" + call),
    output.empty() ? Text(log.running ? app::strings::shell_waiting : app::strings::shell_empty, TextRole::Label)
        .With(Foreground(colors.on_surface_variant)) :
        ScrollView(Text(std::move(output)).Style({Font::Monospace(12.0F), colors.on_surface})
            .Key("shell-output/" + call)).Controller(scroll).With(Frame{.max_height = 220.0F}, ScrollBar()),
    log.truncated || tail ? Text(tail ? app::strings::shell_tail : app::strings::shell_truncated, TextRole::Label)
        .With(Foreground(colors.on_surface_variant)) : View{},
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch), Padding(10.0F),
         Background(colors.surface_container_low), CornerRadius(8.0F)).Key("shell-log/" + call);
}

} // namespace

[[huxerui::composable]]
View BackgroundCommandsPanel() {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  const auto session = host->active.Get();
  auto ids = UseState(std::vector<std::string>{});
  auto expanded = UseState(false);
  Lifecycle([=] {
    auto worker = tasks.Launch([=]() -> Task<void> {
      while (host->active.Get() == session) {
        auto current = host->BackgroundCommands();
        if (current != ids.Get()) ids = std::move(current);
        co_await Delay(std::chrono::seconds(1));
      }
    });
    return [worker] { worker.Cancel(); };
  }, session.value);
  if (ids->empty()) return View{};
  std::vector<View> rows;
  if (expanded.Get()) {
    for (const auto& id : ids.Get())
      rows.push_back(ShellDetails(session, id, false).Key("job/" + id));
  }
  return Column {
    CompactPillButton(StringVariant::Format(app::strings::shell_jobs, ids->size()),
        [expanded] { expanded = !expanded.Get(); },
        expanded.Get() ? app::images::ic_chevron_down : app::images::ic_chevron_right,
        false, true, "background-jobs"),
    rows.empty() ? View{} : ScrollView(Column(std::move(rows)).With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)))
        .With(Frame{.max_height = 240.0F}, ScrollBar()),
  }.With(Spacing(4.0F), Padding(6.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

std::optional<View> ChatContentBlock(const kit::Message& message, const kit::ContentBlock& block,
                                     std::shared_ptr<kit::Conversation> chat) {
  const auto* tool = std::get_if<kit::ToolBlock>(&block.body);
  if (!tool) return ChatImageBlock(message, block, std::move(chat));
  auto snapshot = chat->Snapshot();
  if (!snapshot || block.id.value != tool->call.value) return {};
  auto it = std::ranges::find(snapshot->tools, tool->call, &kit::ToolCallSnapshot::id);
  if (it == snapshot->tools.end() || it->tool.catalog || it->tool.id.value != "shell" ||
      it->state == kit::ToolCallState::Denied) return {};
  return ShellDetails(snapshot->summary.id, it->id.value, it->state == kit::ToolCallState::Executing);
}
} // namespace ariamist
