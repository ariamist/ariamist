#include "agent/compaction.h"

#include <algorithm>
#include <set>

namespace ariamist {
namespace {
namespace kit = huxerui::agentkit;
using Policy = kit::HistoryCompaction;
using Role = kit::ModelContent::Role;

struct Excerpt {
  std::string_view label;
  std::string_view line;
  std::size_t order;
  unsigned priority;
  std::string selected;
};

unsigned Priority(std::string_view line, Role role) {
  // Keep user constraints and decisions even when surrounded by build output.
  std::string lower(line);
  for (char& c : lower) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  for (const auto* marker : {"error", "failed", "exception", "todo", "pending", "must", "do not", "decided",
                             "requirement", "错误", "报错", "失败", "待办", "未完成", "决定", "必须", "不要", "禁止"})
    if (lower.contains(marker)) return 4;
  if (lower.starts_with("[info") || lower.starts_with("[debug") || lower.starts_with("debug:") ||
      lower.starts_with("info:") || lower.starts_with("building ") || lower.starts_with("progress:") ||
      (line.starts_with('[') && (lower.contains("] building ") || lower.contains("] built target ")))) return 0;
  if (role == Role::User) return 3;
  return role == Role::Context ? 2 : 1;
}

// Token estimates are the same ones AgentKit uses to admit the final request.
std::string Clip(std::string_view line, std::uint64_t room, Policy::Estimate estimate) {
  if (estimate(line) <= room) return std::string(line);
  if (room <= estimate("…")) return {};
  // Preserve both the start of a request and trailing identifiers or diagnostics.
  auto bytes = std::min<std::size_t>(line.size(), room * 3);
  while (bytes > 1) {
    auto left = bytes * 2 / 3;
    auto right = line.size() - (bytes - left);
    while (left && (static_cast<unsigned char>(line[left]) & 0xc0) == 0x80) --left;
    while (right < line.size() && (static_cast<unsigned char>(line[right]) & 0xc0) == 0x80) ++right;
    auto result = std::string(line.substr(0, left)) + "…" + std::string(line.substr(right));
    if (estimate(result) <= room) return result;
    bytes = bytes * 3 / 4;
  }
  return {};
}

std::string Extract(std::span<const kit::ModelItem> items, std::uint64_t budget,
                    Policy::Estimate estimate, Policy::Mode mode) {
  constexpr std::string_view heading = "Summary of earlier conversation:\n";
  std::vector<Excerpt> excerpts;
  std::set<std::pair<Role, std::string_view>> seen;
  // Visit newest first so repeated lines keep their latest position.
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    auto content = std::get_if<kit::ModelContent>(&*it);
    auto text = content ? std::get_if<std::string>(&content->body) : nullptr;
    if (!text) continue;
    auto role = content->role;
    std::string_view rest(*text);
    if (role == Role::Context && rest.starts_with(heading)) rest.remove_prefix(heading.size());
    while (!rest.empty()) {
      const auto split = rest.rfind('\n');
      auto line = split == std::string_view::npos ? rest : rest.substr(split + 1);
      rest = split == std::string_view::npos ? std::string_view{} : rest.substr(0, split);
      auto start = line.find_first_not_of(" \t\r");
      if (start == std::string_view::npos) continue;
      line = line.substr(start, line.find_last_not_of(" \t\r") + 1 - start);
      if (!seen.emplace(role, line).second) continue;
      const auto label = role == Role::User ? "User: " : role == Role::Assistant ? "Agent: " : "";
      excerpts.push_back({label, line, excerpts.size(), Priority(line, role), {}});
    }
  }
  std::stable_sort(excerpts.begin(), excerpts.end(), [](const auto& a, const auto& b) {
    return a.priority > b.priority;
  });
  auto remaining = budget;
  for (auto& excerpt : excerpts) {
    auto overhead = estimate(excerpt.label) + (remaining == budget ? 0 : 1);
    auto cost = estimate(excerpt.line);
    if (overhead + cost > remaining) {
      // Never silently lose a substantive line in hybrid mode.
      if (mode == Policy::Mode::Hybrid && excerpt.priority) return {};
      if (remaining <= overhead || (!excerpt.priority && remaining != budget)) continue;
      excerpt.selected = Clip(excerpt.line, std::min<std::uint64_t>(remaining - overhead, 128), estimate);
    } else {
      excerpt.selected = excerpt.line;
    }
    if (!excerpt.selected.empty()) remaining -= overhead + estimate(excerpt.selected);
  }
  std::ranges::sort(excerpts, std::greater{}, &Excerpt::order);
  std::string result;
  for (const auto& excerpt : excerpts) {
    if (excerpt.selected.empty()) continue;
    if (!result.empty()) result += '\n';
    result += excerpt.label;
    result += excerpt.selected;
  }
  return result;
}
} // namespace

huxerui::agentkit::HistoryCompaction CompactionPolicy(std::string_view preference) {
  auto mode = preference == "local" ? Policy::Mode::Local :
              preference == "model" ? Policy::Mode::Model : Policy::Mode::Hybrid;
  return {mode, Extract};
}
} // namespace ariamist
