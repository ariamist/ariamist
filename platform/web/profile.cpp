#include "web_profile.h"

#include <session_store_validation.h>
#include <third_party/picosha2.h>
#include <nlohmann/json.hpp>

namespace ariamist {
namespace kit = huxerui::agentkit;
namespace {
using Json = nlohmann::json;
using Revision = kit::Revision;
using Status = kit::AgentResult<void>;
const kit::AgentError storage_error{kit::ErrorCode::PersistenceFailure, "Browser storage unavailable or full."};
const kit::AgentError conflict{kit::ErrorCode::Conflict, "Browser storage version changed."};

Json Binary(std::span<const std::byte> bytes) {
  auto first = reinterpret_cast<const std::uint8_t*>(bytes.data());
  return Json::binary(bytes.empty() ? std::vector<std::uint8_t>{} : std::vector<std::uint8_t>(first, first + bytes.size()));
}

huxerui::Bytes Bytes(const std::vector<std::uint8_t>& data) {
  auto bytes = std::as_bytes(std::span(data));
  return {bytes.begin(), bytes.end()};
}

Json Encode(const ModelVersion& model) {
  return Json{{"id", model.ref.id.value}, {"version", model.ref.version}, {"provider", model.endpoint.provider},
      {"model", model.endpoint.model}, {"protocol", model.endpoint.protocol},
      {"url", model.endpoint.base_url.value_or("")}, {"credential", model.credential_ref}, {"images", model.image_input},
      {"effort", model.reasoning_effort}, {"context_window", model.context_window},
      {"max_output_tokens", model.max_output_tokens}};
}

ModelVersion Decode(const Json& entry) {
  ModelVersion model{{{entry.at("id").get<std::string>()}, entry.at("version").get<Revision>()},
      {entry.at("provider"), entry.at("model"), entry.at("protocol")}, entry.at("credential"), entry.at("images")};
  model.reasoning_effort = entry.value("effort", std::string{});
  model.context_window = entry.value("context_window", 0U);
  model.max_output_tokens = entry.value("max_output_tokens", 0U);
  if (entry.at("url") != "") model.endpoint.base_url = entry.at("url").get<std::string>();
  if (model.ref.id.value.empty() || !model.ref.version ||
      (!model.credential_ref.empty() && !model.credential_ref.starts_with("memory-")))
    throw std::invalid_argument("Invalid browser model");
  return model;
}

std::string Digest(const kit::StoreTransaction& transaction) {
  Json input = Json::array({transaction.expected_store_revision});
  for (const auto& op : transaction.writes)
    input.push_back(Json::array({op.collection, op.key, op.expected.value_or(0), op.data ? Binary(*op.data) : Json{}}));
  auto bytes = Json::to_cbor(input);
  return picosha2::hash256_hex_string(bytes.begin(), bytes.end());
}

// HuxerUI restores the IndexedDB mount before startup and awaits syncfs for
// each mutation. The shell holds the origin lock throughout this page's life.
class BrowserStore final : public kit::SessionStore {
public:
  explicit BrowserStore(huxerui::File file) : file_(std::move(file)) {}

  kit::Async<void> Open(const ModelVersion& model) {
    auto bytes = co_await file_.ReadBytesAsync();
    if (bytes.Succeeded()) {
      if (bytes->empty()) co_return Status::Failure(storage_error);
      const auto* first = reinterpret_cast<const std::uint8_t*>(bytes->data());
      state_ = Json::from_cbor(first, first + bytes->size());
      if (state_.at("format") != 1 || !state_.at("revision").is_number_unsigned() ||
          !state_.at("models").is_array()) co_return Status::Failure(storage_error);
      for (auto name : {"data", "commits", "settings", "preferences", "images"})
        if (!state_.at(name).is_object()) co_return Status::Failure(storage_error);
      for (const auto& group : state_.at("data"))
        for (const auto& entry : group) {
          if (!entry.at(0).is_number_unsigned() || !entry.at(1).is_binary()) co_return Status::Failure(storage_error);
        }
      for (const auto& entry : state_.at("commits"))
        if (!entry.at(0).is_number_unsigned() || !entry.at(1).is_string()) co_return Status::Failure(storage_error);
      auto& settings = state_["settings"];
      if (settings.contains("default_model")) {
        if (!settings.contains("model/last")) settings["model/last"] = settings.at("default_model");
        settings.erase("default_model");
        co_return co_await Save(state_);
      }
      co_return Status::Success();
    }
    if (bytes.Error().code != huxerui::IoErrorCode::NotFound) co_return Status::Failure(storage_error);
    Json initial{{"format", 1}, {"revision", Revision{0}}, {"data", Json::object()}, {"commits", Json::object()},
        {"models", Json::array({Encode(model)})}, {"settings", Json::object()},
        {"preferences", Json::object()}, {"images", Json::object()}};
    co_return co_await Save(std::move(initial));
  }

