#include "web_profile.h"
#include "agent/models.h"

#include <cstdlib>

namespace test {
using namespace huxerui;
namespace kit = huxerui::agentkit;
void Require(bool value, const std::string& reason);

Task<void> TestBrowserStorage(std::string mode) {
  const File file(std::getenv("ARIAMIST_TEST_PROFILE"));
  auto echo = ariamist::EchoModel();
  ariamist::ModelVersion model{echo.ref, echo.endpoint, ""};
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
    auto preference = co_await profile->set("chat", "user-test", true);
    ariamist::ModelVersion test{{{"user-test"}, 1}, {"openai", "sample", "chat-completions"}, "memory-test"};
    auto published = co_await profile->publish(test);
    Require(ok.Succeeded() && language.Succeeded() && preference.Succeeded() && published.Succeeded(),
            "Profile changes failed");
    co_return;
  }
  Require(profile->last == kit::SessionId{"chat"} && profile->settings.at("language") == "zh" &&
          profile->preferences.at("chat") == "user-test" && profile->models.back().credential_ref == "memory-test",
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
  auto removed = co_await profile->remove_model("user-test");
  Require(removed.Succeeded(), "Cannot remove model");
  auto final = co_await ariamist::OpenWebProfileAsync(file, model);
  Require(final.Succeeded() && final.Value()->preferences.empty() && final.Value()->models.size() == 1,
          "Deleted model remains in browser preferences");
  auto current = co_await final.Value()->store->LoadAsync();
  Require(current.Succeeded() && current->records.size() == 1 && current->records.front().key == "z" &&
          current->records.front().data == first, "Incorrect final browser records");
}
} // namespace test
