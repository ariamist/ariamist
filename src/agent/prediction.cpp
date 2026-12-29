#include "agent/runtime.h"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {

// Only offer a short, visible continuation. Never insert a second line or a control character.
std::string Continuation(std::string_view text) {
  std::size_t end = 0;
  unsigned count = 0;
  while (end < text.size() && count < 36) {
    auto c = static_cast<unsigned char>(text[end]);
    if (c < 0x20 || c == 0x7f) break;
    if ((c & 0xc0) != 0x80) ++count;
    ++end;
  }
  while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
  text = text.substr(0, end);
  while (text.ends_with(' ')) text.remove_suffix(1);
  return std::string(text);
}

std::string LocalPrediction(const std::string& draft, const std::shared_ptr<kit::Conversation>& chat) {
  // Prefer recent messages with the longest matching suffix. Stay inside the active chat.
  std::string_view tail(draft);
  if (tail.size() > 96) tail.remove_prefix(tail.size() - 96);
  std::size_t best = 0;
  std::string result;
  auto consider = [&](std::string_view sample) {
    if (sample.size() > 2048 || sample.starts_with('/')) return;
    for (std::size_t n = tail.size(); n > best && n >= 3; --n) {
      const auto key = tail.substr(tail.size() - n);
      const auto first = static_cast<unsigned char>(key.front());
      if ((first & 0xc0) == 0x80 || (n == 3 && first >= 0xe0) || (n == 4 && first >= 0xf0)) continue;
      if (std::isalpha(static_cast<unsigned char>(key.front())) && draft.size() > n &&
          std::isalpha(static_cast<unsigned char>(draft[draft.size() - n - 1]))) continue;
      auto pos = sample.find(key);
      while (pos != std::string_view::npos && pos && std::isalpha(first) &&
             std::isalpha(static_cast<unsigned char>(sample[pos - 1])))
        pos = sample.find(key, pos + 1);
      if (pos == std::string_view::npos || pos + n == sample.size()) continue;
      auto suffix = Continuation(sample.substr(pos + n));
      if (suffix.empty()) continue;
      best = n;
      result = std::move(suffix);
      return;
    }
  };
  if (auto snapshot = chat ? chat->Snapshot() : nullptr) {
    int remaining = 32;
    for (auto it = snapshot->messages.rbegin(); it != snapshot->messages.rend() && remaining-- > 0; ++it) {
      if (it->author != kit::MessageAuthor::User || it->state != kit::MessageState::Complete) continue;
      for (const auto& block : it->blocks)
        if (auto text = std::get_if<kit::TextBlock>(&block.body)) consider(text->text);
      if (best == tail.size()) return result;
    }
  }
  for (const char* example : {
      "请帮我分析一下这个问题", "帮我检查一下这段代码", "请解释一下这段代码的作用",
      "请总结一下上面的内容", "请给出一个具体的例子", "请翻译成中文", "请翻译成英文",
      "如何解决这个问题", "能不能详细解释一下", "继续上面的任务", "帮我写一个测试用例",
      "Please explain how this works", "Please review this code", "Can you give me an example?",
      "How do I fix this error?", "Summarize the main points", "Write a test for this function",
      "Translate this into English", "Help me understand this code"}) consider(example);
  return result;
}
} // namespace

huxerui::Task<std::string> AgentAppState::PredictDraft(std::string text, std::stop_token stop) {
  const auto mode = Preference("draft_prediction");
  if (mode == "off" || text.empty() || text.front() == '/' || text.size() > 1024 || stop.stop_requested())
    co_return std::string{};
  if (mode != "model") co_return LocalPrediction(text, conversation.Get());
  auto model = SelectedModel();
  if (!model || model->ref.id.value == "ariamist.echo")
    co_return LocalPrediction(text, conversation.Get());
  if (MissingSelection() || MissingKey() || phase.Get() != Phase::Ready) co_return std::string{};

  // A separate, tool-free turn. No session history, files, or server continuation.
  model->reasoning_effort.clear();
  if (!model->max_output_tokens || model->max_output_tokens > 32) model->max_output_tokens = 32;
  auto registration = Configured(*model);
  if (!registration.Succeeded()) co_return LocalPrediction(text, conversation.Get());
  kit::ModelTurnRequest request{
      .turn = {kit::NewCommandId().value},
      .run = {kit::NewCommandId().value},
      .provider = model->ref,
      .allow_server_state = false,
      .instructions = "Complete the user's unfinished message in their language. Return only the short missing suffix, "
                      "including a leading space if needed. Do not answer the message, repeat it or add quotes.",
      .deadline = std::chrono::time_point_cast<kit::Duration>(std::chrono::system_clock::now()) + std::chrono::seconds(8),
      .stop = stop,
  };
  request.items.emplace_back(kit::ModelContent{kit::ModelContent::Role::User, text});
  auto stream = co_await registration.Value().provider->StartTurnAsync(std::move(request));
  if (!stream.Succeeded()) co_return std::string{};
  std::string output;
  while (!stop.stop_requested() && output.size() < 160) {
    auto event = co_await stream.Value()->ReadAsync();
    if (!event.Succeeded() || !event.Value()) co_return std::string{};
    if (auto delta = std::get_if<kit::ModelTextDelta>(&*event.Value()); delta && delta->show_in_transcript) {
      output += delta->utf8;
      if (output.contains('\n')) break;
    }
    if (auto end = std::get_if<kit::ModelFinished>(&*event.Value())) {
      if (end->reason != kit::ModelFinishReason::Completed && end->reason != kit::ModelFinishReason::Length)
        co_return std::string{};
      break;
    }
  }
  if (stop.stop_requested() || output.size() >= 160 || output.contains('\n')) co_await stream.Value()->StopAsync();
  if (stop.stop_requested()) co_return std::string{};
  if (output.starts_with(text)) output.erase(0, text.size());
  if (text.ends_with(' ') && output.starts_with(' ')) output.erase(0, 1);
  co_return Continuation(output);
}
} // namespace ariamist
