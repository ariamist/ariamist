#pragma once
#include "workspace/computer.h"
#include <gio/gio.h>
#include <unistd.h>
#include <chrono>

namespace ariamist::desktop {

using Reply = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
inline Reply Call(GDBusConnection* bus, const char* service, const char* path, const char* interface,
                  const char* method, GVariant* args, const char* type, int timeout = 350) {
  return {g_dbus_connection_call_sync(bus, service, path, interface, method, args, G_VARIANT_TYPE(type),
          G_DBUS_CALL_FLAGS_NONE, timeout, nullptr, nullptr), g_variant_unref};
}

// AT-SPI objects are identified by a unique bus name and object path, not by their row in a fresh tree.
class Accessibility {
  struct Node {
    std::string bus, path;
    bool operator==(const Node&) const = default;
  };
  struct Control {
    Node node;
    std::string label;
  };
  GDBusConnection* bus_ = nullptr;
  std::vector<Control> controls_;
  Node window_;
  std::stop_token stop_;
  std::chrono::steady_clock::time_point deadline_;
  static constexpr auto kAccessible = "org.a11y.atspi.Accessible";
  // org.a11y.atspi.StateType bits in the first word of Accessible.GetState.
  static constexpr unsigned kActive = 1 << 1, kEditable = 1 << 7, kSensitive = 1 << 24, kShowing = 1 << 25;

  bool Stopped() const { return stop_.stop_requested() || std::chrono::steady_clock::now() >= deadline_; }

  Reply Read(const Node& node, const char* method, const char* type) {
    return Call(bus_, node.bus.c_str(), node.path.c_str(), kAccessible, method, nullptr, type);
  }

  std::vector<Node> Children(const Node& parent) {
    std::vector<Node> result;
    if (Stopped()) return result;
    if (auto reply = Read(parent, "GetChildren", "(a(so))")) {
      Reply children{g_variant_get_child_value(reply.get(), 0), g_variant_unref};
      for (gsize i = 0; i < std::min<gsize>(g_variant_n_children(children.get()), 160); ++i) {
        const char *bus, *path;
        g_variant_get_child(children.get(), i, "(&s&o)", &bus, &path);
        if (bus[0] == ':' && (parent.bus[0] != ':' || bus == parent.bus)) result.push_back({bus, path});
      }
    }
    return result;
  }

  unsigned State(const Node& node) {
    if (auto reply = Read(node, "GetState", "(au)")) {
      Reply bits{g_variant_get_child_value(reply.get(), 0), g_variant_unref};
      guint32 word = 0;
      if (g_variant_n_children(bits.get())) g_variant_get_child(bits.get(), 0, "u", &word);
      return word;
    }
    return 0;
  }

  std::string Label(const Node& node) {
    // GTK reports both entries and password fields as "text box" in GetRoleName.
    auto id = Read(node, "GetRole", "(u)");
    guint32 number = 0;
    if (id) g_variant_get(id.get(), "(u)", &number);
    if (!number || number == 40) return {}; // ATSPI_ROLE_PASSWORD_TEXT
    auto role = Read(node, "GetRoleName", "(s)");
    if (!role) return {};
    const char* name;
    g_variant_get(role.get(), "(&s)", &name);
    if (!*name || std::string_view(name) == "password text") return {};
    auto prop = Call(bus_, node.bus.c_str(), node.path.c_str(), "org.freedesktop.DBus.Properties", "Get",
                     g_variant_new("(ss)", kAccessible, "Name"), "(v)");
    if (!prop) return {};
    GVariant* value;
    g_variant_get(prop.get(), "(v)", &value);
    Reply label{value, g_variant_unref};
    if (!g_variant_is_of_type(value, G_VARIANT_TYPE_STRING)) return {};
    return std::string(name) + " " + g_variant_get_string(value, nullptr);
  }

  Node Active() {
    for (auto& app : Children({"org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root"})) {
      if (Stopped()) break;
      auto pid = Call(bus_, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                      "GetConnectionUnixProcessID", g_variant_new("(s)", app.bus.c_str()), "(u)");
      guint32 id = 0;
      if (pid) g_variant_get(pid.get(), "(u)", &id);
      if (!id || id == static_cast<unsigned>(getpid())) continue;
      for (auto& window : Children(app)) {
        if (Stopped()) return {};
        if (State(window) & kActive) return window;
      }
    }
    return {};
  }

  void Visit(const Node& node, int depth, std::string& text) {
    if (depth > 18 || Stopped() || controls_.size() >= 128 || text.size() >= 30000) return;
    unsigned bits = State(node);
    if (depth && !(bits & kShowing)) return;
    auto label = Label(node);
    if (label.empty()) return;
    if (label.size() < 512) {
      controls_.push_back({node, label});
      text += std::to_string(controls_.size()) + " " + std::string(depth, ' ') + label + "\n";
    }
    for (auto& child : Children(node)) Visit(child, depth + 1, text);
  }

public:
  ~Accessibility() { g_clear_object(&bus_); }

  bool Start(GDBusConnection* session) {
    auto reply = Call(session, "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress", nullptr, "(s)", 2000);
    if (!reply) return false;
    const char* address;
    g_variant_get(reply.get(), "(&s)", &address);
    bus_ = g_dbus_connection_new_for_address_sync(address,
        GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, nullptr);
    return bus_;
  }

  ComputerResult Perform(const ComputerAction& cmd, std::stop_token stop) {
    if (!bus_) return {};
    stop_ = stop;
    deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    if (cmd.action == "inspect") {
      controls_.clear();
      window_ = Active();
      std::string text;
      if (!window_.bus.empty()) Visit(window_, 0, text);
      return {text};
    }
    if (cmd.element <= 0 || size_t(cmd.element) > controls_.size() || Active() != window_) return {};
    auto& [node, label] = controls_[cmd.element - 1];
    const bool edit = cmd.action == "set_text";
    unsigned required = kShowing | kSensitive | (edit ? kEditable : 0);
    if ((State(node) & required) != required || Label(node) != label || Stopped()) return {};
    auto response = Call(bus_, node.bus.c_str(), node.path.c_str(),
        edit ? "org.a11y.atspi.EditableText" : "org.a11y.atspi.Action", edit ? "SetTextContents" : "DoAction",
        edit ? g_variant_new("(s)", cmd.text.c_str()) : g_variant_new("(i)", 0), "(b)", 1500);
    gboolean done = false;
    if (response) g_variant_get(response.get(), "(b)", &done);
    return {done ? "OK" : ""};
  }
};

} // namespace ariamist::desktop
