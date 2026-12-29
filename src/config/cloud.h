#pragma once

#include <huxerui/task.h>
#include <string>

namespace ariamist {
struct CloudAgent {
  std::string name;
  std::string endpoint;
  bool operator==(const CloudAgent&) const = default;
};

enum class CloudAction { Send, Poll, Cancel };
enum class CloudStatus { Idle, Working, Completed, Failed, Canceled, Waiting, AuthRequired, Error };
struct CloudResult {
  CloudStatus status = CloudStatus::Idle;
  std::string id;
  std::string text;
  std::string context_id;
  bool operator==(const CloudResult&) const = default;
};

huxerui::Task<CloudAgent> DiscoverAgent(std::string address);
huxerui::Task<CloudResult> RequestAgent(CloudAgent agent, std::string token, CloudAction action,
                                       std::string input, std::string context_id = {}, std::string task_id = {});
} // namespace ariamist
