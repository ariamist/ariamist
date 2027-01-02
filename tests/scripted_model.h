#pragma once

#include <huxerui/agentkit/model.h>

namespace test {
namespace kit = huxerui::agentkit;

struct Script {
  bool questions = false;
  bool browser = false;
  bool main_prompt = false;
  bool computer = false;
  std::string tool_request;
  bool fail = false;
  bool malformed = false;
  int reject_first = 0;
  kit::ErrorCode rejection = kit::ErrorCode::PermissionDenied;
  int turns = 0;
  int stops = 0;
  int completions = 0;
  std::shared_ptr<kit::ModelProvider> echo;
  std::vector<kit::ModelTurnRequest> observed;
};

class ToolStream final : public kit::ModelTurnStream {
public:
  explicit ToolStream(std::string args = {}, std::string name = "browser_control") : args_(std::move(args)), name_(std::move(name)) {}
  kit::Async<std::optional<kit::ModelEvent>> ReadAsync() override {
    using Result = kit::AgentResult<std::optional<kit::ModelEvent>>;
    switch (step_++) {
      case 0: co_return Result::Success(kit::ModelToolStarted{
          "choices", args_.empty() ? "ask_user" : name_});
      case 1: co_return Result::Success(kit::ModelToolArguments{"choices", !args_.empty() ? args_ : R"({"questions":[
        {"question":"Choose one","options":["A","B"],"recommended":"A"},
        {"question":"Choose several","options":["X","Y","Z"],"multi_select":true},
        {"question":"Optional"},
        {"question":"Other?","options":["Predefined"]},
        {"question":"Language?"}]})"});
      case 2: co_return Result::Success(kit::ModelToolFinished{"choices"});
      case 3: co_return Result::Success(kit::ModelFinished{.reason = kit::ModelFinishReason::ToolCalls});
      default: co_return Result::Success(std::nullopt);
    }
  }

  kit::Async<kit::ModelStopOutcome> StopAsync() override {
    co_return kit::AgentResult<kit::ModelStopOutcome>::Success(kit::ModelStopOutcome::LocalStopped);
  }
private:
  std::string args_;
  std::string name_;
  int step_ = 0;
};

class Stream final : public kit::ModelTurnStream {
public:
  explicit Stream(std::shared_ptr<Script> script) : script_(std::move(script)) {}

  kit::Async<std::optional<kit::ModelEvent>> ReadAsync() override {
    using Result = kit::AgentResult<std::optional<kit::ModelEvent>>;
    if (step_ == 0) {
      ++step_;
      co_return Result::Success(kit::ModelTextDelta{.utf8 = "First chunk"});
    }
    if (step_ == 1) {
      co_await huxerui::Delay(std::chrono::seconds(2));
      if (step_ == 1) {
        ++step_;
        if (script_->malformed) co_return Result::Failure({.code = kit::ErrorCode::ProtocolError,
            .message = "Malformed Chat Completions event", .provider_code = "malformed_stream_event"});
        if (script_->fail) co_return Result::Failure({.code = kit::ErrorCode::ProviderFailure,
            .message = "Script interrupted", .provider_code = "stream_interrupted"});
        co_return Result::Success(kit::ModelTextDelta{.utf8 = " and last"});
      }
    }
    if (step_ == 2) {
      ++step_;
      ++script_->completions;
      co_return Result::Success(kit::ModelFinished{.reason = kit::ModelFinishReason::Completed});
    }
    co_return Result::Success(std::nullopt);
  }

  kit::Async<kit::ModelStopOutcome> StopAsync() override {
    ++script_->stops;
    step_ = 3;
    co_return kit::AgentResult<kit::ModelStopOutcome>::Success(kit::ModelStopOutcome::LocalStopped);
  }

private:
  std::shared_ptr<Script> script_;
  int step_ = 0;
};

class Model final : public kit::ModelProvider {
public:
  explicit Model(std::shared_ptr<Script> script) : script_(std::move(script)) {}

  kit::ModelCapabilities Capabilities() const override {
    return {.text_stream = true, .tool_calls = script_->questions || script_->browser || script_->computer || script_->main_prompt,
            .image_input = script_->computer};
  }

  kit::Async<std::unique_ptr<kit::ModelTurnStream>> StartTurnAsync(kit::ModelTurnRequest request) override {
    if (script_->echo) {
      script_->observed.push_back(request);
      if ((script_->questions && script_->observed.size() == 1) || !script_->tool_request.empty())
        co_return kit::AgentResult<std::unique_ptr<kit::ModelTurnStream>>::Success(
            std::make_unique<ToolStream>(std::exchange(script_->tool_request, {}),
                script_->main_prompt ? "send_to_main" : script_->computer ? "computer_use" : "browser_control"));
      co_return co_await script_->echo->StartTurnAsync(std::move(request));
    }
    ++script_->turns;
    if (script_->turns <= script_->reject_first)
      co_return kit::AgentResult<std::unique_ptr<kit::ModelTurnStream>>::Failure(
          {.code = script_->rejection, .message = "Script rejected", .retry_after = kit::Duration{10}});
    co_return kit::AgentResult<std::unique_ptr<kit::ModelTurnStream>>::Success(std::make_unique<Stream>(script_));
  }

private:
  std::shared_ptr<Script> script_;
};

} // namespace test
