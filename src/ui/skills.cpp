#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

namespace {
std::string SkillLabel(const kit::SkillRef& ref) {
  return "skills/" + ref.id.value + " · v" + std::to_string(ref.version);
}

Task<void> ShowSkills(std::shared_ptr<AgentAppState> state, State<bool> loading,
                      State<std::vector<kit::SkillRef>> selected, State<bool> empty,
                      PopupHandle popup, ViewHandle anchor) {
  auto catalog = co_await state->ListSkills();
  loading = false;
  std::vector<CheckPopupEntry> items;
  if (!selected->empty()) items.push_back({
      .icon = app::images::ic_window_close, .label = app::strings::skill_remove,
      .on_click = [selected] { selected = std::vector<kit::SkillRef>{}; },
  });
  if (catalog.Succeeded()) {
    for (const auto& skill : catalog.Value()) {
      items.push_back({
          .icon = app::images::ic_skill, .label = SkillLabel(skill.ref),
          .checked = selected.Get() == std::vector{skill.ref},
          .on_click = [selected, ref = skill.ref] { selected = std::vector{ref}; },
      });
    }
  }
  if (items.empty()) empty = true;
  else ShowCheckPopup(popup, anchor, std::move(items));
}
} // namespace

void LaunchSkillsMenu(std::shared_ptr<AgentAppState> state,
                      State<std::vector<kit::SkillRef>> selected,
                      TaskScope tasks,
                      PopupHandle popup,
                      ViewHandle anchor) {
  auto loading = State<bool>{true};
  auto empty = State<bool>{false};
  tasks.Launch(ShowSkills(std::move(state), loading, std::move(selected), empty, std::move(popup), std::move(anchor)));
}

[[huxerui::composable]]
View SkillPicker() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto popup = UsePopup();
  auto anchor = UseViewHandle();
  auto tasks = UseTaskScope();
  auto empty = UseState(false);
  auto loading = UseState(false);
  auto selected = workspace->drafts[state->active->value].skills;
  auto folder = state->Folder();
  if (!folder || (!folder->granted && selected->empty())) return View{};
  auto choose = [loading, empty, tasks, state, selected, popup, anchor] {
    if (loading) return;
    loading = true;
    empty = false;
    tasks.Launch(ShowSkills(state, loading, selected, empty, popup, anchor));
  };
  auto label = selected->empty() ? UseString(app::strings::skill_choose) : SkillLabel(selected->front());
  return Column {
    CompactPillButton(label, choose, app::images::ic_skill, !selected->empty(),
                      !loading && !state->busy, "skill-picker").With(anchor),
    empty ? Text(app::strings::skill_empty, TextRole::Label)
        .With(Foreground(UseTheme().colors.on_surface_variant)) : View{},
  }.With(Spacing(4.0F));
}
} // namespace ariamist