  const Json& State() const { return state_; }

  kit::Async<void> Update(std::function<bool(Json&)> mutate) {
    while (writing_) co_await huxerui::Delay(std::chrono::milliseconds(1));
    if (failed_) co_return Status::Failure(storage_error);
    Json draft = state_;
    if (!mutate(draft)) co_return Status::Failure(conflict);
    co_return co_await Save(std::move(draft));
  }

  kit::Async<kit::StoreImage> LoadAsync(std::vector<kit::StoreRead> reads) override {
    using Result = kit::AgentResult<kit::StoreImage>;
    kit::StoreImage image{state_.at("revision").get<Revision>()};
    const auto& data = state_.at("data");
    if (reads.empty()) {
      for (const auto& [name, group] : data.items()) reads.push_back({name});
    }
    for (const auto& read : reads) {
      if (!data.contains(read.collection)) continue;
      std::uint32_t count = 0;
      for (const auto& [key, value] : data.at(read.collection).items()) {
        if (read.key ? *read.key != key : key <= read.after) continue;
        image.records.push_back({read.collection, key, value.at(0).get<Revision>(), Bytes(value.at(1).get_binary())});
        if (read.key || (read.limit && ++count == read.limit)) break;
      }
    }
    co_return Result::Success(std::move(image));
  }

  kit::Async<Revision> CommitAsync(kit::StoreTransaction transaction) override {
    using Result = kit::AgentResult<Revision>;
    auto valid = agentkit_host::storage::NormalizeCommit(transaction);
    if (!valid.Succeeded()) co_return Result::Failure(valid.Error());
    const auto digest = Digest(transaction);
    while (writing_) co_await huxerui::Delay(std::chrono::milliseconds(1));
    if (failed_) co_return Result::Failure(storage_error);
    const auto& id = transaction.commit.value;
    const auto& commits = state_.at("commits");
    if (commits.contains(id)) {
      const auto& prior = commits.at(id);
      if (prior.at(1) != digest) co_return Result::Failure(conflict);
      co_return Result::Success(prior.at(0).get<Revision>());
    }
    auto current = state_.at("revision").get<Revision>();
    if (current != transaction.expected_store_revision) co_return Result::Failure(conflict);
    if (current >= agentkit_host::storage::max_revision) co_return Result::Failure(storage_error);
    Json next = state_;
    for (const auto& write : transaction.writes) {
      auto& group = next["data"][write.collection];
      if (group.is_null()) group = Json::object();
      const auto expected = group.contains(write.key) ?
          std::optional{group.at(write.key).at(0).get<Revision>()} : std::nullopt;
      if (expected != write.expected) co_return Result::Failure(conflict);
      if (write.data) group[write.key] = Json::array({current + 1, Binary(*write.data)});
      else group.erase(write.key);
    }
    next["revision"] = current + 1;
    next["commits"][id] = Json::array({current + 1, digest});
    auto saved = co_await Save(std::move(next));
    if (!saved.Succeeded()) co_return Result::Failure(saved.Error());
    co_return Result::Success(current + 1);
  }

