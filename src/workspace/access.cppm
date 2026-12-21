module;

#include "access.h"

export module ariamist.workspace;

export namespace ariamist {
  using ariamist::WorkspaceAccess;
  using ariamist::DirectoryBackend;
  using ariamist::Directory;
#if ARIAMIST_DESKTOP
  using ariamist::DesktopDirectories;
#endif
}
