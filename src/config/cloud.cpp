#include "config/cloud.h"
#include "config/discovery.h"

#include <huxerui/agentkit/types.h>
#include <huxerui/http.h>
#include <nlohmann/json.hpp>

namespace ariamist {
namespace {
using namespace huxerui;
using Json = nlohmann::json;

Task<Json> ExchangeJson(std::string url, std::string token = {}, Json payload = nullptr) {
  if (CheckedOrigin(url).empty() || token.find_first_of("\r\n") != token.npos) co_return Json{};
  HttpRequest request{.url = url, .timeout = std::chrono::seconds(20), .max_response_bytes = 1024 * 1024,
                      .redirect_policy = HttpRedirectPolicy::Manual};
  request.headers.push_back({"Accept", "application/json"});
  if (!payload.is_null()) {
    request.method = HttpMethod::Post;
    request.headers.push_back({"Content-Type", "application/json"});
    request.headers.push_back({"A2A-Version", "1.0"});
    if (!token.empty()) request.headers.push_back({"Authorization", "Bearer " + token});
    request.body = HttpBody(payload.dump());
  }
  HttpClient client;
  auto sent = co_await client.SendAsync(std::move(request));
  if (!sent.Succeeded() || sent.Value().StatusCode() != 200) co_return Json{};
  auto body = co_await sent.Value().ReadStringAsync();
  if (!body.Succeeded()) co_return Json{};
  co_return Json::parse(body.Value(), nullptr, false);
}

std::string Field(const Json& doc, const char* key) {
  auto it = doc.find(key);
  return it != doc.end() && it->is_string() ? it->get<std::string>() : "";
}

void AppendParts(std::string& text, const Json& container) {
  if (!container.contains("parts") || !container["parts"].is_array()) return;
  for (const auto& part : container["parts"]) {
    auto value = Field(part, "text");
    if (value.empty()) continue;
    if (!text.empty()) text += '\n';
    text += value;
  }
}
} // namespace

Task<CloudAgent> DiscoverAgent(std::string address) {
  const auto origin = CheckedOrigin(address);
  if (origin.empty()) co_return CloudAgent{};
  if (address == origin || address == origin + "/") address = origin + "/.well-known/agent-card.json";
  const auto doc = co_await ExchangeJson(address);
  const auto name = Field(doc, "name");
  if (name.empty() || !doc.contains("supportedInterfaces") || !doc["supportedInterfaces"].is_array())
    co_return CloudAgent{};
  for (const auto& interface_spec : doc["supportedInterfaces"]) {
    auto endpoint = Field(interface_spec, "url");
    if (Field(interface_spec, "protocolBinding") == "JSONRPC" &&
        Field(interface_spec, "protocolVersion") == "1.0" && CheckedOrigin(endpoint) == origin)
      co_return CloudAgent{name, endpoint};
  }
  co_return CloudAgent{};
}

Task<CloudResult> RequestAgent(CloudAgent agent, std::string token, CloudAction action,
                               std::string input, std::string context_id, std::string task_id) {
  const CloudResult error{CloudStatus::Error};
  if (input.empty()) co_return error;
  const auto id = agentkit::NewCommandId().value;
  const bool send = action == CloudAction::Send;
  Json rpc{{"jsonrpc", "2.0"}, {"id", id},
           {"method", send ? "SendMessage" : action == CloudAction::Poll ? "GetTask" : "CancelTask"}};
  if (send) {
    rpc["params"]["message"] = {{"role", "ROLE_USER"}, {"messageId", id}, {"parts", {{{"text", input}}}}};
    if (!context_id.empty()) rpc["params"]["message"]["contextId"] = context_id;
    if (!task_id.empty()) rpc["params"]["message"]["taskId"] = task_id;
    rpc["params"]["configuration"] = {{"returnImmediately", true}};
  } else {
    rpc["params"] = {{"id", input}};
  }
  const auto doc = co_await ExchangeJson(agent.endpoint, std::move(token), std::move(rpc));
  if (Field(doc, "jsonrpc") != "2.0" || Field(doc, "id") != id || doc.contains("error") || !doc.contains("result"))
    co_return error;
  const auto& result = doc["result"];
  CloudResult response;
  const bool direct = send && result.contains("message");
  if (send && !direct && !result.contains("task")) co_return error;
  const auto& payload = !send ? result : result[direct ? "message" : "task"];
  response.context_id = Field(payload, "contextId");
  if (response.context_id.empty()) response.context_id = context_id;
  else if (!context_id.empty() && response.context_id != context_id) co_return error;
  if (direct) {
    AppendParts(response.text, payload);
    if (response.text.empty()) co_return error;
    response.status = CloudStatus::Completed;
    co_return response;
  }
  const auto& task = payload;
  response.id = Field(task, "id");
  if (response.id.empty() || (!send && response.id != input) || !task.contains("status")) co_return error;
  if (!task_id.empty() && response.id != task_id) co_return error;
  const auto& status = task["status"];
  const auto state = Field(status, "state");
  if (state == "TASK_STATE_COMPLETED") response.status = CloudStatus::Completed;
  else if (state == "TASK_STATE_WORKING" || state == "TASK_STATE_SUBMITTED") response.status = CloudStatus::Working;
  else if (state == "TASK_STATE_FAILED" || state == "TASK_STATE_REJECTED") response.status = CloudStatus::Failed;
  else if (state == "TASK_STATE_CANCELED") response.status = CloudStatus::Canceled;
  else if (state == "TASK_STATE_INPUT_REQUIRED") response.status = CloudStatus::Waiting;
  else if (state == "TASK_STATE_AUTH_REQUIRED") response.status = CloudStatus::AuthRequired;
  else co_return error;
  if (status.contains("message")) AppendParts(response.text, status["message"]);
  if (task.contains("artifacts") && task["artifacts"].is_array())
    for (const auto& artifact : task["artifacts"]) AppendParts(response.text, artifact);
  co_return response;
}
} // namespace ariamist
