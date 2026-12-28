#include "web_profile.h"
#include "agent/models.h"

#include <nlohmann/json.hpp>

#include <cstdlib>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
void Require(bool value, const std::string& reason);

Task<void> TestBrowserStorage(std::string mode) {
  const File file(std::getenv("ARIAMIST_TEST_PROFILE"));
  auto echo = ariamist::EchoModel();
  ariamist::ModelVersion model{echo.ref, echo.endpoint, ""};
  if (mode == "web-legacy") {
    auto bytes = co_await file.ReadBytesAsync();
    Require(bytes.Succeeded(), "Cannot read legacy browser fixture");
    const auto* first = reinterpret_cast<const std::uint8_t*>(bytes->data());
    auto state = nlohmann::json::from_cbor(first, first + bytes->size());
    state["settings"].erase("model/last");
    state["settings"]["default_model"] = "ariamist.echo";
    for (auto& entry : state.at("models")) {
      entry.erase("effort");
      entry.erase("context_window");
      entry.erase("max_output_tokens");
    }
    const auto raw = nlohmann::json::to_cbor(state);
    Bytes encoded;
    encoded.reserve(raw.size());
    for (auto byte : raw) encoded.push_back(static_cast<std::byte>(byte));
    Require(co_await file.WriteBytesAsync(encoded), "Cannot write legacy browser fixture");
    auto legacy = co_await ariamist::OpenWebProfileAsync(file, model);
    Require(legacy.Succeeded(), "Legacy browser reopen failed");
    Require(!legacy.Value()->settings.contains("default_model") && legacy.Value()->settings.at("model/last") == "ariamist.echo",
            "Legacy browser selection did not migrate");
    Require(legacy.Value()->models.size() == 1, "Legacy browser model count changed: " + std::to_string(legacy.Value()->models.size()));
    for (const auto& saved : legacy.Value()->models) Require(saved.reasoning_effort.empty(), "Legacy effort default missing");
    ariamist::ModelVersion added{{{"user-after-legacy"}, 1}, {"openai", "after", "chat-completions"}, "memory-key"};
    added.reasoning_effort = "medium";
    Require((co_await legacy.Value()->publish(added)).Succeeded(), "Cannot publish after legacy decode");
    auto migrated = co_await ariamist::OpenWebProfileAsync(file, model);
    Require(migrated.Succeeded() && migrated.Value()->models.size() == 2 &&
            migrated.Value()->models.front().reasoning_effort.empty() &&
            migrated.Value()->models.back().reasoning_effort == "medium", "Migrated browser effort not persisted");
    co_return;
  }
  auto opened = co_await ariamist::OpenWebProfileAsync(file, model);
  if (mode == "web-corrupt") {
    Require(!opened.Succeeded() && opened.Error().code == kit::ErrorCode::PersistenceFailure,
            "Corrupt browser storage silently reset");
    co_return;
  }
  Require(opened.Succeeded(), "Failed to open browser store");
  auto profile = opened.Value();
  auto store = profile->store;
  const Bytes first{std::byte{0}, std::byte{0xff}};
  kit::StoreTransaction batch{{"a"}, 0, {{"messages", "z", {}, Bytes{}}, {"messages", "a", {}, first}}};
  if (mode == "web-write") {
    auto saved = co_await store->CommitAsync(batch);
    Require(saved.Succeeded() && saved.Value() == 1, "Browser commit failed");
    auto ok = co_await profile->remember({"chat"});
    auto language = co_await profile->set("language", "zh", false);
    ariamist::Profile::Choice choice{"chat", "user-test", {{"model/last", "user-test"}, {"model/project/one", "user-test"}}};
    auto preference = co_await profile->commit_models({}, {}, {}, choice);
    ariamist::ModelVersion test{{{"user-test"}, 1}, {"openai", "sample", "chat-completions"}, "memory-test"};
    test.reasoning_effort = "high";
    test.context_window = 65536;
    test.max_output_tokens = 4096;
    auto other = test;
    other.ref.id.value = "user-other";
    other.endpoint.model = "second";
    std::vector<ariamist::ModelVersion> provider{test, other};
    ariamist::Profile::Choice flags;
    flags.settings["disabled/user-other"] = "1";
    auto published = co_await profile->commit_models(provider, R"({"name":"Browser"})", {}, flags);
    Require(ok.Succeeded() && language.Succeeded() && preference.Succeeded() && published.Succeeded(),
            "Profile changes failed");
    co_return;
  }
  Require(profile->last == kit::SessionId{"chat"} && profile->settings.at("language") == "zh" &&
          profile->settings.at("disabled/user-other") == "1" &&
          profile->settings.at("provider/memory-test") == R"({"name":"Browser"})" &&
          profile->settings.at("model/last") == "user-test" && profile->settings.at("model/project/one") == "user-test" &&
          profile->models.size() == 3 && profile->preferences.at("chat") == "user-test" && profile->models.back().credential_ref == "memory-test" &&
          profile->models.back().context_window == 65536 && profile->models.back().max_output_tokens == 4096 &&
          profile->models.back().reasoning_effort == "high" && profile->models.front().reasoning_effort.empty(),
          "Profile preferences lost");
  auto receipt = co_await store->FindCommitAsync({"a"});
  Require(receipt.Succeeded() && receipt.Value() == 1, "Commit lost");
  auto replay = co_await store->CommitAsync(batch);
  Require(replay.Succeeded() && replay.Value() == 1, "Commit replay failed");
  batch.writes.back().data = Bytes{};
  Require(!(co_await store->CommitAsync(batch)).Succeeded(), "Reused commit with different content");
  std::vector<kit::StoreRead> ranges{{"messages", "a", 1}, {"messages", "", 0, "a"}};
  auto selected = co_await store->LoadAsync(ranges);
  Require(selected.Succeeded() && selected->records.size() == 2 && selected->records.front().key == "z" &&
          selected->records.back().data == first, "Browser store lost the requested order or binary content");
  kit::StoreTransaction edit{{"b"}, 1, {{"messages", "a", 1, {}}, {"messages", "z", 2, first}}};
  Require(!(co_await store->CommitAsync(edit)).Succeeded(), "Ignored stale record");
  auto after = co_await store->LoadAsync();
  Require(after.Succeeded() && after->revision == 1 && after->records.size() == 2, "Partial write on conflict");
  edit.writes.back().expected = 1;
  auto changed = co_await store->CommitAsync(edit);
  Require(changed.Succeeded() && changed.Value() == 2, "Cannot delete a browser record");
  std::set<std::string> removed_ids{"user-test", "user-other"};
  auto removed = co_await profile->publish_models({}, {}, removed_ids);
  Require(removed.Succeeded(), "Cannot remove model");
  auto final = co_await ariamist::OpenWebProfileAsync(file, model);
  Require(final.Succeeded() && final.Value()->preferences.at("chat") == "user-test" && final.Value()->models.size() == 1 &&
          !final.Value()->settings.contains("provider/memory-test") && !final.Value()->settings.contains("model/last") &&
          !final.Value()->settings.contains("model/project/one") && !final.Value()->settings.contains("disabled/user-other"),
          "Browser deletion lost the historical choice or retained provider data");
  auto current = co_await final.Value()->store->LoadAsync();
  Require(current.Succeeded() && current->records.size() == 1 && current->records.front().key == "z" &&
          current->records.front().data == first, "Incorrect final browser records");
}
} // namespace test