  kit::Async<std::optional<Revision>> FindCommitAsync(kit::CommitId id) override {
    using Result = kit::AgentResult<std::optional<Revision>>;
    while (writing_) co_await huxerui::Delay(std::chrono::milliseconds(1));
    if (failed_) co_return Result::Failure(storage_error);
    const auto& commits = state_.at("commits");
    if (!commits.contains(id.value)) co_return Result::Success({});
    co_return Result::Success(commits.at(id.value).at(0).get<Revision>());
  }

private:
  kit::Async<void> Save(Json draft) {
    // The staged copy preserves the last complete profile on a write/quota
    // failure. After an uncertain rename, require a reload before any write.
    writing_ = true;
    failed_ = true;
    struct Release {
      bool& busy;
      ~Release() { busy = false; }
    } guard{writing_};
    huxerui::File pending(file_.Path() + ".pending");
    if (!(co_await pending.WriteBytesAsync(Bytes(Json::to_cbor(draft)))) ||
        !(co_await pending.MoveToAsync(file_, true))) co_return Status::Failure(storage_error);
    state_ = std::move(draft);
    failed_ = false;
    co_return Status::Success();
  }
  huxerui::File file_;
  Json state_;
  bool writing_ = false;
  bool failed_ = false;
};
} // namespace

kit::Async<std::shared_ptr<Profile>> OpenWebProfileAsync(huxerui::File file, ModelVersion current) {
  using Result = kit::AgentResult<std::shared_ptr<Profile>>;
  auto db = std::make_shared<BrowserStore>(std::move(file));
  auto profile = std::make_shared<Profile>();
  try {
    auto opened = co_await db->Open(current);
    if (!opened.Succeeded()) co_return Result::Failure(opened.Error());
    const auto& state = db->State();
    for (const auto& row : state.at("models")) profile->models.push_back(Decode(row));
    state.at("settings").get_to(profile->settings);
    state.at("preferences").get_to(profile->preferences);
    if (auto last = profile->settings.find("last_session"); last != profile->settings.end())
      profile->last = kit::SessionId{last->second};
  } catch (const std::exception&) {
    co_return Result::Failure(storage_error);
  }
  profile->store = db;
  profile->set = [db](std::string key, std::string value, bool session) {
    return db->Update([=](Json& state) {
      state[session ? "preferences" : "settings"][key] = value;
      return true;
    });
  };
  profile->insert = [db](std::string key, std::string value) {
    return db->Update([=](Json& state) {
      if (state.at("settings").contains(key)) return false;
      state["settings"][key] = value;
      return true;
    });
  };
  profile->remember = [set = profile->set](kit::SessionId session) {
    return set("last_session", std::move(session.value), false);
  };
  profile->commit_models = [db](std::vector<ModelVersion> batch, std::string options,
                                 std::set<std::string> removed, Profile::Choice choice) {
    return db->Update([batch = std::move(batch), options = std::move(options), removed = std::move(removed),
                       choice = std::move(choice)](Json& state) {
      if (!choice.session.empty()) {
        state["preferences"][choice.session] = choice.model;
      }
      for (const auto& [key, value] : choice.settings) state["settings"][key] = value;
      for (const auto& id : removed) {
        auto& models = state["models"].get_ref<Json::array_t&>();
        for (const auto& row : models) {
          if (row.at("id") == id && std::ranges::none_of(models, [&](const Json& other) {
                return other.at("id") != id && other.at("credential") == row.at("credential");
              })) state["settings"].erase("provider/" + row.at("credential").get<std::string>());
        }
        std::erase_if(models, [&](const Json& row) { return row.at("id") == id; });
        state["settings"].erase("disabled/" + id);
        std::erase_if(state["settings"].get_ref<Json::object_t&>(), [&](const auto& row) {
          return row.first.starts_with("model/") && (row.second == id ||
              row.first.starts_with("model/variant/" + id + "/") || row.first.contains("/effort/" + id + "/"));
        });
      }
      for (const auto& model : batch) {
        if (!model.credential_ref.empty() && !model.credential_ref.starts_with("memory-")) return false;
        for (const auto& row : state.at("models"))
          if (row.at("id") == model.ref.id.value && row.at("version") == model.ref.version) return false;
        state["models"].push_back(Encode(model));
      }
      if (!options.empty() && !batch.empty()) state["settings"]["provider/" + batch.front().credential_ref] = options;
      return true;
    });
  };
  profile->images.save = [db](std::shared_ptr<const Attachment> image) {
    return db->Update([image = std::move(image)](Json& state) {
      auto& images = state["images"];
      if (image->ephemeral || images.contains(image->id.value)) return false;
      images[image->id.value] = Json::array({image->session.value, image->name, Binary(image->image.EncodedBytes())});
      return true;
    });
  };
  profile->images.load = [db](std::string id) -> kit::Async<Attachment> {
    using Loaded = kit::AgentResult<Attachment>;
    try {
      const auto& row = db->State().at("images").at(id);
      const auto& encoded = row.at(2).get_binary();
      if (encoded.size() > Attachments::MaxBytes) co_return Loaded::Failure(storage_error);
      auto image = huxerui::ImageAsset::FromEncoded(Bytes(encoded));
      co_return Loaded::Success({{id}, {row.at(0).get<std::string>()}, row.at(1), std::move(image)});
    } catch (const std::exception&) {
      co_return Loaded::Failure(storage_error);
    }
  };
  profile->erase_receipts = [db](kit::SessionId session) {
    return db->Update([session = std::move(session)](Json& state) {
      state["preferences"].erase(session.value);
      std::erase_if(state["settings"].get_ref<Json::object_t&>(), [&](const auto& row) {
        return row.first.starts_with("model/session/" + session.value + "/");
      });
      auto& images = state["images"].get_ref<Json::object_t&>();
      std::erase_if(images, [&](const auto& row) { return row.second.at(0) == session.value; });
      return true;
    });
  };
  profile->close = []() -> kit::Async<void> { co_return Status::Success(); };
  co_return Result::Success(std::move(profile));
}
} // namespace ariamist
