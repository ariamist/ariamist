#include "workspace/access.h"
#include "workspace/arguments.h"

#if ARIAMIST_LINUX_WORKSPACE
#include <glib.h>
#endif

namespace ariamist::workspace {
#if ARIAMIST_LINUX_WORKSPACE
bool ValidText(std::string_view text) {
  return text.empty() || g_utf8_validate(text.data(), text.size(), nullptr);
}

bool Previewable(std::string_view text, bool multiline) {
  if (text.empty()) return true;
  if (!ValidText(text)) return false;
  for (auto p = text.data(); p < text.data() + text.size(); p = g_utf8_next_char(p)) {
    const auto ch = g_utf8_get_char(p);
    if (multiline && (ch == '\r' || ch == '\n' || ch == '\t')) continue;
    if (!g_unichar_isprint(ch) || ch == 0x2028 || ch == 0x2029) return false;
  }
  return true;
}
#elif !ARIAMIST_DESKTOP
bool Previewable(std::string_view text, bool multiline) {
  for (unsigned char ch : text) {
    if (multiline && (ch == '\r' || ch == '\n' || ch == '\t')) continue;
    if (ch < 32 || ch >= 127) return false;
  }
  return true;
}
#endif
} // namespace ariamist::workspace

namespace ariamist {
bool WorkspaceAccess::ValidPath(std::string_view path) {
  if (path.empty() || path.size() > 4096 || path.contains('\\') || !workspace::Previewable(path)) return false;
  while (true) {
    auto slash = path.find('/');
    auto part = path.substr(0, slash);
    if (part.empty() || part.front() == '.' || part.size() > 255) return false;
#ifdef _WIN32
    if (!workspace::WindowsName(part)) return false;
#endif
    if (slash == std::string_view::npos) return true;
    path.remove_prefix(slash + 1);
  }
}
} // namespace ariamist
