#pragma once

// Accept the SDK's CF_ENUM typedef extension only while reading its headers.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Welaborated-enum-base"
#include <CoreFoundation/CoreFoundation.h>
#pragma clang diagnostic pop
#include <sys/acl.h>

namespace ariamist::workspace {
bool ValidText(std::string_view text) {
  if (text.empty()) return true;
  if (text.contains('\0')) return false;
  auto value = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(text.data()), text.size(),
                                       kCFStringEncodingUTF8, false);
  if (!value) return false;
  CFRelease(value);
  return true;
}

bool Previewable(std::string_view text, bool multiline) {
  if (text.empty()) return true;
  auto value = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(text.data()), text.size(),
                                       kCFStringEncodingUTF8, false);
  if (!value) return false;
  const auto controls = CFCharacterSetGetPredefined(kCFCharacterSetControl);
  bool valid = true;
  for (CFIndex i = 0; i < CFStringGetLength(value); ++i) {
    auto ch = CFStringGetCharacterAtIndex(value, i);
    if (multiline && (ch == '\r' || ch == '\n' || ch == '\t')) continue;
    if (CFCharacterSetIsCharacterMember(controls, ch) || ch == 0x061c || ch == 0xfeff ||
        (ch >= 0x200b && ch <= 0x200f) || (ch >= 0x2028 && ch <= 0x202e) ||
        (ch >= 0x2060 && ch <= 0x206f)) {
      valid = false;
      break;
    }
  }
  CFRelease(value);
  return valid;
}
} // namespace ariamist::workspace

namespace ariamist::desktop {
std::optional<Directory> IdentifyRoot(const std::string& path, int fd) {
  struct stat info{};
  if (fd < 0 || fstat(fd, &info) != 0 || !S_ISDIR(info.st_mode)) return {};
  return Directory{path, std::to_string(info.st_dev) + ":" + std::to_string(info.st_ino) + ":" +
      std::to_string(info.st_birthtimespec.tv_sec) + ":" + std::to_string(info.st_birthtimespec.tv_nsec)};
}

int OpenRoot(const std::string& path) {
  if (!path.starts_with('/') || !workspace::Previewable(path)) return -1;
  return open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW_ANY);
}

// Each component is relative to a pinned directory. Never follow an alias into another volume.
int OpenBelow(int root, const std::string& path, bool directory = false) {
  struct stat base{};
  if (fstat(root, &base) != 0) return -1;
  if (path == "." && directory) return dup(root);
  if (!WorkspaceAccess::ValidPath(path, true)) { errno = EINVAL; return -1; }
  int parent = root;
  for (std::size_t start = 0;;) {
    auto slash = path.find('/', start);
    auto name = path.substr(start, slash - start);
    int flags = O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | O_NOFOLLOW_ANY;
    if (directory || slash != std::string::npos) flags |= O_DIRECTORY;
    int child = openat(parent, name.c_str(), flags);
    int error = errno;
    if (parent != root) close(parent);
    if (child < 0) { errno = error; return -1; }
    struct stat info{};
    if (fstat(child, &info) != 0 || info.st_dev != base.st_dev || (info.st_flags & UF_HIDDEN)) {
      close(child);
      errno = EACCES;
      return -1;
    }
    if (slash == std::string::npos) return child;
    start = slash + 1;
    parent = child;
  }
}

auto Changed(const struct stat& info) { return info.st_ctimespec; }

bool CanReplace(int fd) {
  struct stat info{};
  if (fstat(fd, &info) != 0 || info.st_flags != 0 || flistxattr(fd, nullptr, 0, 0) != 0) return false;
  auto acl = acl_get_fd_np(fd, ACL_TYPE_EXTENDED);
  if (!acl) return errno == ENOENT;
  acl_entry_t entry{};
  int result = acl_get_entry(acl, ACL_FIRST_ENTRY, &entry);
  int error = errno;
  acl_free(acl);
  return result < 0 && error == EINVAL;
}
} // namespace ariamist::desktop
