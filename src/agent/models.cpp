#include "config/context.h"
#include "agent/models.h"

#include <huxerui/agentkit/providers.h>

#include <cstdlib>

namespace ariamist {
namespace kit = huxerui::agentkit;

namespace {

std::string ReadEnv(const char* name) {
  const char* value = std::getenv(name);
  return value ? std::string(value) : std::string{};
}

} // namespace

kit::AgentResult<kit::ModelRegistration> EnvironmentModel() {
  const std::string api_key = ReadEnv("ARIAMIST_API_KEY");
  const std::string model_name = ReadEnv("ARIAMIST_MODEL");
  if (api_key.empty() || model_name.empty()) {
    return kit::AgentResult<kit::ModelRegistration>::Success(EchoModel());
  }
  std::string base_url = ReadEnv("ARIAMIST_BASE_URL");
  if (base_url.empty()) {
    base_url = "https://api.openai.com/v1";
  }
  if (base_url.find_first_of("@?#") != std::string::npos) {
    return kit::AgentResult<kit::ModelRegistration>::Failure(
        {kit::ErrorCode::InvalidArgument, "Use a base URL without credentials, a query or a fragment."});
  }
  return RestoreEnvironmentModel({{"ariamist.environment"}, 1},
                                 {"openai", model_name, "chat-completions", base_url});
}

kit::AgentResult<kit::ModelRegistration> RestoreEnvironmentModel(kit::ModelProviderRef ref,
                                                                 const kit::ModelEndpoint& endpoint) {
  auto url = ReadEnv("ARIAMIST_BASE_URL");
  if (url.empty()) url = "https://api.openai.com/v1";
  const bool matches = endpoint.base_url == url && endpoint.model == ReadEnv("ARIAMIST_MODEL");
  const std::string api_key = matches ? ReadEnv("ARIAMIST_API_KEY") : "";
  auto result = kit::MakeChatCompletionsModel({
      .ref = std::move(ref),
      .model = endpoint.model,
      .base_url = endpoint.base_url.value_or(""),
      .dialect = kit::ChatCompletionsDialect::OpenAI,
      .bearer_token = [api_key]() -> kit::Async<std::string> {
        if (api_key.empty()) co_return kit::AgentResult<std::string>::Failure(
            {kit::ErrorCode::PermissionDenied, "Restore credentials for the original model and endpoint."});
        co_return kit::AgentResult<std::string>::Success(api_key);
      },
      .tool_calls = false,
      .multi_tool_calls = false,
  });
  if (result.Succeeded()) SetCompactionBudget(result.Value().context_limits);
  return result;
}

} // namespace ariamist
