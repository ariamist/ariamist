module;

#include "catalog.h"

export module ariamist.mcp;

export namespace ariamist {
  using ariamist::McpDirectory;
  using ariamist::McpHost;
  using ariamist::McpGrant;
  using ariamist::McpScope;
  using ariamist::McpAction;
  using ariamist::McpServer;
  using ariamist::McpEndpoint;
  using ariamist::McpConnection;
  using ariamist::OpenMcp;
  using ariamist::ProbeMcpAsync;
}
