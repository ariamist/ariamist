#include "ui/notifications.h"

#include <emscripten.h>

namespace ariamist {
using namespace huxerui;

extern "C" EMSCRIPTEN_KEEPALIVE void AriamistNotificationPermission(CallbackCompletion<bool>* result, int granted) {
  result->Complete(granted != 0);
  delete result;
}

EM_JS(void, RequestTaskNotifications, (void* result), {
  const finish = (ok) => _AriamistNotificationPermission(result, ok ? 1 : 0);
  try {
    if (!window.isSecureContext || !window.Notification) return finish(false);
    Notification.requestPermission().then(p => finish(p === 'granted'), () => finish(false));
  } catch (_) { finish(false); }
});

EM_JS(void, NotifyTaskComplete, (const char* message), {
  try {
    if (!window.Notification || Notification.permission !== 'granted' || document.hasFocus()) return;
    const notice = new Notification('Ariamist', {body: UTF8ToString(message), tag: 'ariamist.task'});
    notice.onclick = () => { window.focus(); notice.close(); };
  } catch (_) {}
});

Task<bool> EnableTaskNotifications(LocalNotificationHandle) {
  co_return co_await AwaitCallback<bool>([](CallbackCompletion<bool> result) -> std::function<void()> {
    RequestTaskNotifications(new CallbackCompletion<bool>(std::move(result)));
    return {};
  });
}

Task<void> ShowTaskNotification(LocalNotificationHandle, std::string message) {
  NotifyTaskComplete(message.c_str());
  co_return;
}

} // namespace ariamist
