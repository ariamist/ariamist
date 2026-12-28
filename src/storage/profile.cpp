#include "storage/diagnostics.h"
#include "storage/profile.h"
#include <algorithm>

#if ARIAMIST_HAS_SQLITE
#include <sqlite_session_store.h>
#elif ARIAMIST_WEB_STORAGE
#include "web_profile.h"
#endif

namespace ariamist {
namespace kit = huxerui::agentkit;
using OpenResult = kit::AgentResult<std::shared_ptr<Profile>>;

#if ARIAMIST_HAS_SQLITE
namespace {
namespace db = huxerui::sqlite;

db::Result<void> Migrate(db::Transaction& txn) {
  auto installed = agentkit_host::InstallSqliteSessionSchema(txn);
  if (!installed) return installed.Error();
  for (auto statement : {
      "CREATE TABLE ariamist_models (model_id TEXT NOT NULL, version INTEGER NOT NULL CHECK(version > 0),"
      " provider TEXT NOT NULL, protocol TEXT NOT NULL, name TEXT NOT NULL, base_url TEXT NOT NULL,"
      " credential_ref TEXT NOT NULL, PRIMARY KEY(model_id, version))",
      "CREATE TABLE ariamist_settings (key TEXT PRIMARY KEY NOT NULL, value TEXT NOT NULL)",
      "CREATE TABLE ariamist_preferences (session_id TEXT PRIMARY KEY NOT NULL, model_id TEXT NOT NULL)",
      "PRAGMA user_version = 1"}) {
    auto result = txn.Execute(statement);
    if (!result) return result.Error();
  }
  return {};
}

db::Result<ModelVersion> DecodeModel(const db::RowView& row) {
  auto id = row.Get<std::string>(0);
  auto version = row.Get<std::int64_t>(1);
  auto provider = row.Get<std::string>(2);
  auto protocol = row.Get<std::string>(3);
  auto name = row.Get<std::string>(4);
  auto url = row.Get<std::string>(5);
  auto credential = row.Get<std::string>(6);
  if (!id || !version || *version <= 0 || !provider || !protocol || !name || !url || !credential)
    return db::Error(db::ErrorCode::Decode, "Invalid model configuration");
  ModelVersion model{{{*id}, static_cast<kit::Revision>(*version)}, {*provider, *name, *protocol}, *credential};
  if (!url->empty()) model.endpoint.base_url = *url;
  auto images = row.Get<std::int64_t>(7);
  if (!images) return images.Error();
  model.image_input = *images != 0;
  auto effort = row.Get<std::string>(8);
  if (!effort) return effort.Error();
  model.reasoning_effort = *effort;
  auto window = row.Get<std::int64_t>(9);
  auto output = row.Get<std::int64_t>(10);
  if (!window || !output || *window < 0 || *window > UINT32_MAX || *output < 0 || *output > UINT32_MAX)
    return db::Error(db::ErrorCode::Decode, "Invalid model token limits");
  model.context_window = static_cast<std::uint32_t>(*window);
  model.max_output_tokens = static_cast<std::uint32_t>(*output);
  return model;
}

db::Result<std::vector<ModelVersion>> Register(db::Transaction& txn, const ModelVersion& current) {
  auto models = txn.Query<ModelVersion>(
      "SELECT m.model_id,m.version,m.provider,m.protocol,m.name,m.base_url,m.credential_ref,"
      " EXISTS(SELECT 1 FROM ariamist_image_models i WHERE i.model_id=m.model_id AND i.version=m.version),"
      " COALESCE((SELECT r.effort FROM ariamist_model_reasoning r WHERE r.model_id=m.model_id AND r.version=m.version), '')"
      ", COALESCE(l.context_window,0), COALESCE(l.max_output_tokens,0)"
      " FROM ariamist_models m LEFT JOIN ariamist_model_limits l ON l.model_id=m.model_id AND l.version=m.version"
      " ORDER BY m.model_id,m.version",
      DecodeModel);
  if (!models) return models.Error();
  const auto& endpoint = current.endpoint;
  const auto& id = current.ref.id.value;
  auto previous = std::find_if(models->rbegin(), models->rend(), [&](const auto& m) { return m.ref.id == current.ref.id; });
  if (previous == models->rend() || previous->endpoint.provider != endpoint.provider ||
      previous->endpoint.protocol != endpoint.protocol || previous->endpoint.model != endpoint.model ||
      previous->endpoint.base_url != endpoint.base_url || previous->credential_ref != current.credential_ref ||
      previous->reasoning_effort != current.reasoning_effort) {
    auto next = current;
    if (previous != models->rend()) next.ref.version = previous->ref.version + 1;
    auto added = txn.Execute(
        "INSERT INTO ariamist_models(model_id,version,provider,protocol,name,base_url,credential_ref) VALUES(?,?,?,?,?,?,?)",
        id, static_cast<std::int64_t>(next.ref.version), endpoint.provider, endpoint.protocol,
        endpoint.model, endpoint.base_url.value_or(""), current.credential_ref);
    if (!added) return added.Error();
    auto effort = txn.Execute("INSERT INTO ariamist_model_reasoning(model_id,version,effort) VALUES(?,?,?)",
                              id, static_cast<std::int64_t>(next.ref.version), next.reasoning_effort);
    if (!effort) return effort.Error();
    models->push_back(std::move(next));
  }
  // Keep the previous user choice once, without seeding new profiles with Echo.
  auto migrated = txn.Execute("UPDATE OR IGNORE ariamist_settings SET key='model/last' WHERE key='default_model'");
  if (!migrated) return migrated.Error();
  auto obsolete = txn.Execute("DELETE FROM ariamist_settings WHERE key='default_model'");
  if (!obsolete) return obsolete.Error();
  return models;
}

using Pair = std::pair<std::string, std::string>;

db::Result<Pair> DecodePair(const db::RowView& row) {
  auto key = row.Get<std::string>(0);
  auto value = row.Get<std::string>(1);
  if (!key) return key.Error();
  if (!value) return value.Error();
  return Pair{*key, *value};
}

kit::Async<void> Set(db::Database database, std::string key, std::string value, bool session) {
  const char* sql = session
      ? "INSERT INTO ariamist_preferences VALUES(?,?) ON CONFLICT(session_id) DO UPDATE SET model_id=excluded.model_id"
      : "INSERT INTO ariamist_settings VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value";
  auto saved = co_await database.ExecuteAsync(sql, key, value);
  if (!saved) co_return agentkit_host::storage::StoreError<void>(saved.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<void> Insert(db::Database database, std::string key, std::string value) {
  auto saved = co_await database.ExecuteAsync("INSERT INTO ariamist_settings VALUES(?,?)", key, value);
  if (!saved) co_return agentkit_host::storage::StoreError<void>(saved.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<void> SaveReceipt(db::Database database, FileReceipt record) {
  auto saved = co_await database.ExecuteAsync(
      "INSERT INTO ariamist_file_receipts(call,session,workspace,path,before,after,removed,inserted,offset,operation,output) "
      "VALUES(?,?,?,?,?,?,?,?,?,?,?)", record.call, record.session, record.workspace, record.path,
      record.before, record.after, record.removed, record.inserted, record.offset, record.operation, record.output);
  if (!saved) co_return agentkit_host::storage::StoreError<void>(saved.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<void> EraseReceipts(db::Database database, kit::SessionId session) {
  auto removed = co_await database.TransactionAsync([&session](db::Transaction& txn) -> db::Result<void> {
    auto selection = txn.Execute("DELETE FROM ariamist_preferences WHERE session_id=?", session.value);
    if (!selection) return selection.Error();
    auto levels = txn.Execute("DELETE FROM ariamist_settings WHERE instr(key,?)=1", "model/session/" + session.value + "/");
    if (!levels) return levels.Error();
    auto receipts = txn.Execute("DELETE FROM ariamist_file_receipts WHERE session=?", session.value);
    if (!receipts) return receipts.Error();
    auto images = txn.Execute("DELETE FROM ariamist_images WHERE session=?", session.value);
    if (!images) return images.Error();
    return {};
  });
  if (!removed) co_return agentkit_host::storage::StoreError<void>(removed.Error());
  co_return kit::AgentResult<void>::Success();
}

db::Result<FileReceipt> DecodeReceipt(const db::RowView& row) {
  FileReceipt edit{};
  int index = 0;
  for (auto* field : {&edit.call, &edit.session, &edit.workspace, &edit.path, &edit.before, &edit.after,
                      &edit.removed, &edit.inserted}) {
    auto value = row.Get<std::string>(index++);
    if (!value) return value.Error();
    *field = std::move(*value);
  }
  auto offset = row.Get<std::int64_t>(index);
  if (!offset) return offset.Error();
  edit.offset = *offset;
  auto operation = row.Get<std::string>(index + 1);
  auto output = row.Get<std::string>(index + 2);
  if (!operation || !output) return db::Error(db::ErrorCode::Decode, "Invalid receipt");
  edit.operation = *operation;
  edit.output = *output;
  return edit;
}

kit::Async<std::optional<FileReceipt>> FindReceipt(db::Database database, std::string id) {
  auto rows = co_await database.QueryAsync<FileReceipt>(
      "SELECT call,session,workspace,path,before,after,removed,inserted,offset,operation,output FROM ariamist_file_receipts WHERE call=?",
      DecodeReceipt, id);
  if (!rows) co_return agentkit_host::storage::StoreError<std::optional<FileReceipt>>(rows.Error());
  std::optional<FileReceipt> result;
  if (!rows->empty()) result = std::move(rows->front());
  co_return kit::AgentResult<std::optional<FileReceipt>>::Success(std::move(result));
}

kit::Async<void> SaveImage(db::Database database, std::shared_ptr<const Attachment> item) {
  const auto bytes = item->image.EncodedBytes();
  auto saved = co_await database.ExecuteAsync(
      "INSERT INTO ariamist_images(id,session,name,payload) VALUES(?,?,?,?) ON CONFLICT(id) DO NOTHING",
      item->id.value, item->session.value, item->name, huxerui::Bytes(bytes.begin(), bytes.end()));
  if (!saved) co_return agentkit_host::storage::StoreError<void>(saved.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<Attachment> LoadImage(db::Database database, std::string id) {
  auto rows = co_await database.QueryAsync<Attachment>(
      "SELECT id,session,name,payload FROM ariamist_images WHERE id=? AND length(payload) BETWEEN 1 AND 2097152",
      [](const db::RowView& row) -> db::Result<Attachment> {
        auto key = row.Get<std::string>(0);
        auto session = row.Get<std::string>(1);
        auto name = row.Get<std::string>(2);
        auto data = row.Get<huxerui::Bytes>(3);
        if (!key || !session || !name || !data) return db::Error(db::ErrorCode::Decode, "Invalid image record.");
        try {
          return Attachment{{*key}, {*session}, *name, huxerui::ImageAsset::FromEncoded(std::move(*data))};
        } catch (const std::invalid_argument&) {
          return db::Error(db::ErrorCode::Decode, "Invalid image content.");
        }
      }, id);
  if (!rows) co_return agentkit_host::storage::StoreError<Attachment>(rows.Error());
  if (rows->size() != 1)
    co_return kit::AgentResult<Attachment>::Failure({kit::ErrorCode::NotFound, "Image unavailable."});
  co_return kit::AgentResult<Attachment>::Success(std::move(rows->front()));
}

kit::Async<void> Publish(db::Database database, std::vector<ModelVersion> batch, std::string options,
                         std::set<std::string> removed, Profile::Choice choice) {
  auto saved = co_await database.TransactionAsync([&](db::Transaction& txn) -> db::Result<void> {
    for (const auto& id : removed) {
      auto limits = txn.Execute("DELETE FROM ariamist_model_limits WHERE model_id=?", id);
      if (!limits) return limits.Error();
      auto flags = txn.Execute("DELETE FROM ariamist_image_models WHERE model_id=?", id);
      if (!flags) return flags.Error();
      auto effort = txn.Execute("DELETE FROM ariamist_model_reasoning WHERE model_id=?", id);
      if (!effort) return effort.Error();
      auto providers = txn.Execute(
          "DELETE FROM ariamist_settings WHERE key IN (SELECT 'provider/' || credential_ref FROM ariamist_models WHERE model_id=?)"
          " AND key NOT IN (SELECT 'provider/' || credential_ref FROM ariamist_models WHERE model_id<>?)", id, id);
      if (!providers) return providers.Error();
      auto rows = txn.Execute("DELETE FROM ariamist_models WHERE model_id=?", id);
      if (!rows) return rows.Error();
      // Keep historical session IDs so a removed provider requires explicit reselection.
      auto choices = txn.Execute(
          "DELETE FROM ariamist_settings WHERE key=? OR instr(key,?)=1 OR "
          "(key LIKE 'model/%' AND (value=? OR instr(key,?)>0))",
          "disabled/" + id, "model/variant/" + id + "/", id, "/effort/" + id + "/");
      if (!choices) return choices.Error();
    }
    for (const auto& model : batch) {
      auto revision = static_cast<std::int64_t>(model.ref.version);
      auto inserted = txn.Execute(
          "INSERT INTO ariamist_models(model_id,version,provider,protocol,name,base_url,credential_ref) VALUES(?,?,?,?,?,?,?)",
          model.ref.id.value, revision, model.endpoint.provider, model.endpoint.protocol, model.endpoint.model,
          model.endpoint.base_url.value_or(""), model.credential_ref);
      if (!inserted) return inserted.Error();
      if (model.context_window || model.max_output_tokens) {
        auto limits = txn.Execute("INSERT INTO ariamist_model_limits VALUES(?,?,?,?)", model.ref.id.value, revision,
            static_cast<std::int64_t>(model.context_window), static_cast<std::int64_t>(model.max_output_tokens));
        if (!limits) return limits.Error();
      }
      if (model.image_input) {
        auto flag = txn.Execute("INSERT INTO ariamist_image_models(model_id,version) VALUES(?,?)", model.ref.id.value, revision);
        if (!flag) return flag.Error();
      }
      auto effort = txn.Execute("INSERT INTO ariamist_model_reasoning(model_id,version,effort) VALUES(?,?,?)",
                                model.ref.id.value, revision, model.reasoning_effort);
      if (!effort) return effort.Error();
    }
    if (!choice.session.empty()) {
      auto selected = txn.Execute("INSERT OR REPLACE INTO ariamist_preferences VALUES(?,?)", choice.session, choice.model);
      if (!selected) return selected.Error();
    }
    for (const auto& [key, value] : choice.settings) {
      auto entry = txn.Execute("INSERT OR REPLACE INTO ariamist_settings VALUES(?,?)", key, value);
      if (!entry) return entry.Error();
    }
    if (!options.empty() && !batch.empty()) {
      auto stored = txn.Execute("INSERT INTO ariamist_settings VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value",
                                "provider/" + batch.front().credential_ref, options);
      if (!stored) return stored.Error();
    }
    return {};
  });
  if (!saved) co_return agentkit_host::storage::StoreError<void>(saved.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<void> Close(db::Database database) {
  auto closed = co_await database.CloseAsync();
  if (!closed) co_return agentkit_host::storage::StoreError<void>(closed.Error());
  co_return kit::AgentResult<void>::Success();
}

kit::Async<std::shared_ptr<Profile>> Initialize(const db::Database& database, const huxerui::File& file,
                                               const ModelVersion& current) {
  auto version = co_await database.QueryAsync<std::int64_t>("PRAGMA user_version",
      [](const db::RowView& row) { return row.Get<std::int64_t>(0); });
  if (!version) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(version.Error());
  if (version->size() != 1 || version->front() > 1 || version->front() < 0)
    co_return OpenResult::Failure({kit::ErrorCode::PersistenceFailure, "Unsupported Ariamist database version."});
  if (version->front() == 0) {
    auto tables = co_await database.QueryAsync<std::string>("SELECT name FROM sqlite_master WHERE type='table' LIMIT 1",
        [](const db::RowView& row) { return row.Get<std::string>(0); });
    if (!tables) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(tables.Error());
    if (!tables->empty()) {
      // VACUUM INTO includes committed WAL frames without copying a live database file.
      auto backup = co_await database.ExecuteAsync("VACUUM INTO ?", file.Path() + ".v0-" + kit::NewCommandId().value + ".bak");
      if (!backup) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(backup.Error());
    }
    auto installed = co_await database.TransactionAsync(Migrate);
    if (!installed) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(installed.Error());
  }
  // Additive host receipt storage. Older profiles and session records remain readable.
  auto edits = co_await database.ExecuteAsync(
      "CREATE TABLE IF NOT EXISTS ariamist_file_receipts(call TEXT PRIMARY KEY NOT NULL, session TEXT NOT NULL,"
      "workspace TEXT NOT NULL, path TEXT NOT NULL, before TEXT NOT NULL, after TEXT NOT NULL,"
      "removed TEXT NOT NULL, inserted TEXT NOT NULL, offset INTEGER NOT NULL CHECK(offset>=0),"
      "operation TEXT NOT NULL, output TEXT NOT NULL)");
  if (!edits) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(edits.Error());
  auto images = co_await database.ExecuteAsync(
      "CREATE TABLE IF NOT EXISTS ariamist_images(id TEXT PRIMARY KEY NOT NULL, session TEXT NOT NULL,"
      "name TEXT NOT NULL, payload BLOB NOT NULL CHECK(length(payload) BETWEEN 1 AND 2097152))");
  if (!images) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(images.Error());
  auto features = co_await database.ExecuteAsync(
      "CREATE TABLE IF NOT EXISTS ariamist_image_models(model_id TEXT NOT NULL, version INTEGER NOT NULL,"
      "PRIMARY KEY(model_id, version))");
  if (!features) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(features.Error());
  auto limits_table = co_await database.ExecuteAsync(
      "CREATE TABLE IF NOT EXISTS ariamist_model_limits(model_id TEXT NOT NULL, version INTEGER NOT NULL,"
      "context_window INTEGER NOT NULL, max_output_tokens INTEGER NOT NULL, PRIMARY KEY(model_id, version))");
  if (!limits_table) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(limits_table.Error());
  auto effort_table = co_await database.ExecuteAsync(
      "CREATE TABLE IF NOT EXISTS ariamist_model_reasoning(model_id TEXT NOT NULL, version INTEGER NOT NULL,"
      "effort TEXT NOT NULL, PRIMARY KEY(model_id, version))");
  if (!effort_table) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(effort_table.Error());
  auto models = co_await database.TransactionAsync([&current](db::Transaction& txn) { return Register(txn, current); });
  if (!models) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(models.Error());
  auto settings = co_await database.QueryAsync<Pair>("SELECT key,value FROM ariamist_settings", DecodePair);
  if (!settings) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(settings.Error());
  auto prefs = co_await database.QueryAsync<Pair>("SELECT session_id,model_id FROM ariamist_preferences", DecodePair);
  if (!prefs) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(prefs.Error());
  auto profile = std::make_shared<Profile>();
  profile->erase_receipts = [database](kit::SessionId id) { return EraseReceipts(database, std::move(id)); };
  profile->images.save = [database](std::shared_ptr<const Attachment> item) { return SaveImage(database, std::move(item)); };
  profile->images.load = [database](std::string id) { return LoadImage(database, std::move(id)); };
  profile->files.save = [database](FileReceipt edit) { return SaveReceipt(database, std::move(edit)); };
  profile->files.find = [database](std::string id) { return FindReceipt(database, std::move(id)); };
  profile->store = agentkit_host::MakeSqliteSessionStore(database);
#if ARIAMIST_DESKTOP
  if (diagnostics::Enabled()) {
    struct Metadata { std::int64_t schema, revision; std::string commit; };
    auto meta = co_await database.QueryAsync<Metadata>(
        "SELECT m.schema_version,m.revision,coalesce(c.commit_id,'') FROM agentkit_store_meta m "
        "LEFT JOIN agentkit_store_commits c ON c.revision=m.revision WHERE m.singleton=1",
        [](const db::RowView& row) -> db::Result<Metadata> {
          auto schema = row.Get<std::int64_t>(0);
          auto revision = row.Get<std::int64_t>(1);
          auto commit = row.Get<std::string>(2);
          if (!schema || !revision || !commit) return db::Error(db::ErrorCode::Decode, "Invalid store metadata");
          return Metadata{*schema, *revision, *commit};
        });
    if (meta && !meta->empty()) {
      const auto& row = meta->front();
      diagnostics::Database(row.schema, row.revision, row.commit);
    }
    profile->store = diagnostics::Observe(std::move(profile->store));
  }
#endif
  profile->settings.insert(settings->begin(), settings->end());
  profile->preferences.insert(prefs->begin(), prefs->end());
  if (auto last = profile->settings.find("last_session"); last != profile->settings.end())
    profile->last = kit::SessionId{last->second};
  profile->models = std::move(*models);
  profile->remember = [database](kit::SessionId id) { return Set(database, "last_session", id.value, false); };
  profile->set = [database](std::string key, std::string value, bool session) {
    return Set(database, std::move(key), std::move(value), session);
  };
  profile->insert = [database](std::string key, std::string value) {
    return Insert(database, std::move(key), std::move(value));
  };
  profile->commit_models = [database](std::vector<ModelVersion> batch, std::string options,
                         std::set<std::string> removed, Profile::Choice choice) {
    return Publish(database, std::move(batch), std::move(options), std::move(removed), std::move(choice));
  };
  profile->close = [database] { return Close(database); };
  co_return OpenResult::Success(std::move(profile));
}

} // namespace
#endif

kit::Async<std::shared_ptr<Profile>> OpenProfileAsync(huxerui::File file, ModelVersion current) {
#if ARIAMIST_HAS_SQLITE
  auto db = co_await huxerui::sqlite::Database::OpenAsync(file, {.create_parent_directories = true});
  if (!db) co_return agentkit_host::storage::StoreError<std::shared_ptr<Profile>>(db.Error());
  auto result = co_await Initialize(*db, file, current);
  if (!result.Succeeded()) co_await db->CloseAsync();
  co_return result;
#elif ARIAMIST_WEB_STORAGE
  co_return co_await OpenWebProfileAsync(std::move(file), std::move(current));
#else
  co_return OpenResult::Failure({kit::ErrorCode::Unsupported, "Local storage unavailable."});
#endif
}

} // namespace ariamist
