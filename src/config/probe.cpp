#include "config/providers.h"

namespace ariamist {
namespace kit = huxerui::agentkit;

kit::Async<ConnectionReport> ProbeAsync(ModelVersion model, std::string token, std::stop_token stop) {
  using Result = kit::AgentResult<ConnectionReport>;
  if (token.empty()) co_return Result::Failure({kit::ErrorCode::InvalidArgument, "Missing API key."});
  model.ref = {{"ariamist.probe"}, 1};
  auto registration = BuildProvider(model, [token = std::move(token)]() -> kit::Async<std::string> {
    co_return kit::AgentResult<std::string>::Success(token);
  });
  if (!registration.Succeeded()) co_return Result::Failure(registration.Error());
  const auto& provider = registration.Value().provider;
  ConnectionReport report{provider->Capabilities()};
  kit::ModelTurnRequest request{
      .turn = {kit::NewCommandId().value},
      .run = {kit::NewCommandId().value},
      .provider = model.ref,
      .deadline = std::chrono::time_point_cast<kit::Duration>(std::chrono::system_clock::now()) + std::chrono::seconds(20),
      .stop = stop,
  };
  request.items.emplace_back(kit::ModelContent{kit::ModelContent::Role::User, std::string("Reply with OK.")});
  auto stream = co_await provider->StartTurnAsync(std::move(request));
  if (!stream.Succeeded()) co_return Result::Failure(stream.Error());
  while (!stop.stop_requested()) {
    auto event = co_await stream.Value()->ReadAsync();
    if (!event.Succeeded()) co_return Result::Failure(event.Error());
    if (!event.Value()) break;
    const auto& item = *event.Value();
    if (auto text = std::get_if<kit::ModelTextDelta>(&item); text && !text->utf8.empty()) ++report.chunks;
    if (auto done = std::get_if<kit::ModelFinished>(&item)) {
      if (done->reason == kit::ModelFinishReason::Completed && report.chunks) co_return Result::Success(report);
      break;
    }
  }
  if (stop.stop_requested()) {
    co_await stream.Value()->StopAsync();
    co_return Result::Failure({kit::ErrorCode::AlreadyClosed, "Cancelled."});
  }
  co_return Result::Failure({kit::ErrorCode::ProtocolError, "Incomplete stream."});
}

} // namespace ariamist
