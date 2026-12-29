#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ariamist {

struct ProjectRoot {
  std::string id, folder, alias;
  bool operator==(const ProjectRoot&) const = default;
};

struct ProjectNode {
  std::string id, parent, name;
  bool group = false, collapsed = false;
  std::vector<ProjectRoot> roots; // The first entry is primary.
  std::string rules;
  bool operator==(const ProjectNode&) const = default;
};

struct Membership {
  std::string project, current, anchor; // Immutable AgentKit workspace, independent of the selected root.
  bool operator==(const Membership&) const = default;
};

struct ProjectTree {
  std::vector<ProjectNode> nodes; // Sibling order follows storage order.
  std::map<std::string, Membership> chats;
  std::string rules;
  bool collapsed = false;
  // Manual order per project. An empty project ID denotes standalone chats.
  std::map<std::string, std::vector<std::string>> chat_order;
  bool operator==(const ProjectTree&) const = default;

  const ProjectNode* Find(const std::string& id) const;
  ProjectNode* Find(const std::string& id);
  Membership Of(const std::string& session) const;
  std::string Path(std::string id) const;
  std::string Add(std::string parent, std::string name, bool group);
  bool CanMove(const std::string& id, const std::string& parent) const;
  bool Move(const std::string& id, std::string parent);
  bool PlaceNode(const std::string& id, const std::string& relative, bool after);
  bool Shift(const std::string& id, int direction);
  void Remove(const std::string& id);
  void Assign(std::string session, std::string project, std::string anchor);
  void OrderChats(const std::string& project, std::vector<std::string>& ids) const;
  bool PlaceChat(const std::string& chat, const std::string& project, std::vector<std::string> siblings,
                 const std::string& relative, bool after);
  void ForgetChat(const std::string& chat);
  std::string ForFolder(const std::string& folder, std::string name);
  bool Attach(const std::string& project, const std::string& folder, std::string alias);
  bool SetFolders(const std::string& project, const std::vector<std::string>& folders);
  bool Detach(const std::string& project, const std::string& folder);
  bool Valid() const;
  std::string Encode() const;
  static std::optional<ProjectTree> Decode(const std::string& data);
};

} // namespace ariamist
