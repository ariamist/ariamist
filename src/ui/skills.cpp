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
                      MenuHandle menu, ViewHandle anchor) {
  auto catalog = co_await state->ListSkills();
  loading = false;
  std::vector<MenuEntry> items;
  if (!selected->empty()) items.emplace_back(MenuItem(app::strings::skill_remove, [selected] {
    selected = std::vector<kit::SkillRef>{};
  }));
  if (catalog.Succeeded()) {
    for (const auto& skill : catalog.Value()) {
      items.emplace_back(MenuItem(SkillLabel(skill.ref), [selected, ref = skill.ref] {
        selected = std::vector{ref};
      }).Checked(selected.Get() == std::vector{skill.ref}));
    }
  }
  if (items.empty()) empty = true;
  else menu.Show(anchor, std::move(items));
}
} // namespace

void LaunchSkillsMenu(std::shared_ptr<AgentAppState> state,
                      State<std::vector<kit::SkillRef>> selected,
                      TaskScope tasks,
                      MenuHandle menu,
                      ViewHandle anchor) {
  auto loading = State<bool>{true};
  auto empty = State<bool>{false};
  tasks.Launch(ShowSkills(std::move(state), loading, std::move(selected), empty, std::move(menu), std::move(anchor)));
}

[[huxerui::composable]]
View SkillPicker() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto tasks = UseTaskScope();
  auto empty = UseState(false);
  auto loading = UseState(false);
  auto selected = workspace->drafts[state->active->value].skills;
  auto folder = state->Folder();
  if (!folder || (!folder->granted && selected->empty())) return View{};
  auto choose = [loading, empty, tasks, state, selected, menu, anchor] {
    if (loading) return;
    loading = true;
    empty = false;
    tasks.Launch(ShowSkills(state, loading, selected, empty, menu, anchor));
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
