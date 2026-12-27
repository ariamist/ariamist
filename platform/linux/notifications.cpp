#include "ui/notifications.h"

#include <gio/gio.h>

namespace ariamist {
namespace {

// An empty message checks availability without displaying a notification.
bool Notify(std::string message) {
  auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (!bus) return false;
  constexpr auto service = "org.freedesktop.Notifications";
  GVariant* parameters = nullptr;
  if (!message.empty()) {
    parameters = g_variant_new("(susss@as@a{sv}i)", "Ariamist", 0U, "", "Ariamist", message.c_str(),
        g_variant_new_strv(nullptr, 0), g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0), -1);
  }
  auto* reply = g_dbus_connection_call_sync(bus, service, "/org/freedesktop/Notifications", service,
      parameters ? "Notify" : "GetCapabilities", parameters, parameters ? G_VARIANT_TYPE("(u)") : G_VARIANT_TYPE("(as)"),
      G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
  g_object_unref(bus);
  if (!reply) return false;
  g_variant_unref(reply);
  return true;
}

} // namespace

huxerui::Task<bool> EnableTaskNotifications(huxerui::LocalNotificationHandle) {
  co_return co_await huxerui::RunWorker(Notify, std::string{});
}

huxerui::Task<void> ShowTaskNotification(huxerui::LocalNotificationHandle, std::string message) {
  co_await huxerui::RunWorker(Notify, std::move(message));
}

} // namespace ariamist
