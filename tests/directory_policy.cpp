#include "workspace/access.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;

static void RequirePolicy(bool ok, const char* reason) {
  if (!ok) throw std::runtime_error(reason);
}

Task<void> TestPolicy(std::string path) {
  bool available = true;
  auto access = std::make_shared<ariamist::WorkspaceAccess>(ariamist::DesktopDirectories(), [&] { return available; });
  const auto shells = co_await access->AvailableShells();
  for (const auto& shell : shells) {
    RequirePolicy(!shell.id.empty() && !shell.label.empty() && shell.label.find_first_of("/\\") == std::string::npos,
                  "Shell menu label includes an executable path");
  }
  auto directory = co_await access->Inspect(path);
  RequirePolicy(directory.has_value(), "Missing test directory");
  const auto id = access->Identify(*directory);
  const kit::AgentRef agent{access->Assistant(), 1};
  const kit::SessionId session{"test"};
  const kit::RunId run{"first"};
  const kit::ModelProviderRef model{{"test"}, 1};
  const kit::ToolRef read{{"read_file"}, 1};
  RequirePolicy(access->ToolName(read) == "read" &&
                access->ToolName({{"search_files"}, 1}) == "search" &&
                access->ToolName({{"create_file"}, 1}) == "create" &&
                access->ToolName({{"edit_file"}, 1}) == "edit" &&
                access->ToolName({{"read_file"}, 1, kit::ToolCatalogId{"external"}}) == "read_file",
                "Unexpected activity label for local or catalog tool");
  access->Bind(id, *directory);
  access->SetModel(model, true);
  access->SetProcessCapability([] { return true; });
  ariamist::FileJournal journal{
    [](ariamist::FileReceipt) -> kit::Async<void> { throw std::runtime_error("unexpected journal write"); },
    [](std::string) -> kit::Async<std::optional<ariamist::FileReceipt>> {
      throw std::runtime_error("unexpected journal read");
    }
  };
  access->SetJournal(journal);
  auto create_only = ariamist::DesktopDirectories();
  create_only.replace = {};
  ariamist::WorkspaceAccess writer(std::move(create_only), [] { return true; });
  writer.SetJournal(journal);
  const auto tools = writer.Tools();
  RequirePolicy(std::ranges::find(tools, kit::ToolId{"create_file"}) != tools.end() &&
                std::ranges::find(tools, kit::ToolId{"edit_file"}) == tools.end(), "creation requires replacement support");
  auto policy = access->Policy();
  using enum kit::Capability;
  using enum kit::AccessDecision;
  kit::PolicyRequest request{
      .actor = {.kind = kit::ActionParty::Kind::Agent, .session = session, .run = run, .agent = agent},
      .capability = DiscoverTool, .agent = agent, .workspace = id, .tool = read,
      .recipient_model = model.id, .run_configuration = kit::RunStartBinding{model}};
  auto expect = [&](kit::Capability capability, kit::AccessDecision decision) -> Task<void> {
    request.capability = capability;
    auto result = co_await policy(request);
    RequirePolicy(result.Succeeded() && result.Value().decision == decision, "Wrong workspace policy decision");
  };
  request.tool = kit::ToolRef{{"edit_file"}, 1};
  co_await expect(DiscoverTool, Deny);
  request.tool = read;
  co_await expect(DiscoverTool, Deny);
  co_await expect(ReadContext, Deny);
  request.sources.emplace_back();
  co_await expect(SendToModel, Deny);
  RequirePolicy(co_await access->Allow(session, id, model), "Cannot enable test access");
  co_await expect(DiscoverTool, Allow);
  co_await expect(ReadContext, Allow);
  co_await expect(SendToModel, Allow);
  request.recipient_model = kit::ModelId{"other"};
  co_await expect(SendToModel, Deny);
  request.recipient_model = model.id;
  request.run_configuration->model.version++;
  co_await expect(DiscoverTool, Deny);
  request.run_configuration->model = model;
  request.actor.session = kit::SessionId{"other"};
  co_await expect(DiscoverTool, Deny);
  request.actor.session = session;
  request.sources.clear();
  request.actor.call = kit::ToolCallId{"call"};
  request.invocation = kit::ToolInvocation{.actor = request.actor, .phase = kit::ToolAccessPhase::Prepare,
      .session = session, .run = run, .call = *request.actor.call, .workspace = id, .tool = read,
      .effect = kit::ToolEffect::Read};
  co_await expect(PrepareTool, Allow);
  request.invocation->phase = kit::ToolAccessPhase::Execute;
  co_await expect(ExecuteTool, Allow);
  request.invocation->effect = kit::ToolEffect::WriteResource;
  co_await expect(ExecuteTool, Deny);
  request.invocation->actor.session = kit::SessionId{"other"};
  request.invocation->effect = kit::ToolEffect::Read;
  co_await expect(ExecuteTool, Deny);
  request.invocation->actor.session = session;
  for (const auto& name : {"edit_file", "revert_edit", "create_file", "run_command", "shell"}) {
    request.tool = kit::ToolRef{{name}, 1};
    request.invocation->tool = *request.tool;
    request.invocation->effect = std::string_view(name) == "run_command" || std::string_view(name) == "shell" ?
        kit::ToolEffect::ExternalSubmit : kit::ToolEffect::WriteResource;
    request.invocation->phase = kit::ToolAccessPhase::Prepare;
    co_await expect(PrepareTool, Allow);
    request.invocation->phase = kit::ToolAccessPhase::Execute;
    co_await expect(ExecuteTool, RequireConfirmation);
  }
  available = false;
  co_await expect(ExecuteTool, Deny);
  available = true;
  access->Revoke(session);
  co_await expect(ExecuteTool, Deny);
  co_await expect(SendToModel, Deny);
  RequirePolicy(co_await access->Allow(session, id, model), "Cannot reauthorize");
  co_await expect(ExecuteTool, Deny);
  co_await expect(SendToModel, Deny);
  request.actor.run = kit::RunId{"fresh"};
  request.invocation->actor = request.actor;
  request.invocation->run = *request.actor.run;
  request.invocation->phase = kit::ToolAccessPhase::Prepare;
  co_await expect(PrepareTool, Allow);
  request.invocation->phase = kit::ToolAccessPhase::Execute;
  co_await expect(ExecuteTool, RequireConfirmation);
}

