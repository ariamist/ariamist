module;

#include "access.h"

export module ariamist.workspace;

export namespace ariamist {
  using ariamist::WorkspaceAccess;
  using ariamist::SessionApproval;
  using ariamist::DirectoryBackend;
  using ariamist::Directory;
  using ariamist::DirectoryEntry;
#if ARIAMIST_DESKTOP
  using ariamist::DesktopDirectories;
#endif
}
