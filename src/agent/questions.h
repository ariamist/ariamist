#pragma once

#include <huxerui/agentkit/tool.h>

namespace ariamist {

struct AgentQuestion {
  std::string prompt;
  std::vector<std::string> options;
  std::string recommended;
  bool multiple = false;
};

struct AgentAnswer {
  std::vector<std::string> selected;
  std::string custom;
  bool skipped = false;
};

huxerui::agentkit::ToolDefinition AskUserTool();
std::vector<AgentQuestion> ReadQuestions(const huxerui::agentkit::FormRequest& form);
huxerui::agentkit::JsonValue QuestionAnswers(const std::vector<AgentAnswer>& answers);

} // namespace ariamist
