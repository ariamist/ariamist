#include "ui/notifications.h"

#if !ARIAMIST_LINUX_WORKSPACE && !defined(__EMSCRIPTEN__)
namespace ariamist {
using namespace huxerui;

Task<bool> EnableTaskNotifications(LocalNotificationHandle notifications) {
  if (!notifications.Capabilities().can_show) co_return false;
  auto status = co_await notifications.CheckAuthorizationAsync();
  if (status == PermissionStatus::NotDetermined || status == PermissionStatus::Denied)
    status = co_await notifications.RequestAuthorizationAsync();
  co_return status == PermissionStatus::Granted || status == PermissionStatus::Provisional;
}

Task<void> ShowTaskNotification(LocalNotificationHandle notifications, std::string message) {
  LocalNotification notice{.identifier = "ariamist.task", .title = "Ariamist", .body = std::move(message)};
  co_await notifications.ShowAsync(std::move(notice));
}

} // namespace ariamist
#endif
