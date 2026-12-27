#include <huxerui/app.h>
#include <huxerui/system.h>

int main() {
  try {
#ifdef NDEBUG
    huxerui::windows::RegisterLocalNotifications(
        "org.ariamist.app", "Ariamist", "{839E48D7-15F1-46CA-A59D-75D4B1530A34}");
#else
    huxerui::windows::RegisterLocalNotifications(
        "org.ariamist.app.development", "Ariamist Dev", "{0FA0A99A-EF20-4078-AFC2-61B6D325503F}");
#endif
  } catch (const std::exception&) {
    // A portable copy may already own the toast identity. Keep startup usable.
  }
  return huxerui::RunApplication();
}
