#include "config/providers.h"

#include <huxerui/agentkit/providers.h>

#if ARIAMIST_HAS_VAULT
#include <huxerui/app.h>
#include <huxerui/securestorage.h>
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;

Credentials SystemCredentials() {
#if ARIAMIST_HAS_VAULT
  namespace ss = huxerui::securestorage;
  auto vault = huxerui::UseService<ss::SecureStorage>()->WithScope("models");
  return {
      .read = [vault](std::string key) -> kit::Async<std::string> {
        auto secret = co_await vault.ReadAsync(std::move(key));
        if (!secret.Succeeded() || !secret.Value())
          co_return kit::AgentResult<std::string>::Failure(
              {kit::ErrorCode::PermissionDenied, "Unlock the system keyring or enter the API key again in Settings."});
        co_return kit::AgentResult<std::string>::Success(std::string(secret.Value()->AsUtf8View()));
      },
      .save = [vault](std::string key, std::string value) -> huxerui::Task<bool> {
        auto stored = co_await vault.WriteAsync(std::move(key), ss::SecretBytes::FromUtf8(value));
        co_return stored.Succeeded();
      },
      .erase = [vault](std::string key) -> huxerui::Task<bool> {
        auto removed = co_await vault.DeleteAsync(std::move(key));
        co_return removed.Succeeded();
      },
  };
#else
  return {};
#endif
}

kit::AgentResult<kit::ModelRegistration> BuildProvider(const ModelVersion& model, TokenSource token) {
  using Result = kit::AgentResult<kit::ModelRegistration>;
  const auto& endpoint = model.endpoint;
  const auto url = endpoint.base_url.value_or("");
  if (url.find_first_of("@?#") != std::string::npos || url.empty() || endpoint.model.empty())
    return Result::Failure({kit::ErrorCode::InvalidArgument, "Enter a model and a base URL without credentials or parameters."});
  if (model.image_input && endpoint.protocol != "chat-completions" && endpoint.protocol != "generate-content" &&
      endpoint.protocol != "interactions")
    return Result::Failure({kit::ErrorCode::Unsupported, "This adapter does not support image input."});
  if (!model.reasoning_effort.empty() && model.reasoning_effort != "none" &&
      model.reasoning_effort != "low" && model.reasoning_effort != "medium" && model.reasoning_effort != "high")
    return Result::Failure({kit::ErrorCode::InvalidArgument, "Unsupported reasoning effort."});
  if (endpoint.protocol == "messages")
    return kit::MakeMessagesModel({.ref = model.ref, .model = endpoint.model, .base_url = url,
        .api_key = std::move(token), .tool_calls = false, .multi_tool_calls = false,
        .reasoning_effort = model.reasoning_effort});
  if (endpoint.protocol == "responses")
    return kit::MakeResponsesModel({.ref = model.ref, .model = endpoint.model, .base_url = url,
        .bearer_token = std::move(token), .tool_calls = false, .multi_tool_calls = false,
        .reasoning_effort = model.reasoning_effort});
  if (endpoint.protocol == "generate-content")
    return kit::MakeGeminiGenerateContentModel({.ref = model.ref, .model = endpoint.model, .base_url = url,
        .api_key = std::move(token), .tool_calls = false, .multi_tool_calls = false, .image_input = model.image_input,
        .reasoning_effort = model.reasoning_effort});
  if (endpoint.protocol == "interactions")
    return kit::MakeGeminiInteractionsModel({.ref = model.ref, .model = endpoint.model, .base_url = url,
        .api_key = std::move(token), .tool_calls = false, .multi_tool_calls = false, .image_input = model.image_input,
        .reasoning_effort = model.reasoning_effort});
  if (endpoint.protocol != "chat-completions")
    return Result::Failure({kit::ErrorCode::Unsupported, "Unsupported model protocol."});
  using Dialect = kit::ChatCompletionsDialect;
  auto dialect = Dialect::Compatible;
  if (endpoint.provider == "openai") dialect = Dialect::OpenAI;
  else if (endpoint.provider == "deepseek") dialect = Dialect::DeepSeek;
  else if (endpoint.provider == "google") dialect = Dialect::GeminiCompatible;
  else if (endpoint.provider == "zhipu") dialect = Dialect::GlmCompatible;
  // Compatible endpoints may stream multiple indexed calls in one response.
  // AgentKit still schedules them serially and authorizes each call separately.
  return kit::MakeChatCompletionsModel({.ref = model.ref, .model = endpoint.model, .base_url = url, .dialect = dialect,
      .bearer_token = std::move(token), .tool_calls = true, .multi_tool_calls = true, .image_input = model.image_input,
      .reasoning_effort = model.reasoning_effort});
}

} // namespace ariamist
