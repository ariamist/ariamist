#pragma once

#include "command.h"
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <unistd.h>

namespace ariamist::desktop {
std::optional<Directory> IdentifyRoot(const std::string& path, int fd) {
  struct statx info{};
  if (fd < 0 || statx(fd, "", AT_EMPTY_PATH, STATX_INO | STATX_BTIME, &info) != 0 ||
      !(info.stx_mask & STATX_BTIME) || !(info.stx_mask & STATX_INO)) return {};
  return Directory{path, std::to_string(info.stx_dev_major) + ":" + std::to_string(info.stx_dev_minor) + ":" +
      std::to_string(info.stx_ino) + ":" + std::to_string(info.stx_btime.tv_sec) + ":" +
      std::to_string(info.stx_btime.tv_nsec)};
}

int OpenRoot(const std::string& path) {
  if (!path.starts_with('/') || !workspace::Previewable(path)) return -1;
  const open_how how{.flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC, .resolve = RESOLVE_NO_SYMLINKS};
  return static_cast<int>(syscall(SYS_openat2, AT_FDCWD, path.c_str(), &how, sizeof(how)));
}

int OpenBelow(int root, const std::string& path, bool directory = false) {
  const open_how how{.flags = static_cast<unsigned long long>(
                         O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY | (directory ? O_DIRECTORY : 0)),
                     .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV};
  return static_cast<int>(syscall(SYS_openat2, root, path.c_str(), &how, sizeof(how)));
}

auto Changed(const struct stat& info) { return info.st_ctim; }

bool CanReplace(int fd) {
  char attributes[4096];
  auto length = flistxattr(fd, attributes, sizeof(attributes));
  if (length < 0) return errno == ENOTSUP;
  for (auto* key = attributes; key < attributes + length; key += std::strlen(key) + 1)
    if (std::string_view(key) != "security.selinux") return false;
  return true;
}
} // namespace ariamist::desktop
