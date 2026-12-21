#pragma once

#include <huxerui/agentkit/runtime.h>
#include <map>

namespace ariamist {

/// Routes exist for one explicitly initiated user command only. After delivery
/// the persisted AgentKit request ID is the sole identity used for recovery.
class Exchange final : public std::enable_shared_from_this<Exchange> {
  using Message = huxerui::agentkit::CollaborationMessageId;
  using Session = huxerui::agentkit::SessionId;
  using Run = huxerui::agentkit::RunId;
  struct Route {
    Session from;
    Session to;
    huxerui::agentkit::TimePoint deadline;
  };

public:
  huxerui::agentkit::AccessPolicy Policy(huxerui::agentkit::AccessPolicy fallback);
  huxerui::agentkit::ReceivePolicy Receive();
  huxerui::agentkit::AgentRegistration Register(huxerui::agentkit::AgentDefinition definition);
  huxerui::agentkit::Async<void> Send(std::shared_ptr<huxerui::agentkit::Conversation> chat, Session to,
                                     std::string text, huxerui::agentkit::Duration duration);
  huxerui::agentkit::Async<void> Decide(huxerui::agentkit::SessionCollaboration channel, Message id,
                                       Session session, bool approve);
private:
  huxerui::agentkit::Async<huxerui::agentkit::RunCompletion> Execute(
      huxerui::agentkit::RunContext context, huxerui::agentkit::RunInput input);
  std::map<huxerui::agentkit::ExecutionProfileId, Route> pending_;
  std::map<Run, Route> routes_;
  std::map<Message, std::pair<Session, bool>> decisions_;
};

} // namespace ariamist
