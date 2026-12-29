#include "projects/tree.h"

#include <algorithm>
#include <set>
#include <nlohmann/json.hpp>
#include <huxerui/agentkit/runtime.h>

namespace ariamist {
namespace {
std::string NewId() { return huxerui::agentkit::NewCommandId().value; }
bool Name(const std::string& name) {
  return !name.empty() && name.size() <= 240 && name.find_first_not_of(" ") != std::string::npos &&
         name.find_first_of("\r\n\t") == std::string::npos;
}
}

const ProjectNode* ProjectTree::Find(const std::string& id) const {
  auto it = std::ranges::find(nodes, id, &ProjectNode::id);
  return it == nodes.end() ? nullptr : &*it;
}

ProjectNode* ProjectTree::Find(const std::string& id) {
  return const_cast<ProjectNode*>(std::as_const(*this).Find(id));
}

Membership ProjectTree::Of(const std::string& session) const {
  auto it = chats.find(session);
  return it == chats.end() ? Membership{} : it->second;
}

std::string ProjectTree::Path(std::string id) const {
  std::string path;
  while (auto node = Find(id)) {
    path = node->name + (path.empty() ? "" : " / " + path);
    id = node->parent;
  }
  return path;
}

std::string ProjectTree::Add(std::string parent, std::string name, bool group) {
  if (!Name(name) || (!parent.empty() && (!Find(parent) || !Find(parent)->group))) return {};
  if (auto p = Find(parent)) p->collapsed = false;
  nodes.push_back({NewId(), std::move(parent), std::move(name), group});
  return nodes.back().id;
}

bool ProjectTree::CanMove(const std::string& id, const std::string& parent) const {
  if (!Find(id)) return false;
  for (auto key = parent; !key.empty();) {
    auto p = Find(key);
    if (!p || !p->group || key == id) return false;
    key = p->parent;
  }
  return true;
}

bool ProjectTree::Move(const std::string& id, std::string parent) {
  if (!CanMove(id, parent)) return false;
  Find(id)->parent = std::move(parent);
  return true;
}

bool ProjectTree::PlaceNode(const std::string& id, const std::string& relative, bool after) {
  const auto target = std::ranges::find(nodes, relative, &ProjectNode::id);
  if (id == relative || target == nodes.end() || !Move(id, target->parent)) return false;
  // Descendants are linked by ID. Only the moved node changes its storage position.
  const auto source = std::ranges::find(nodes, id, &ProjectNode::id);
  const auto position = after ? target + 1 : target;
  if (source < position) std::rotate(source, source + 1, position);
  else std::rotate(position, source, source + 1);
  return true;
}

bool ProjectTree::Shift(const std::string& id, int direction) {
  auto it = std::ranges::find(nodes, id, &ProjectNode::id);
  if (it == nodes.end() || !direction) return false;
  for (auto sibling = it; direction < 0 ? sibling != nodes.begin() : sibling + 1 != nodes.end();) {
    sibling += direction < 0 ? -1 : 1;
    if (sibling->parent == it->parent) {
      std::iter_swap(it, sibling);
      return true;
    }
  }
  return false;
}

void ProjectTree::Remove(const std::string& id) {
  auto node = Find(id);
  if (!node) return;
  for (auto& child : nodes) if (child.parent == id) child.parent = node->parent;
  std::erase_if(chats, [&](const auto& pair) { return pair.second.project == id; });
  chat_order.erase(id);
  nodes.erase(std::ranges::find(nodes, id, &ProjectNode::id));
}

void ProjectTree::Assign(std::string session, std::string project, std::string anchor) {
  auto p = Find(project);
  if (!project.empty() && (!p || p->group)) return;
  if (Of(session).project != project) ForgetChat(session);
  if (!p) return;
  chats[session] = {project, p->roots.empty() ? "" : p->roots.front().folder, anchor};
}

void ProjectTree::ForgetChat(const std::string& chat) {
  auto order = chat_order.find(Of(chat).project);
  if (order != chat_order.end()) {
    std::erase(order->second, chat);
    if (order->second.empty()) chat_order.erase(order);
  }
  chats.erase(chat);
}

void ProjectTree::OrderChats(const std::string& project, std::vector<std::string>& ids) const {
  auto it = chat_order.find(project);
  if (it == chat_order.end()) return;
  // Only reorder known slots. A newly created chat stays at the top and
  // loading older pages never pushes the first page down.
  std::set<std::string> visible(ids.begin(), ids.end());
  std::set<std::string> ranked(it->second.begin(), it->second.end());
  auto next = it->second.begin();
  for (auto& id : ids) {
    if (!ranked.contains(id)) continue;
    while (next != it->second.end() && !visible.contains(*next)) ++next;
    if (next != it->second.end()) id = *next++;
  }
}

bool ProjectTree::PlaceChat(const std::string& chat, const std::string& project,
                            std::vector<std::string> siblings, const std::string& relative, bool after) {
  const auto* dest = Find(project);
  if (chat.empty() || chat == relative || (!project.empty() && (!dest || dest->group))) return false;
  const auto old = Of(chat);
  OrderChats(project, siblings);
  std::erase(siblings, chat);
  auto pos = siblings.begin();
  if (!relative.empty()) {
    pos = std::ranges::find(siblings, relative);
    if (pos == siblings.end() || Of(relative).project != project) return false;
    if (after) ++pos;
  }
  siblings.insert(pos, chat);
  if (old.project != project) Assign(chat, project, old.anchor);
  // Keep archived and unloaded chats in their existing slots.
  auto& order = chat_order[project];
  std::set<std::string> visible(siblings.begin(), siblings.end());
  auto next = siblings.begin();
  for (auto& id : order) if (visible.contains(id)) id = *next++;
  order.insert(order.end(), next, siblings.end());
  if (auto node = Find(project)) node->collapsed = false;
  else collapsed = false;
  return true;
}

std::string ProjectTree::ForFolder(const std::string& folder, std::string name) {
  for (const auto& node : nodes)
    if (node.roots.size() == 1 && node.roots.front().folder == folder) return node.id;
  auto id = Add({}, Name(name) ? name : folder, false);
  Attach(id, folder, "main");
  return id;
}

bool ProjectTree::Attach(const std::string& project, const std::string& folder, std::string alias) {
  auto p = Find(project);
  if (!p || p->group || folder.empty()) return false;
  for (const auto& r : p->roots) if (r.folder == folder || r.alias == alias) return false;
  p->roots.push_back({NewId(), folder, std::move(alias)});
  if (!Valid()) { p->roots.pop_back(); return false; }
  if (p->roots.size() == 1)
    for (auto& [_, chat] : chats) if (chat.project == project) chat.current = folder;
  return true;
}

bool ProjectTree::SetFolders(const std::string& project, const std::vector<std::string>& folders) {
  auto p = Find(project);
  if (!p || p->group) return false;
  std::set<std::string> aliases, selected;
  for (const auto& root : p->roots) aliases.insert(root.alias);
  std::vector<ProjectRoot> ordered;
  std::size_t next = 1;
  for (const auto& folder : folders) {
    if (folder.empty() || !selected.insert(folder).second) return false;
    auto existing = std::ranges::find(p->roots, folder, &ProjectRoot::folder);
    if (existing != p->roots.end()) {
      ordered.push_back(*existing);
    } else {
      std::string alias;
      do { alias = "root" + std::to_string(next++); } while (!aliases.insert(alias).second);
      ordered.push_back({NewId(), folder, std::move(alias)});
    }
  }
  for (auto& [_, chat] : chats) {
    if (chat.project != project) continue;
    if (p->roots.empty() && !ordered.empty()) chat.current = ordered.front().folder;
    else if (!selected.contains(chat.current)) chat.current.clear();
  }
  p->roots = std::move(ordered);
  return true;
}

bool ProjectTree::Detach(const std::string& project, const std::string& folder) {
  auto p = Find(project);
  if (!p || p->roots.empty() || (p->roots.size() > 1 && p->roots.front().folder == folder)) return false;
  if (!std::erase_if(p->roots, [&](const auto& root) { return root.folder == folder; })) return false;
  for (auto& [_, chat] : chats) if (chat.project == project && chat.current == folder) chat.current.clear();
  return true;
}

bool ProjectTree::Valid() const {
  std::set<std::string> ids;
  if (rules.size() > 16384) return false;
  for (const auto& n : nodes) {
    if (n.id.empty() || !ids.insert(n.id).second || !Name(n.name) || n.rules.size() > 16384 ||
        (n.group && (!n.roots.empty() || !n.rules.empty()))) return false;
    std::set<std::string> aliases, folders, ancestors;
    for (auto parent = n.parent; !parent.empty();) {
      auto p = Find(parent);
      if (!p || !p->group || !ancestors.insert(parent).second) return false;
      parent = p->parent;
    }
    for (const auto& r : n.roots) {
      if (r.id.empty() || !ids.insert(r.id).second || r.folder.empty() || !folders.insert(r.folder).second ||
          !Name(r.alias) || r.alias.size() > 64 || !aliases.insert(r.alias).second ||
          r.alias.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
        return false;
    }
  }
  std::set<std::string> ordered;
  for (const auto& [project, list] : chat_order) {
    for (const auto& id : list)
      if (id.empty() || !ordered.insert(id).second || Of(id).project != project) return false;
  }
  for (const auto& [id, chat] : chats) {
    auto p = Find(chat.project);
    if (id.empty() || !p || p->group || (!chat.current.empty() &&
        std::ranges::find(p->roots, chat.current, &ProjectRoot::folder) == p->roots.end())) return false;
  }
  return true;
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ProjectRoot, id, folder, alias)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ProjectNode, id, parent, name, group, collapsed, roots, rules)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Membership, project, current, anchor)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ProjectTree, nodes, chats, rules, collapsed, chat_order)

std::string ProjectTree::Encode() const { return nlohmann::json(*this).dump(); }

std::optional<ProjectTree> ProjectTree::Decode(const std::string& data) {
  try {
    auto doc = nlohmann::json::parse(data);
    if (!doc.contains("chat_order")) doc["chat_order"] = nlohmann::json::object();
    auto tree = doc.get<ProjectTree>();
    if (tree.Valid()) return tree;
  } catch (const nlohmann::json::exception&) {}
  return {};
}

} // namespace ariamist