Task<void> DesktopPolicy() {
  namespace fs = std::filesystem;
  auto path = fs::canonical(fs::temp_directory_path()) / ("ariamist-" + kit::NewCommandId().value);
  RequirePolicy(fs::create_directory(path), "Cannot create test directory");
  struct Cleanup {
    fs::path path;
    ~Cleanup() { std::error_code error; fs::remove_all(path, error); }
  } cleanup{path};
  auto bytes = path.generic_u8string();
  co_await TestPolicy(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  RequirePolicy(fs::is_empty(path), "Policy checks modified the workspace");
  auto access = std::make_shared<ariamist::WorkspaceAccess>(ariamist::DesktopDirectories(), [] { return true; });
  auto directory = co_await access->Inspect(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  RequirePolicy(directory.has_value(), "Missing rule root");
  auto id = access->Identify(*directory);
  access->Bind(id, *directory);
  const kit::SessionId session{"scope"};
  kit::ModelProviderRef model{{"model"}, 1};
  access->SetModel(model, true);
  ariamist::ProjectTree tree;
  auto project = tree.Add({}, "Project", false);
  tree.Attach(project, id.value, "app");
  tree.Assign(session.value, project, id.value);
  access->Sync(tree);
  fs::create_directories(path / "src" / "ui");
  fs::create_directories(path / "tests");
  std::ofstream(path / "AGENTS.md") << "root";
  std::ofstream(path / "src/ui/AGENTS.md") << "ui";
  std::ofstream(path / "tests/AGENTS.md") << "sibling";
  auto preview = [&]() -> Task<std::string> {
    co_await access->Preview(session, model, "@app/src/ui/view.cpp");
    co_return access->PreviewText(session, model);
  };
  RequirePolicy((co_await preview()).find("AGENTS.md") == std::string::npos, "Unauthorized rule source");
  const std::string payload("a\0b", 3);
  std::ofstream(path / "diagram.png", std::ios::binary).write(payload.data(), payload.size());
  RequirePolicy(!(co_await access->ReadPreview(session, id, model, "diagram.png")), "Preview before grant");
  RequirePolicy(co_await access->Allow(session, id, model), "Cannot grant rule access");
  RequirePolicy((co_await access->ReadPreview(session, id, model, "diagram.png")) == payload, "Preview lost bytes");
  const kit::SessionId other{"other-preview-session"};
  RequirePolicy(!(co_await access->ReadPreview(other, id, model, "diagram.png")), "Preview crossed sessions");
  auto info = co_await preview();
  RequirePolicy(info.contains("app/src/AGENTS.md · missing") && info.contains("app/src/ui/AGENTS.md · 2 B") &&
                !info.contains("tests") && !info.contains("sibling"), "Incorrect rule walk");
  std::ofstream(path / "src/AGENTS.md") << "src";
  info = co_await preview();
  RequirePolicy(info.contains("app/src/AGENTS.md · 3 B"), "Did not refresh a missing rule");
  fs::remove(path / "src/AGENTS.md");
  RequirePolicy((co_await preview()).contains("app/src/AGENTS.md · missing"), "Did not drop deleted rule");
  access->Revoke(session);
  RequirePolicy(access->PreviewText(session, model).empty(), "Preview survived revocation");
  RequirePolicy(!(co_await access->ReadPreview(session, id, model, "diagram.png")), "Preview after revocation");
}
} // namespace test
