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

bool ProjectTree::Move(const std::string& id, std::string parent) {
  auto node = Find(id);
  if (!node) return false;
  for (auto key = parent; !key.empty();) {
    auto p = Find(key);
    if (!p || !p->group || key == id) return false;
    key = p->parent;
  }
  node->parent = std::move(parent);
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
  nodes.erase(std::ranges::find(nodes, id, &ProjectNode::id));
}

void ProjectTree::Assign(std::string session, std::string project, std::string anchor) {
  if (project.empty()) { chats.erase(session); return; }
  auto p = Find(project);
  if (!p || p->group) return;
  chats[session] = {project, p->roots.empty() ? "" : p->roots.front().folder, anchor};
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
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ProjectTree, nodes, chats, rules, collapsed)

std::string ProjectTree::Encode() const { return nlohmann::json(*this).dump(); }

std::optional<ProjectTree> ProjectTree::Decode(const std::string& data) {
  try {
    auto tree = nlohmann::json::parse(data).get<ProjectTree>();
    if (tree.Valid()) return tree;
  } catch (const nlohmann::json::exception&) {}
  return {};
}

} // namespace ariamist
