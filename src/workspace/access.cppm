module;

#include "access.h"

export module ariamist.workspace;

export namespace ariamist {
  using ariamist::WorkspaceAccess;
  using ariamist::SessionApproval;
  using ariamist::DirectoryBackend;
  using ariamist::Directory;
  using ariamist::DirectoryEntry;
  using ariamist::ShellOption;
  using ariamist::ShellLog;
#if ARIAMIST_DESKTOP
  using ariamist::DesktopDirectories;
#endif
}
