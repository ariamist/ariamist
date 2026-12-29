#include "ui/workspace.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <nlohmann/json.hpp>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
namespace {
using Json = nlohmann::json;

struct Layout {
  bool shown;
  float width = 320.0F;
  std::vector<RightTab> tabs{{1, RightTabKind::SideChat}, {2, RightTabKind::Context}};
  std::uint64_t active = 1;
};

// Store the tab layout only. Browser URLs, file paths and live processes are transient.
std::string Encode(const Layout& pane) {
  std::vector<int> tabs;
  std::size_t active = 0;
  for (const auto& tab : pane.tabs) {
    if (tab.id == pane.active) active = tabs.size();
    tabs.push_back(static_cast<int>(tab.kind));
  }
  return Json{{"shown", pane.shown}, {"width", std::lround(pane.width)},
              {"tabs", tabs}, {"active", active}}.dump();
}

Layout Restore(const std::string& json, bool legacy, Workspace& workspace) {
  Layout pane{.shown = legacy};
  if (json.empty()) return pane;
  const auto data = Json::parse(json, nullptr, false);
  if (!data.is_object() || !data.contains("tabs") || !data["tabs"].is_array()) return pane;
  if (data.contains("shown") && data["shown"].is_boolean()) pane.shown = data["shown"].get<bool>();
  if (data.contains("width") && data["width"].is_number_integer())
    pane.width = std::clamp(data["width"].get<float>(), 220.0F, 580.0F);
  pane.tabs.clear();
  for (const auto& kind : data["tabs"]) {
    if (!kind.is_number_integer() || kind < 0 || kind > static_cast<int>(RightTabKind::Changes)) continue;
    const auto id = pane.tabs.size() < 2 ? pane.tabs.size() + 1 : workspace.next_right_tab_id++;
    pane.tabs.push_back({id, static_cast<RightTabKind>(kind.get<int>())});
  }
  auto index = data.contains("active") && data["active"].is_number_unsigned() ?
      data["active"].get<std::size_t>() : 0;
  pane.active = pane.tabs.empty() ? 0 : pane.tabs[index < pane.tabs.size() ? index : 0].id;
  return pane;
}
} // namespace

// Resolve the target layout before constructing the split view. No empty
// intermediate frame, and callbacks from old views keep their original pane.
std::shared_ptr<ToolPane> Workspace::Pane(const AgentAppState& state) {
  const auto id = state.active.Get().value;
  auto& pane = tool_panes[id];
  if (!pane) {
    auto layout = Restore(state.Preference("right_sidebar/" + id),
                          state.Preference("right_sidebar") == "visible", *this);
    auto saved = Encode(layout);
    pane = std::make_shared<ToolPane>(ToolPane{
        id, huxerui::State<bool>{layout.shown}, huxerui::State<float>{layout.width},
        huxerui::State<std::vector<RightTab>>{std::move(layout.tabs)},
        huxerui::State<std::uint64_t>{layout.active}, std::move(saved)});
  }
  return pane;
}

void BindPanes() {
  using namespace huxerui;
  const auto state = UseService<AgentAppState>();
  const auto workspace = UseService<Workspace>();
  const bool ready = state->phase.Get() == Phase::Ready;
  const auto left = std::lround(workspace->left_sidebar_width.Get());
  Lifecycle([=] {
    if (!ready) return;
    const auto text = state->Preference("sidebar_width");
    if (!workspace->left_restored) {
      int width = 0;
      if (std::from_chars(text.data(), text.data() + text.size(), width).ec == std::errc{})
        workspace->left_sidebar_width = static_cast<float>(std::clamp(width, 180, 440));
      workspace->left_restored = true;
    } else if (left != 248 || !text.empty()) {
      state->SaveLayout("sidebar_width", std::to_string(left));
    }
  }, ready, left);
  const auto pane = workspace->Pane(*state);
  Lifecycle([state, pane] {
    if (pane->session.empty() || state->phase.Get() != Phase::Ready) return;
    auto value = Encode({pane->shown.Get(), pane->width.Get(), pane->tabs.Get(), pane->active.Get()});
    if (value == pane->saved_layout) return;
    state->SaveLayout("right_sidebar/" + pane->session, value);
    pane->saved_layout = std::move(value);
  }, ready, pane, pane->shown.Get(), pane->width.Get(), pane->active.Get(), pane->tabs.Get());
}

} // namespace ariamist
