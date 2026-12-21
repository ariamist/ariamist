#include "agent/models.h"

#include <variant>

namespace ariamist {
namespace kit = huxerui::agentkit;

namespace {

std::string ExtractLatestUserText(const kit::ModelTurnRequest& request) {
  for (auto it = request.items.rbegin(); it != request.items.rend(); ++it) {
    if (const auto* content = std::get_if<kit::ModelContent>(&*it)) {
      if (content->role == kit::ModelContent::Role::User) {
        if (const auto* text = std::get_if<std::string>(&content->body)) {
          return *text;
        }
      }
    }
  }
  return {};
}

class EchoStream final : public kit::ModelTurnStream {
public:
  explicit EchoStream(std::string reply) : reply_(std::move(reply)) {}

  kit::Async<std::optional<kit::ModelEvent>> ReadAsync() override {
    if (step_ == 0) {
      step_ = 1;
      co_return kit::AgentResult<std::optional<kit::ModelEvent>>::Success(
          kit::ModelEvent{kit::ModelTextDelta{.utf8 = reply_}});
    }
    if (step_ == 1) {
      step_ = 2;
      co_return kit::AgentResult<std::optional<kit::ModelEvent>>::Success(
          kit::ModelEvent{kit::ModelFinished{.reason = kit::ModelFinishReason::Completed}});
    }
    co_return kit::AgentResult<std::optional<kit::ModelEvent>>::Success(std::nullopt);
  }

  kit::Async<kit::ModelStopOutcome> StopAsync() override {
    step_ = 2;
    co_return kit::AgentResult<kit::ModelStopOutcome>::Success(kit::ModelStopOutcome::LocalStopped);
  }

private:
  std::string reply_;
  int step_ = 0;
};

class EchoModelProvider final : public kit::ModelProvider {
public:
  kit::ModelCapabilities Capabilities() const override {
    return {.text_stream = true};
  }

  kit::Async<std::unique_ptr<kit::ModelTurnStream>> StartTurnAsync(kit::ModelTurnRequest request) override {
    const std::string prompt = ExtractLatestUserText(request);
    std::string reply = "Echo: " + prompt;
    co_return kit::AgentResult<std::unique_ptr<kit::ModelTurnStream>>::Success(
        std::make_unique<EchoStream>(std::move(reply)));
  }
};

} // namespace

kit::ModelRegistration EchoModel() {
  return {
      .ref = {.id = {"ariamist.echo"}, .version = 1},
      .endpoint = {.provider = "local", .model = "echo", .protocol = "local-echo"},
      .provider = std::make_shared<EchoModelProvider>(),
  };
}

} // namespace ariamist
