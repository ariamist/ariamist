module;

#include "access.h"

export module ariamist.workspace;

export namespace ariamist {
  using ariamist::WorkspaceAccess;
  using ariamist::BrowserControl;
#if ARIAMIST_DESKTOP
  using ariamist::FileSnapshot;
  using ariamist::Replacement;
  using ariamist::ComputerSession;
  using ariamist::ComputerDevice;
  using ariamist::ComputerAction;
  using ariamist::ComputerResult;
  using ariamist::DesktopComputer;
#endif
  using ariamist::SessionApproval;
  using ariamist::DirectoryBackend;
  using ariamist::Directory;
  using ariamist::DirectoryEntry;
  using ariamist::SkillFiles;
  using ariamist::ShellOption;
  using ariamist::ShellLog;
#if ARIAMIST_DESKTOP
  using ariamist::DesktopDirectories;
#endif
}
