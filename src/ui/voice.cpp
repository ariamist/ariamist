#include <app_resources.h>
#include "ui/design.h"
#include "ui/workspace.h"

#include <huxerui/speech.h>

#include <memory>
#include <string>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace speech = huxerui::speech;

void InstallSpeech(ApplicationContext& context) {
  (void)context;
  UseService<Workspace>()->speech = UseService<speech::SpeechRecognizer>();
}

[[huxerui::composable]]
View VoiceButton() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  const auto& theme = UseTheme();
  const auto session_id = state->active->value;
  auto draft_text_state = workspace->drafts[session_id].text;
  auto checked = UseState(false);
  auto available = UseState(false);
  auto listening = UseState(false);
  auto error = UseState(std::string{});
  auto session = UseState(std::shared_ptr<speech::RecognitionSession>{});
  const auto permission_error = UseString(app::strings::voice_permission);
  const auto unavailable_error = UseString(app::strings::voice_unavailable);

  Lifecycle([workspace, tasks, checked, available, session] {
    checked = false;
    available = false;
    if (workspace->speech) {
      auto recognizer = workspace->speech;
      auto worker = tasks.Launch([recognizer, checked, available]() -> Task<void> {
        auto capabilities = co_await recognizer->QueryCapabilitiesAsync();
        checked = true;
        available = capabilities.Succeeded() && capabilities.Value().available;
      });
      return std::function<void()>{[tasks, worker, session] {
        worker.Cancel();
        if (auto current = session.Get()) tasks.Launch([current]() -> Task<void> { co_await current->CancelAsync(); });
      }};
    }
    return std::function<void()>{[tasks, session] {
      if (auto current = session.Get()) tasks.Launch([current]() -> Task<void> { co_await current->CancelAsync(); });
    }};
  });

  auto start = [=] {
    error = {};
    if (!workspace->speech) {
      error = unavailable_error;
      return;
    }
    auto recognizer = workspace->speech;
    auto draft_text = draft_text_state;
    tasks.Launch([recognizer, draft_text, listening, error, session, permission_error]() -> Task<void> {
      auto access = co_await recognizer->RequestAccessAsync();
      if (!access.Succeeded()) {
        error = access.Error().message;
        co_return;
      }
      if (!access.Value().Ready()) {
        error = permission_error;
        co_return;
      }
      auto committed = std::make_shared<std::string>(draft_text->text);
      speech::RecognitionCallbacks callbacks;
      callbacks.on_state_changed = [listening](speech::RecognitionState current) {
        listening = current == speech::RecognitionState::Starting ||
                    current == speech::RecognitionState::Listening ||
                    current == speech::RecognitionState::Finalizing;
      };
      callbacks.on_result = [draft_text, committed](const speech::RecognitionResult& result) {
        if (result.is_final) {
          *committed += result.text;
          draft_text = TextEditingValue::FromText(*committed);
        } else {
          draft_text = TextEditingValue::FromText(*committed + result.text);
        }
      };
      callbacks.on_ended = [listening, error](const speech::RecognitionEnded& ended) {
        listening = false;
        if (ended.reason == speech::RecognitionEndReason::Failed && ended.error) error = ended.error->message;
      };
      auto started = co_await recognizer->StartAsync({.interim_results = true, .continuous = true,
                                                       .offline = speech::OfflinePolicy::Auto,
                                                       .auto_punctuation = true},
          std::move(callbacks));
      if (!started.Succeeded()) {
        error = started.Error().message;
        listening = false;
        co_return;
      }
      session = std::make_shared<speech::RecognitionSession>(std::move(started).Value());
    });
  };

  auto stop = [=] {
    if (auto current = session.Get()) {
      tasks.Launch([current, error]() -> Task<void> {
        auto finished = co_await current->FinishAsync();
        if (!finished.Succeeded()) error = finished.Error().message;
      });
    } else {
      listening = false;
    }
  };

  const bool active = listening.Get();
  const bool usable = workspace->speech && available.Get();
  StringVariant tip;
  if (!workspace->speech || (checked.Get() && !available.Get())) tip = StringVariant(app::strings::voice_unavailable);
  else if (!error->empty()) tip = StringVariant(error.Get());
  else tip = StringVariant(active ? app::strings::voice_stop : app::strings::voice_input);

  return Row {
    Icon(app::images::ic_mic, kComposerIconSize, active ? theme.colors.on_primary : theme.colors.on_surface_variant),
  }.With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center),
         kComposerActionFrame,
         Background(active ? theme.colors.error : Color::Transparent()),
         CornerRadius(kComposerActionRadius), CircleHover(theme), Enabled{usable}, Tooltip(std::move(tip)))
      .OnClick([=] {
        if (listening.Get()) stop();
        else start();
      }).Key("voice-button");
}

} // namespace ariamist
