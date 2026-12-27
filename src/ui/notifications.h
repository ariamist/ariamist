#pragma once

#include <huxerui/system.h>

namespace ariamist {

huxerui::Task<bool> EnableTaskNotifications(huxerui::LocalNotificationHandle notifications);
huxerui::Task<void> ShowTaskNotification(huxerui::LocalNotificationHandle notifications, std::string message);

} // namespace ariamist
