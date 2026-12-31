#include "agent/runtime.h"

#include <algorithm>
#include <chrono>
#include <nlohmann/json.hpp>

#if ARIAMIST_USE_MODULES
import ariamist.storage;
#else
#include "storage/profile.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ScheduledPrompt, id, session, prompt, due, interval_minutes, enabled, status, last_attempt)

namespace {
constexpr auto kSchedulesKey = "scheduled-prompts/v1";

std::int64_t Now() {
  return std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

bool Valid(const ScheduledPrompt& item) {
  return !item.session.empty() && item.prompt.find_first_not_of(" \t\n\r") != std::string::npos &&
         item.due > 0 && item.interval_minutes <= 525600;
}
} // namespace

std::vector<ScheduledPrompt> AgentAppState::Schedules() const {
  const auto value = Preference(kSchedulesKey);
  if (value.empty()) return {};
  try {
    auto items = nlohmann::json::parse(value).get<std::vector<ScheduledPrompt>>();
    std::erase_if(items, [](const auto& item) { return item.id.empty() || !Valid(item); });
    return items;
  } catch (const nlohmann::json::exception&) {
    return {};
  }
}

void AgentAppState::SaveSchedule(ScheduledPrompt item) {
  if (!Valid(item)) return;
  auto items = Schedules();
  if (item.id.empty()) {
    item.id = kit::NewCommandId().value;
    items.push_back(std::move(item));
  } else {
    auto found = std::ranges::find(items, item.id, &ScheduledPrompt::id);
    if (found == items.end()) return;
    *found = std::move(item);
  }
  ChangeSchedules(std::move(items));
}

void AgentAppState::RemoveSchedule(const std::string& id) {
  auto items = Schedules();
  if (std::erase_if(items, [&](const auto& item) { return item.id == id; }))
    ChangeSchedules(std::move(items));
}

void AgentAppState::ChangeSchedules(std::vector<ScheduledPrompt> items) {
  if (phase.Get() != Phase::Ready || busy) return;
  busy = true;
  error = std::nullopt;
  schedule_timer_.Cancel();
  tasks_.Launch([self = shared_from_this(), items = std::move(items)]() -> huxerui::Task<void> {
    co_await self->PersistSchedules(items);
    self->StartScheduleTimer();
    self->FinishOperation();
  });
}

void AgentAppState::StartScheduleTimer() {
  if (phase.Get() != Phase::Ready) return;
  std::optional<std::int64_t> due;
  for (const auto& item : Schedules())
    if (item.enabled && (!due || item.due < *due)) due = item.due;
  if (!due) return;
  // Recheck the wall clock after sleep or a clock change. No worker runs without enabled tasks.
  const auto delay = std::chrono::seconds(std::clamp<std::int64_t>(*due - Now(), 1, 60));
  schedule_timer_ = tasks_.Launch([weak = weak_from_this(), delay]() -> huxerui::Task<void> {
    co_await huxerui::Delay(delay);
    auto self = weak.lock();
    if (!self || self->phase.Get() != Phase::Ready) co_return;
    self->schedule_timer_ = {};
    if (!self->busy) {
      auto items = self->Schedules();
      const auto now = Now();
      if (std::ranges::any_of(items, [&](const auto& item) { return item.enabled && item.due <= now; })) {
        self->busy = true;
        co_await self->DeliverScheduled(std::move(items));
        self->FinishOperation();
      }
    }
    self->StartScheduleTimer();
  });
}

huxerui::Task<bool> AgentAppState::PersistSchedules(const std::vector<ScheduledPrompt>& items) {
  auto encoded = nlohmann::json(items).dump();
  if (profile_) {
    auto saved = co_await profile_->set(kSchedulesKey, encoded, false);
    if (!saved.Succeeded()) {
      error = saved.Error();
      co_return false;
    }
    profile_->settings[kSchedulesKey] = std::move(encoded);
  } else {
    transient_preferences_[kSchedulesKey] = std::move(encoded);
  }
  ++settings_revision;
  co_return true;
}

huxerui::Task<void> AgentAppState::DeliverScheduled(std::vector<ScheduledPrompt> items) {
  for (auto& item : items) {
    if (phase.Get() != Phase::Ready) co_return;
    const auto now = Now();
    if (!item.enabled || item.due > now) continue;
#if ARIAMIST_DESKTOP
    if (computer.Get() && computer.Get()->chat.value == item.session) continue;
#endif
    // Open through the session service so the visible conversation and last_session stay untouched.
    auto opened = co_await runtime_->Sessions().OpenAsync(kit::SessionId{item.session});
    if (phase.Get() != Phase::Ready) co_return;
    auto snapshot = opened.Succeeded() ? opened.Value()->Snapshot() : nullptr;
    if (snapshot && (snapshot->summary.active_run || snapshot->summary.queued_inputs ||
                     snapshot->summary.pending_interactions)) continue;
    auto model = profile_ ? SessionModel(item.session) : next->model;
    if (!snapshot || snapshot->summary.lifecycle != kit::SessionLifecycle::Open || !model || Disabled(model->id)) {
      item.enabled = false;
      item.status = "failed";
      item.last_attempt = now;
      if (!co_await PersistSchedules(items)) co_return;
      continue;
    }
    // Reserve this occurrence before dispatch. After sleep, coalesce missed intervals into one run.
    item.last_attempt = now;
    item.status = "reserved";
    const auto period = 60LL * item.interval_minutes;
    if (period) item.due += ((now - item.due) / period + 1) * period;
    else item.enabled = false;
    if (!co_await PersistSchedules(items) || phase.Get() != Phase::Ready) co_return;
    kit::SendInput message{.text = item.prompt};
    kit::UserRunOptions start{.model = *model};
    auto sent = co_await opened.Value()->SendAsync(kit::NewCommandId(), std::move(message), start);
    const bool accepted = sent.Succeeded() && std::holds_alternative<kit::RunAccepted>(sent.Value().outcome);
    item.status = accepted ? "sent" : "failed";
    if (!accepted) item.enabled = false;
    if (!co_await PersistSchedules(items)) co_return;
  }
}
} // namespace ariamist
