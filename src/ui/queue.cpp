#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

namespace {

using MoveQueuedInput = std::function<void(kit::QueueItemId, kit::QueueItemId)>;

struct QueueDrag {
  std::shared_ptr<kit::Conversation> conversation;
  kit::QueueItemId item;
};

[[huxerui::composable]]
View MovableInput(View content, QueueDrag row, std::optional<kit::QueueItemId> previous,
                  std::optional<kit::QueueItemId> next, MoveQueuedInput move) {
  const auto theme = UseTheme();
  const auto menu = UseMenu();
  const auto anchor = UseViewHandle();
  const auto dragging = UseState(false);
  const auto destination = UseState(false);
  const auto open = [=] {
    std::vector<MenuEntry> actions;
    if (previous) actions.emplace_back(MenuItem(app::images::ic_arrow_up, app::strings::queue_move_up, [=] { move(row.item, *previous); }));
    if (next) actions.emplace_back(MenuItem(app::images::ic_arrow_down, app::strings::queue_move_down, [=] { move(row.item, *next); }));
    menu.Show(anchor, std::move(actions));
  };
  const float size = UseCompactWorkspace() ? 40.0F : 30.0F;
  if (!previous && !next) {
    return Row {
      Column{}.With(Frame{.width = size, .height = size}).Key("queue-placeholder"),
      Column{std::move(content)}.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch)),
    }.With(CrossAlign(CrossAxisAlignment::Center));
  }
  auto handle = ActionIcon(app::images::ic_grip, app::strings::queue_reorder, open, dragging.Get(),
                           true, "queue-grip/" + row.item.value, size)
      .With(anchor, PointerCursor(dragging.Get() ? PointerCursorKind::Grabbing : PointerCursorKind::Grab),
            DragSource(row, [color = theme.colors.primary] { return Icon(app::images::ic_grip, 18.0F, color); },
                       DragGesture{.axis = Axis::Vertical, .minimum_distance = 4.0F}))
      .On<DragSourceEvents::Started>([dragging](const DragEvent&) { dragging = true; })
      .On<DragSourceEvents::Canceled>([dragging](const DragEvent&) { dragging = false; })
      .On<DragSourceEvents::Ended>([dragging](const DragDropResult&) { dragging = false; });
  const auto highlight = destination.Get() ? WithAlpha(theme.colors.primary, 0.15F) : Color::Transparent();
  return Row {
    std::move(handle),
    Column{std::move(content)}.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(CrossAlign(CrossAxisAlignment::Center), Background(highlight), CornerRadius(theme.shapes.small),
         DropTarget::Accepts<QueueDrag>([row](const QueueDrag& source) {
           return source.conversation == row.conversation && source.item != row.item;
         }))
      .On<DropEvents<QueueDrag>::Entered>([destination](const QueueDrag&, const DropEvent&) { destination = true; })
      .On<DropEvents<QueueDrag>::Exited>([destination](const QueueDrag&, const DropEvent&) { destination = false; })
      .On<DropEvents<QueueDrag>::Dropped>([=](const QueueDrag& source, const DropEvent&) {
        destination = false;
        move(source.item, row.item);
      });
}

} // namespace

void EnableQueueReordering(kit::AgentChatRunControls& controls, std::shared_ptr<kit::Conversation> conversation) {
  controls.queue_row = [conversation = std::move(conversation)](View content, const std::vector<kit::QueueItemId>& order,
                                                               std::size_t index, MoveQueuedInput move) {
    const auto& id = order.at(index);
    return MovableInput(std::move(content), {conversation, id},
        index ? std::optional{order[index - 1]} : std::nullopt,
        index + 1 < order.size() ? std::optional{order[index + 1]} : std::nullopt, std::move(move))
        .Key("queued-input/" + id.value);
  };
}

} // namespace ariamist
