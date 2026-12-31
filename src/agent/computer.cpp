#include "agent/runtime.h"

#if ARIAMIST_DESKTOP
namespace ariamist {

bool AgentAppState::CanControlComputer() const {
  return phase.Get() == Phase::Ready && folders_ && conversation.Get() && !UsingPreset() &&
         next->model && folders_->ToolCapable(*next->model) && !MissingSelection() && !MissingKey();
}

std::shared_ptr<ComputerSession> AgentAppState::CurrentComputer() const {
  auto current = computer.Get();
  if (!current || !current->ready || current->revoke.stop_requested() || !CanControlComputer() ||
      active.Get() != current->chat || next->model != current->model) return {};
  return current;
}

void AgentAppState::StartComputer(std::shared_ptr<ComputerDevice> device, bool screen, std::function<bool()> foreground) {
  if (!device || !foreground || computer.Get() || !CanControlComputer() || (screen && !CanUseImages())) return;
  auto snapshot = conversation.Get()->Snapshot();
  if (!snapshot || snapshot->summary.active_run || snapshot->summary.queued_inputs || snapshot->summary.pending_interactions)
    return;
  auto grant = std::make_shared<ComputerSession>();
  grant->chat = active.Get();
  grant->model = *next->model;
  grant->screen = screen;
  grant->device = std::move(device);
  grant->foreground = std::move(foreground);
  computer_failed = false;
  computer = grant;
  tasks_.Launch([self = shared_from_this(), grant]() -> huxerui::Task<void> {
    auto started = co_await grant->worker.Run([](std::stop_token, std::shared_ptr<ComputerDevice> device,
                                                 bool screen, std::stop_token stop) {
      return device && !stop.stop_requested() && device->Start(screen, stop);
    }, grant->device, grant->screen, grant->revoke.get_token());
    if (self->computer.Get() != grant) co_return;
    if (!started || self->active.Get() != grant->chat || self->next->model != grant->model) {
      self->computer_failed = true;
      self->StopComputer();
      co_return;
    }
    grant->ready = true;
  });
}

void AgentAppState::StopComputer() {
  auto grant = computer.Get();
  if (!grant) return;
  grant->revoke.request_stop();
  computer = std::shared_ptr<ComputerSession>{};
  tasks_.Launch([grant]() -> huxerui::Task<void> {
    co_await grant->worker.Run([](std::stop_token, std::shared_ptr<ComputerDevice> device) {
      device.reset();
    }, std::move(grant->device));
  });
}

} // namespace ariamist
#endif
