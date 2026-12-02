#include "storage/repository.hpp"
#include "database/migrations.hpp"
#include "database/schema.hpp"
#include "database/sqlite.hpp"
#include "support/crypto.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace her_memeries::storage {
namespace {
using database::Connection;
using database::Statement;
using database::Value;

Statement query(Connection &db, const std::string &sql, std::initializer_list<Value> args = {}) {
    return db.prepare_values(sql, {args.begin(), args.size()});
}
void run(Connection &db, const std::string &sql, std::initializer_list<Value> args = {}) {
    db.execute_values(sql, {args.begin(), args.size()});
}
std::int64_t clock_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
void keys(const Json &j, std::initializer_list<std::string_view> allowed) {
    if (!j.is_object())
        throw RequestError(400, "object_required");
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end()) {
            throw RequestError(400, "unknown_field:" + it.key());
        }
    }
}
std::string text(const Json &j, const char *key) {
    if (!j.contains(key) || !j[key].is_string())
        throw RequestError(400, "text_required:" + std::string(key));
    const auto v = j[key].get<std::string>();
    if (v.empty() || v.find('\0') != std::string::npos)
        throw RequestError(400, "text_invalid:" + std::string(key));
    return v;
}
Value optional_text(const Json &j, const char *key) {
    if (!j.contains(key) || j[key].is_null())
        return nullptr;
    return text(j, key);
}
std::int64_t integer(const Json &j, const char *key, std::int64_t fallback) {
    if (!j.contains(key))
        return fallback;
    if (!j[key].is_number_integer())
        throw RequestError(400, "integer_required:" + std::string(key));
    if (j[key].is_number_unsigned() &&
        j[key].get<std::uint64_t>() >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw RequestError(400, "integer_out_of_range:" + std::string(key));
    }
    return j[key].get<std::int64_t>();
}
const Json &items(const Json &j, const char *key) {
    if (!j.contains(key) || !j[key].is_array())
        throw RequestError(400, "array_required:" + std::string(key));
    return j[key];
}
std::string one_text(Statement statement) {
    if (!statement.step())
        throw RequestError(404, "record_not_found");
    auto result = statement.column_text(0);
    if (!result || statement.step())
        throw database::DatabaseError("unique_result_required");
    return *result;
}
std::int64_t one_int(Statement statement) {
    if (!statement.step())
        throw RequestError(404, "record_not_found");
    const auto result = statement.column_integer(0);
    if (statement.step())
        throw database::DatabaseError("unique_result_required");
    return result;
}
std::string new_id(Connection &db) {
    return one_text(query(db, "SELECT lower(hex(randomblob(16)))"));
}
using support::sha256;
std::vector<std::byte> bytes(const std::string &value) {
    std::vector<std::byte> result(value.size());
    std::memcpy(result.data(), value.data(), value.size());
    return result;
}
void check(Connection &db) {
    if (one_int(query(db, "PRAGMA application_id")) != 1213026905 ||
        one_int(query(db, "PRAGMA user_version")) != 8) {
        throw RequestError(503, "memory_schema_not_initialized");
    }
    auto probe = query(db, "SELECT subject_id FROM subject LIMIT 1");
    (void)probe.step();
}
void commit_checked(Connection &db, const std::string &owner = "") {
    if (!owner.empty())
        run(db, "UPDATE change_set SET is_sealed=1 WHERE owner_id=?1 AND is_sealed=0", {owner});
    auto violation = query(db, "SELECT rule,detail FROM integrity_violation LIMIT 1");
    if (violation.step())
        throw RequestError(422, "memory_integrity_violation:" + *violation.column_text(0));
    db.commit();
}
std::int64_t current_seq(Connection &db, const std::string &owner) {
    return one_int(
        query(db, "SELECT current_change_seq FROM subject WHERE subject_id=?1", {owner}));
}
std::int64_t snapshot_seq(Connection &db, const std::string &owner, std::int64_t requested) {
    const auto current = current_seq(db, owner);
    if (requested < 0 || requested > current)
        throw RequestError(400, "snapshot_invalid");
    return requested == 0 ? current : requested;
}
std::int64_t change(Connection &db, const std::string &owner, const std::string &operation,
                    const std::string &digest, const std::string &reason) {
    const auto next = current_seq(db, owner) + 1;
    run(db,
        "INSERT INTO "
        "change_set(owner_id,change_seq,operation_key,request_sha256,recorded_at,reason_text) "
        "VALUES(?1,?2,?3,?4,?5,?6)",
        {owner, next, operation, digest, clock_us(), reason});
    return next;
}
std::int64_t replay_seq(Connection &db, const std::string &owner, const std::string &operation,
                        const std::string &digest, const std::string &reason) {
    auto q = query(db,
                   "SELECT change_seq,request_sha256,reason_text FROM change_set WHERE owner_id=?1 "
                   "AND operation_key=?2",
                   {owner, operation});
    if (!q.step())
        return 0;
    if (q.column_text(1) != digest || q.column_text(2) != reason)
        throw RequestError(409, "operation_key_conflict");
    return q.column_integer(0);
}
void version(Connection &db, const std::string &owner, const std::string &cid,
             const std::string &memory, const std::string &binding, const std::string &kind,
             std::int64_t seq) {
    run(db, "INSERT INTO memory_component VALUES(?1,?2,?3,?4,?5,?6)",
        {owner, cid, memory, binding, kind, seq});
    run(db, "INSERT INTO component_revision VALUES(?1,?2,1,?3,NULL)", {owner, cid, seq});
}
std::string lookup_rule(Connection &db, const std::string &key, std::int64_t version,
                        const std::string &kind) {
    auto q = query(
        db, "SELECT rule_id FROM semantic_rule WHERE rule_key=?1 AND version=?2 AND rule_kind=?3",
        {key, version, kind});
    if (!q.step())
        throw RequestError(422, "semantic_rule_not_registered");
    return *q.column_text(0);
}
struct Target {
    std::string kind;
    Value entity = nullptr, component = nullptr, revision = nullptr, literal = nullptr,
          decimal = nullptr, boolean = nullptr;
};
Target target(const Json &j, const std::map<std::string, std::string> &entities,
              const std::map<std::string, std::string> &components) {
    Target t;
    if (j.is_null()) {
        t.kind = "undetermined";
        return t;
    }
    if (j.is_string()) {
        t.kind = "text";
        t.literal = j.get<std::string>();
        return t;
    }
    if (j.is_boolean()) {
        t.kind = "boolean";
        t.boolean = std::int64_t(j.get<bool>());
        return t;
    }
    if (j.is_number_integer()) {
        t.kind = "decimal";
        t.decimal = j.dump();
        return t;
    }
    keys(j, {"entity", "component", "decimal"});
    if (j.size() != 1)
        throw RequestError(400, "target_payload_invalid");
    if (j.contains("entity")) {
        const auto it = entities.find(text(j, "entity"));
        if (it == entities.end())
            throw RequestError(422, "entity_reference_unknown");
        t.kind = "entity";
        t.entity = it->second;
    } else if (j.contains("component")) {
        const auto it = components.find(text(j, "component"));
        if (it == components.end())
            throw RequestError(422, "component_reference_unknown");
        t.kind = "content_snapshot";
        t.component = it->second;
        t.revision = std::int64_t(1);
    } else {
        t.kind = "decimal";
        t.decimal = text(j, "decimal");
    }
    return t;
}
void put_target(Connection &db, const std::string &owner, const std::string &cid,
                const std::string &slot, const Value &symbol, const Target &t) {
    run(db,
        "INSERT INTO "
        "component_target(owner_id,component_id,component_revision,target_id,slot_kind,slot_symbol,"
        "target_kind,entity_id,target_component_id,target_component_revision,value_text,value_"
        "decimal,value_boolean) VALUES(?1,?2,1,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)",
        {owner, cid, new_id(db), slot, symbol, t.kind, t.entity, t.component, t.revision, t.literal,
         t.decimal, t.boolean});
}
void evidence(Connection &db, const std::string &owner, const std::string &cid, const Json &j,
              const std::string &original, const std::string &material,
              const std::string &acquisition, std::int64_t seq) {
    keys(j, {"quote", "byte_start"});
    const auto quote = text(j, "quote");
    auto start = original.find(quote);
    if (j.contains("byte_start")) {
        const auto requested = integer(j, "byte_start", 0);
        if (requested < 0)
            throw RequestError(400, "evidence_bounds_invalid");
        start = static_cast<std::size_t>(requested);
    } else if (start != std::string::npos && original.find(quote, start + 1) != std::string::npos) {
        throw RequestError(422, "evidence_location_ambiguous");
    }
    if (start == std::string::npos || start > original.size() ||
        original.compare(start, quote.size(), quote) != 0) {
        throw RequestError(422, "evidence_not_in_source");
    }
    const auto fragment = new_id(db);
    run(db,
        "INSERT INTO "
        "material_fragment(owner_id,fragment_id,material_id,selector_kind,byte_start,byte_end,"
        "created_seq) VALUES(?1,?2,?3,'utf8_bytes',?4,?5,?6)",
        {owner, fragment, material, std::int64_t(start), std::int64_t(start + quote.size()), seq});
    run(db,
        "INSERT INTO "
        "component_evidence(owner_id,evidence_id,component_id,component_revision,evidence_kind,"
        "acquisition_id,fragment_id,created_seq) VALUES(?1,?2,?3,1,'acquisition',?4,?5,?6)",
        {owner, new_id(db), cid, acquisition, fragment, seq});
}
Json target_json(Statement &q) {
    Json result = {{"slot", *q.column_text(0)}, {"kind", *q.column_text(2)}};
    if (auto value = q.column_text(1))
        result["role"] = *value;
    for (auto [column, key] : std::initializer_list<std::pair<int, const char *>>{
             {3, "entity_id"}, {4, "component_id"}, {6, "text"}, {7, "decimal"}}) {
        if (auto value = q.column_text(column))
            result[key] = *value;
    }
    if (q.column_text(5))
        result["component_revision"] = q.column_integer(5);
    if (q.column_text(8))
        result["boolean"] = q.column_integer(8) != 0;
    return result;
}
Json store_rule(Connection &db, const Json &request) {
    keys(request, {"key", "version", "kind", "definition", "value_form", "slots"});
    const auto key = text(request, "key"), kind = text(request, "kind"),
               definition = text(request, "definition");
    if (kind != "action" && kind != "relation" && kind != "attribute")
        throw RequestError(400, "rule_kind_not_supported");
    if (key == "same_identity" || key == "distinct_identity")
        throw RequestError(409, "builtin_rule_reserved");
    const auto ver = integer(request, "version", 1);
    if (ver < 1)
        throw RequestError(400, "rule_version_invalid");
    const auto &slots = items(request, "slots");
    Value value_form = nullptr;
    if (kind == "attribute")
        value_form = text(request, "value_form");
    else if (request.contains("value_form"))
        throw RequestError(400, "value_form_not_applicable");
    if (kind == "attribute" && !slots.empty())
        throw RequestError(400, "attribute_slots_not_allowed");
    const auto id = new_id(db);
    run(db,
        "INSERT INTO semantic_rule(rule_id,rule_key,version,rule_kind,definition,value_form) "
        "VALUES(?1,?2,?3,?4,?5,?6)",
        {id, key, ver, kind, definition, value_form});
    for (const auto &slot : slots) {
        keys(slot, {"name", "kind", "target_type", "entity_kind", "min", "max"});
        const auto sk = text(slot, "kind"), tt = text(slot, "target_type");
        const auto min = integer(slot, "min", 0);
        Value max = nullptr;
        if (slot.contains("max") && !slot["max"].is_null())
            max = integer(slot, "max", 0);
        run(db,
            "INSERT INTO "
            "semantic_rule_slot(rule_id,slot_symbol,slot_kind,target_type,entity_kind,reference_"
            "mode,min_count,max_count) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)",
            {id, text(slot, "name"), sk, tt, optional_text(slot, "entity_kind"),
             tt == "content_snapshot" ? Value(std::string("snapshot")) : Value(nullptr), min, max});
    }
    run(db, "UPDATE semantic_rule SET is_sealed=1 WHERE rule_id=?1", {id});
    return {{"rule_id", id}, {"key", key}, {"version", ver}};
}
} // namespace

Repository::Repository(std::string database_path) : path_(std::move(database_path)) {}
/**
 * 按明确版本读取已发布的调用方提取契约；文本和输出约束只从 Prompt 读取，不执行模型。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
Json Repository::get_extraction_prompt(std::int64_t version) const {
    if (version < 1)
        throw RequestError(400, "prompt_version_invalid");
    Connection db{path_};
    check(db);
    auto row = query(db,
                     "SELECT SourceKey,Version,SystemPrompt,UserPrompt,OutputSchemaJson,"
                     "MaxOutputTokens,EnableThinking,ReasoningBudget FROM Prompt "
                     "WHERE SourceKey='memory.extract' AND Version=?1",
                     {version});
    if (!row.step())
        throw RequestError(404, "prompt_not_published");
    Json schema;
    try {
        schema = Json::parse(*row.column_text(4));
    } catch (const Json::exception &) {
        throw database::DatabaseError("prompt_output_schema_invalid");
    }
    if (!schema.is_object())
        throw database::DatabaseError("prompt_output_schema_invalid");
    return {{"source_key", *row.column_text(0)},
            {"version", row.column_integer(1)},
            {"system_prompt", *row.column_text(2)},
            {"user_prompt", *row.column_text(3)},
            {"output_schema", std::move(schema)},
            {"max_output_tokens", row.column_integer(5)},
            {"enable_thinking", row.column_integer(6) != 0},
            {"reasoning_budget", row.column_text(7) ? Json(row.column_integer(7)) : Json(nullptr)}};
}
void Repository::check_schema(bool integrity) const {
    Connection db{path_};
    check(db);
    if (integrity) {
        auto foreign = query(db, "PRAGMA foreign_key_check");
        auto violations = query(db, "SELECT * FROM integrity_violation");
        if (foreign.step() || violations.step() ||
            one_text(query(db, "PRAGMA integrity_check")) != "ok")
            throw RequestError(503, "memory_integrity_violation");
    }
}
void Repository::initialize_schema() const {
    Connection db{path_};
    db.begin();
    if (one_int(query(db, "SELECT count(*) FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'")) !=
            0 ||
        one_int(query(db, "PRAGMA user_version")) != 0 ||
        one_int(query(db, "PRAGMA application_id")) != 0) {
        throw RequestError(409, "schema_initialization_requires_empty_database");
    }
    std::string schema;
    for (const auto part : database::initial_schema_parts)
        schema.append(part);
    db.execute_schema(schema);
    db.execute_schema(std::string(database::migration_2));
    db.execute_schema(std::string(database::migration_3));
    db.execute_schema(std::string(database::migration_4));
    db.execute_schema(std::string(database::migration_5));
    db.execute_schema(std::string(database::migration_6));
    db.execute_schema(std::string(database::migration_7));
    db.execute_schema(std::string(database::migration_8));
    commit_checked(db);
}
void Repository::migrate_schema() const {
    Connection db{path_};
    db.begin();
    if (one_int(query(db, "PRAGMA application_id")) != 1213026905)
        throw RequestError(409, "database_application_mismatch");
    const auto version = one_int(query(db, "PRAGMA user_version"));
    if (version == 8) {
        db.rollback();
        return;
    }
    if (version < 1 || version > 7)
        throw RequestError(409, "schema_version_unsupported");
    if (version == 1)
        db.execute_schema(std::string(database::migration_2));
    if (version <= 2)
        db.execute_schema(std::string(database::migration_3));
    if (version <= 3)
        db.execute_schema(std::string(database::migration_4));
    if (version <= 4)
        db.execute_schema(std::string(database::migration_5));
    if (version <= 5)
        db.execute_schema(std::string(database::migration_6));
    if (version <= 6)
        db.execute_schema(std::string(database::migration_7));
    db.execute_schema(std::string(database::migration_8));
    commit_checked(db);
}
Json Repository::create_store(const Json &request) const {
    keys(request, {"external_key", "display_name"});
    const auto external = text(request, "external_key");
    Connection db{path_};
    check(db);
    db.begin();
    auto existing = query(
        db,
        "SELECT subject_id,self_entity_id,current_change_seq FROM subject WHERE external_key=?1",
        {external});
    if (existing.step()) {
        const auto id = *existing.column_text(0);
        db.rollback();
        auto result = get_store(id);
        result["created"] = false;
        return result;
    }
    const auto owner = new_id(db), self = new_id(db);
    run(db,
        "INSERT INTO "
        "subject(subject_id,external_key,self_entity_id,current_change_seq,display_name) "
        "VALUES(?1,?2,?3,0,?4)",
        {owner, external, self, optional_text(request, "display_name")});
    const auto seq = change(db, owner, "create_store", sha256(request.dump()), "create_store");
    run(db,
        "INSERT INTO entity(owner_id,entity_id,kind,resolution_state,created_seq) "
        "VALUES(?1,?2,'person','local',?3)",
        {owner, self, seq});
    commit_checked(db, owner);
    auto result = get_store(owner);
    result["created"] = true;
    return result;
}
Json Repository::get_store(const std::string &owner) const {
    Connection db{path_};
    check(db);
    auto q = query(db,
                   "SELECT external_key,self_entity_id,current_change_seq,display_name FROM "
                   "subject WHERE subject_id=?1",
                   {owner});
    if (!q.step())
        throw RequestError(404, "store_not_found");
    return {{"owner_id", owner},
            {"external_key", *q.column_text(0)},
            {"self_entity_id", *q.column_text(1)},
            {"change_seq", q.column_integer(2)},
            {"display_name", q.column_text(3) ? Json(*q.column_text(3)) : Json(nullptr)}};
}
Json Repository::register_rule(const Json &request) const {
    Connection db{path_};
    check(db);
    db.begin();
    auto result = store_rule(db, request);
    commit_checked(db);
    return result;
}
Json Repository::write_memory(const std::string &owner, const Json &request,
                              bool enqueue_index) const {
    keys(request, {"operation_key", "source", "entities", "bindings", "components", "rules"});
    const auto operation = text(request, "operation_key"), digest = sha256(request.dump());
    const auto &source = request.at("source");
    keys(source, {"text", "namespace", "key", "speaker_entity_id", "speaker_ref", "acquisition_id",
                  "authored_on"});
    if (source.contains("speaker_ref") && source.contains("speaker_entity_id"))
        throw RequestError(400, "source_identity_mixed");
    bool reuse_source = source.contains("acquisition_id");
    if (reuse_source && source.size() != 1)
        throw RequestError(400, "source_reference_mixed");
    std::string original, ns, source_key, material, acquisition;
    Value speaker_id = nullptr, authored_on = nullptr;
    if (!reuse_source) {
        original = text(source, "text");
        ns = text(source, "namespace");
        source_key = text(source, "key");
        speaker_id = optional_text(source, "speaker_entity_id");
        authored_on = optional_text(source, "authored_on");
    }
    Json entity_inputs = items(request, "entities");
    const auto &bindings = items(request, "bindings"), &components = items(request, "components");
    if (bindings.empty() || components.empty())
        throw RequestError(400, "memory_content_required");
    Connection db{path_};
    check(db);
    db.begin();
    const auto replay = replay_seq(db, owner, operation, digest, "write_memory");
    if (replay != 0) {
        const auto id =
            one_text(query(db, "SELECT memory_id FROM memory WHERE owner_id=?1 AND created_seq=?2",
                           {owner, replay}));
        Json result{{"memory_id", id}, {"change_seq", replay}, {"replayed", true}};
        if (enqueue_index) {
            auto task = query(db,
                              "SELECT job_id,status,source_actor_entity_id FROM processing_job "
                              "WHERE owner_id=?1 AND operation_key=?2",
                              {owner, "index/" + id});
            if (!task.step())
                throw RequestError(409, "memory_index_job_missing");
            result["index_job_id"] = *task.column_text(0);
            result["index_status"] = *task.column_text(1);
            result["source_actor_entity_id"] =
                task.column_text(2) ? Json(*task.column_text(2)) : Json(nullptr);
        }
        return result;
    }
    if (request.contains("rules")) {
        for (const auto &definition : items(request, "rules")) {
            auto existing = query(
                db,
                "SELECT rule_kind,is_sealed FROM semantic_rule WHERE rule_key=?1 AND version=?2",
                {text(definition, "key"), integer(definition, "version", 1)});
            if (existing.step()) {
                if (existing.column_text(0) != text(definition, "kind") ||
                    existing.column_integer(1) != 1)
                    throw RequestError(409, "rule_definition_conflict");
            } else
                store_rule(db, definition);
        }
    }
    if (reuse_source) {
        acquisition = text(source, "acquisition_id");
        auto q = query(db,
                       "SELECT "
                       "a.material_id,m.inline_bytes,a.source_actor_entity_id,a.source_namespace,a."
                       "external_key,a.authored_on FROM acquisition a JOIN material m ON "
                       "m.owner_id=a.owner_id AND m.material_id=a.material_id WHERE a.owner_id=?1 "
                       "AND a.acquisition_id=?2 AND m.storage_kind='inline'",
                       {owner, acquisition});
        if (!q.step())
            throw RequestError(404, "source_not_found");
        material = *q.column_text(0);
        original = *q.column_text(1);
        if (q.column_text(2))
            speaker_id = *q.column_text(2);
        ns = q.column_text(3).value_or("");
        source_key = q.column_text(4).value_or("");
        if (q.column_text(5))
            authored_on = *q.column_text(5);
    } else {
        auto prior =
            query(db,
                  "SELECT a.acquisition_id,a.material_id,a.source_actor_entity_id,a.authored_on,"
                  "m.inline_bytes,m.storage_kind,m.media_type FROM acquisition a JOIN material m "
                  "ON m.owner_id=a.owner_id "
                  "AND m.material_id=a.material_id WHERE a.owner_id=?1 AND a.source_namespace=?2 "
                  "AND a.external_key=?3",
                  {owner, ns, source_key});
        if (prior.step()) {
            const Value prior_actor =
                prior.column_text(2) ? Value(*prior.column_text(2)) : Value(nullptr);
            const Value prior_date =
                prior.column_text(3) ? Value(*prior.column_text(3)) : Value(nullptr);
            if (prior.column_text(5) != "inline" ||
                prior.column_text(6) != "text/plain; charset=utf-8" ||
                prior.column_text(4) != original || prior_date != authored_on)
                throw RequestError(409, "source_identity_conflict");
            if (source.contains("speaker_ref")) {
                const auto ref = text(source, "speaker_ref");
                auto input = std::find_if(entity_inputs.begin(), entity_inputs.end(),
                                          [&](const auto &e) { return text(e, "ref") == ref; });
                if (input == entity_inputs.end() ||
                    std::holds_alternative<std::nullptr_t>(prior_actor))
                    throw RequestError(409, "source_identity_conflict");
                const auto actor = std::get<std::string>(prior_actor);
                if (input->contains("entity_id")) {
                    if (text(*input, "entity_id") != actor)
                        throw RequestError(409, "source_identity_conflict");
                } else if (input->contains("identity_namespace")) {
                    auto declared = query(
                        db,
                        "SELECT entity_id FROM entity WHERE owner_id=?1 AND identity_namespace=?2 "
                        "AND identity_key=?3",
                        {owner, text(*input, "identity_namespace"), text(*input, "identity_key")});
                    if (!declared.step() || declared.column_text(0) != actor)
                        throw RequestError(409, "source_identity_conflict");
                } else
                    (*input)["entity_id"] = actor;
            } else if (speaker_id != prior_actor)
                throw RequestError(409, "source_identity_conflict");
            acquisition = *prior.column_text(0);
            material = *prior.column_text(1);
            speaker_id = prior_actor;
            reuse_source = true;
        } else {
            material = new_id(db);
            acquisition = new_id(db);
        }
    }
    const auto seq = change(db, owner, operation, digest, "write_memory");
    const auto memory = new_id(db);
    run(db, "INSERT INTO memory(owner_id,memory_id,created_seq) VALUES(?1,?2,?3)",
        {owner, memory, seq});
    std::map<std::string, std::string> binding_ids, entity_ids, component_ids;
    entity_ids["self"] =
        one_text(query(db, "SELECT self_entity_id FROM subject WHERE subject_id=?1", {owner}));
    if (!std::holds_alternative<std::nullptr_t>(speaker_id)) {
        const auto speaker = std::get<std::string>(speaker_id);
        one_text(query(
            db, "SELECT entity_id FROM entity WHERE owner_id=?1 AND entity_id=?2 AND kind='person'",
            {owner, speaker}));
        entity_ids["speaker"] = speaker;
    }
    for (const auto &b : bindings) {
        keys(b, {"ref", "scope", "description"});
        const auto ref = text(b, "ref"), id = new_id(db);
        if (!binding_ids.emplace(ref, id).second)
            throw RequestError(400, "binding_ref_duplicate");
        run(db,
            "INSERT INTO "
            "occurrence_binding(owner_id,memory_id,binding_id,scope,created_seq,description) "
            "VALUES(?1,?2,?3,?4,?5,?6)",
            {owner, memory, id, text(b, "scope"), seq, optional_text(b, "description")});
    }
    for (const auto &e : entity_inputs) {
        keys(e, {"ref", "entity_id", "kind", "name", "identity_namespace", "identity_key"});
        const auto ref = text(e, "ref");
        if (entity_ids.contains(ref))
            throw RequestError(400, "entity_ref_duplicate");
        std::string id, kind;
        if (e.contains("entity_id")) {
            id = text(e, "entity_id");
            kind = one_text(query(db, "SELECT kind FROM entity WHERE owner_id=?1 AND entity_id=?2",
                                  {owner, id}));
            if (e.contains("kind") && text(e, "kind") != kind)
                throw RequestError(422, "entity_kind_mismatch");
            if (e.contains("identity_namespace") || e.contains("identity_key"))
                throw RequestError(400, "entity_identity_mixed");
        } else {
            kind = text(e, "kind");
            Value identity_ns = optional_text(e, "identity_namespace"),
                  identity_key = optional_text(e, "identity_key");
            if (std::holds_alternative<std::nullptr_t>(identity_ns) !=
                std::holds_alternative<std::nullptr_t>(identity_key))
                throw RequestError(400, "entity_identity_incomplete");
            if (!std::holds_alternative<std::nullptr_t>(identity_ns)) {
                auto q = query(db,
                               "SELECT entity_id,kind FROM entity WHERE owner_id=?1 AND "
                               "identity_namespace=?2 AND identity_key=?3",
                               {owner, identity_ns, identity_key});
                if (q.step()) {
                    id = *q.column_text(0);
                    if (q.column_text(1) != kind)
                        throw RequestError(422, "entity_kind_mismatch");
                }
            }
            if (id.empty()) {
                id = new_id(db);
                run(db, "INSERT INTO entity VALUES(?1,?2,?3,?4,?5,?6,?7)",
                    {owner, id, kind,
                     std::string(std::holds_alternative<std::nullptr_t>(identity_key)
                                     ? "local"
                                     : "identified"),
                     identity_ns, identity_key, seq});
            }
        }
        entity_ids[ref] = id;
        if (e.contains("name")) {
            const auto cid = new_id(db);
            version(db, owner, cid, memory, binding_ids.begin()->second,
                    kind == "place" ? "object" : kind, seq);
            run(db, "INSERT INTO component_entity_ref VALUES(?1,?2,1,?3,?4,NULL)",
                {owner, cid, id, text(e, "name")});
        }
    }
    if (source.contains("speaker_ref")) {
        const auto ref = text(source, "speaker_ref");
        if (!entity_ids.contains(ref))
            throw RequestError(422, "source_reference_unknown");
        speaker_id = entity_ids.at(ref);
        one_text(query(
            db, "SELECT entity_id FROM entity WHERE owner_id=?1 AND entity_id=?2 AND kind='person'",
            {owner, speaker_id}));
    }
    for (const auto &c : components) {
        const auto kind = text(c, "kind");
        if (kind != "action" && kind != "relation" && kind != "state")
            throw RequestError(422, "component_kind_not_supported");
        const auto ref = text(c, "ref"), binding = text(c, "binding");
        if (!binding_ids.contains(binding))
            throw RequestError(422, "binding_reference_unknown");
        const auto cid = new_id(db);
        if (!component_ids.emplace(ref, cid).second)
            throw RequestError(400, "component_ref_duplicate");
        version(db, owner, cid, memory, binding_ids.at(binding), kind, seq);
    }
    if (!reuse_source) {
        run(db,
            "INSERT INTO "
            "material(owner_id,material_id,sha256,media_type,byte_length,storage_kind,inline_bytes,"
            "created_seq) VALUES(?1,?2,?3,'text/plain; charset=utf-8',?4,'inline',?5,?6)",
            {owner, material, sha256(original), std::int64_t(original.size()), bytes(original),
             seq});
        run(db,
            "INSERT INTO "
            "acquisition(owner_id,acquisition_id,material_id,source_actor_entity_id,source_"
            "namespace,"
            "external_key,created_seq,authored_on) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)",
            {owner, acquisition, material, speaker_id, ns, source_key, seq, authored_on});
    }
    for (const auto &c : components) {
        keys(c, {"ref", "binding", "kind", "rule", "rule_version", "modality", "negated", "roles",
                 "target", "value", "evidence"});
        const auto kind = text(c, "kind"), cid = component_ids.at(text(c, "ref"));
        const auto rule = lookup_rule(db, text(c, "rule"), integer(c, "rule_version", 1),
                                      kind == "state" ? "attribute" : kind);
        if (!c.contains("negated") || !c["negated"].is_boolean())
            throw RequestError(400, "boolean_required:negated");
        const auto negated = c["negated"].get<bool>();
        Value modality = kind == "state" ? Value(nullptr) : Value(text(c, "modality"));
        run(db, "INSERT INTO component_symbol VALUES(?1,?2,1,?3,?4,?5)",
            {owner, cid, rule, std::int64_t(negated), modality});
        if (kind == "state") {
            if (c.contains("roles") || c.contains("modality"))
                throw RequestError(400, "state_payload_invalid");
            put_target(db, owner, cid, "target", nullptr,
                       target(c.at("target"), entity_ids, component_ids));
            put_target(db, owner, cid, "value", nullptr,
                       target(c.at("value"), entity_ids, component_ids));
        } else {
            if (c.contains("target") || c.contains("value"))
                throw RequestError(400, "symbol_payload_invalid");
            for (const auto &r : items(c, "roles")) {
                keys(r, {"slot", "role", "target"});
                put_target(db, owner, cid, text(r, "slot"), text(r, "role"),
                           target(r.at("target"), entity_ids, component_ids));
            }
        }
        const auto &sources = items(c, "evidence");
        if (sources.empty())
            throw RequestError(422, "evidence_required");
        for (const auto &entry : sources)
            evidence(db, owner, cid, entry, original, material, acquisition, seq);
    }
    Json result{{"memory_id", memory},
                {"change_seq", seq},
                {"replayed", false},
                {"source_actor_entity_id", std::holds_alternative<std::nullptr_t>(speaker_id)
                                               ? Json(nullptr)
                                               : Json(std::get<std::string>(speaker_id))}};
    if (enqueue_index) {
        const auto job = new_id(db);
        const auto time = clock_us();
        run(db,
            "INSERT INTO "
            "processing_job(owner_id,job_id,operation_key,request_sha256,kind,status,phase,target_"
            "memory_id,"
            "input_material_id,source_actor_entity_id,authored_on,created_at,updated_at) "
            "VALUES(?1,?2,?3,?4,'embedding','queued','queued',?5,?6,?7,?8,?9,?9)",
            {owner, job, "index/" + memory, digest, memory, material, speaker_id, authored_on,
             time});
        result["index_job_id"] = job;
        result["index_status"] = "queued";
    }
    commit_checked(db, owner);
    return result;
}

Json Repository::queue_index(const std::string &owner, const std::string &memory,
                             const Json &request) const {
    keys(request, {"operation_key"});
    const auto operation = "reindex/" + text(request, "operation_key");
    const auto digest = sha256(Json{{"memory_id", memory}, {"request", request}}.dump());
    Connection db{path_};
    check(db);
    db.begin();
    auto prior = query(db,
                       "SELECT job_id,request_sha256,kind FROM processing_job WHERE owner_id=?1 "
                       "AND operation_key=?2",
                       {owner, operation});
    if (prior.step()) {
        if (prior.column_text(1) != digest || prior.column_text(2) != "embedding")
            throw RequestError(409, "operation_key_conflict");
        return {{"job_id", *prior.column_text(0)}, {"replayed", true}};
    }
    one_text(query(
        db,
        "SELECT memory_id FROM memory WHERE owner_id=?1 AND memory_id=?2 AND retired_seq IS NULL",
        {owner, memory}));
    auto source = query(
        db,
        "SELECT a.material_id,a.source_actor_entity_id,a.authored_on FROM memory_component c "
        "JOIN component_evidence e ON e.owner_id=c.owner_id AND e.component_id=c.component_id "
        "JOIN acquisition a ON a.owner_id=e.owner_id AND a.acquisition_id=e.acquisition_id "
        "WHERE c.owner_id=?1 AND c.memory_id=?2 ORDER BY e.created_seq,e.evidence_id LIMIT 1",
        {owner, memory});
    if (!source.step())
        throw RequestError(422, "memory_source_missing");
    const auto job = new_id(db);
    const auto time = clock_us();
    run(db,
        "INSERT INTO "
        "processing_job(owner_id,job_id,operation_key,request_sha256,kind,status,phase,target_"
        "memory_id,"
        "input_material_id,source_actor_entity_id,authored_on,created_at,updated_at) "
        "VALUES(?1,?2,?3,?4,'embedding','queued','queued',?5,?6,?7,?8,?9,?9)",
        {owner, job, operation, digest, memory, *source.column_text(0),
         source.column_text(1) ? Value(*source.column_text(1)) : Value(nullptr),
         source.column_text(2) ? Value(*source.column_text(2)) : Value(nullptr), time});
    commit_checked(db);
    return {{"job_id", job}, {"replayed", false}};
}

Json Repository::get_memory(const std::string &owner, const std::string &memory,
                            std::int64_t snapshot) const {
    Connection db{path_};
    check(db);
    const auto s = snapshot_seq(db, owner, snapshot);
    one_text(query(db,
                   "SELECT memory_id FROM memory WHERE owner_id=?1 AND memory_id=?2 AND "
                   "created_seq<=?3 AND (retired_seq IS NULL OR retired_seq>?3)",
                   {owner, memory, s}));
    Json result = {
        {"owner_id", owner}, {"memory_id", memory}, {"snapshot", s}, {"components", Json::array()}};
    auto rows = query(
        db,
        "SELECT c.component_id,c.kind,c.binding_id,r.component_revision FROM memory_component c "
        "JOIN component_revision r ON r.owner_id=c.owner_id AND r.component_id=c.component_id "
        "WHERE c.owner_id=?1 AND c.memory_id=?2 AND r.valid_from_seq<=?3 AND (r.valid_to_seq IS "
        "NULL OR r.valid_to_seq>?3) ORDER BY c.component_id",
        {owner, memory, s});
    while (rows.step()) {
        const auto cid = *rows.column_text(0), kind = *rows.column_text(1);
        const auto rev = rows.column_integer(3);
        Json c = {{"component_id", cid},
                  {"kind", kind},
                  {"binding_id", *rows.column_text(2)},
                  {"component_revision", rev}};
        if (kind == "person" || kind == "object" || kind == "concept") {
            auto q = query(db,
                           "SELECT entity_id,remembered_label FROM component_entity_ref WHERE "
                           "owner_id=?1 AND component_id=?2 AND component_revision=?3",
                           {owner, cid, rev});
            if (!q.step())
                throw database::DatabaseError("component_detail_missing");
            c["entity_id"] = *q.column_text(0);
            c["remembered_label"] = q.column_text(1) ? Json(*q.column_text(1)) : Json(nullptr);
        } else if (kind == "action" || kind == "relation" || kind == "state") {
            auto q = query(db,
                           "SELECT r.rule_key,r.version,s.negated,s.modality FROM component_symbol "
                           "s JOIN semantic_rule r ON r.rule_id=s.rule_id WHERE s.owner_id=?1 AND "
                           "s.component_id=?2 AND s.component_revision=?3",
                           {owner, cid, rev});
            if (!q.step())
                throw database::DatabaseError("component_detail_missing");
            c["rule"] = *q.column_text(0);
            c["rule_version"] = q.column_integer(1);
            c["negated"] = q.column_integer(2) != 0;
            c["modality"] = q.column_text(3) ? Json(*q.column_text(3)) : Json(nullptr);
        } else
            throw RequestError(501, "component_reader_not_implemented");
        c["targets"] = Json::array();
        auto targets = query(
            db,
            "SELECT "
            "slot_kind,slot_symbol,target_kind,entity_id,target_component_id,target_component_"
            "revision,value_text,value_decimal,value_boolean FROM component_target WHERE "
            "owner_id=?1 AND component_id=?2 AND component_revision=?3 ORDER BY target_id",
            {owner, cid, rev});
        while (targets.step())
            c["targets"].push_back(target_json(targets));
        c["evidence"] = Json::array();
        auto ev = query(
            db,
            "SELECT "
            "e.evidence_id,e.acquisition_id,a.material_id,f.byte_start,f.byte_end,substr(m.inline_"
            "bytes,f.byte_start+1,f.byte_end-f.byte_start) FROM component_evidence e JOIN "
            "acquisition a ON a.owner_id=e.owner_id AND a.acquisition_id=e.acquisition_id JOIN "
            "material_fragment f ON f.owner_id=e.owner_id AND f.fragment_id=e.fragment_id JOIN "
            "material m ON m.owner_id=f.owner_id AND m.material_id=f.material_id WHERE "
            "e.owner_id=?1 AND e.component_id=?2 AND e.component_revision=?3 AND e.created_seq<=?4 "
            "ORDER BY e.evidence_id",
            {owner, cid, rev, s});
        while (ev.step())
            c["evidence"].push_back({{"evidence_id", *ev.column_text(0)},
                                     {"acquisition_id", *ev.column_text(1)},
                                     {"material_id", *ev.column_text(2)},
                                     {"byte_start", ev.column_integer(3)},
                                     {"byte_end", ev.column_integer(4)},
                                     {"quote", *ev.column_text(5)}});
        c["use_count"] = one_int(
            query(db,
                  "SELECT count(*) FROM component_activation WHERE owner_id=?1 AND component_id=?2 "
                  "AND component_revision=?3 AND activation_kind='use' AND created_seq<=?4",
                  {owner, cid, rev, s}));
        c["computed_states"] = Json::array();
        auto states = query(db,
                            "SELECT "
                            "json_object('calculation_version',a.calculation_version,'value',a."
                            "value_num,'state_version',a.state_version) "
                            "FROM component_state_revision a WHERE a.owner_id=?1 AND "
                            "a.component_id=?2 AND a.component_revision=?3 AND a.created_seq<=?4 "
                            "AND NOT EXISTS(SELECT 1 FROM component_state_revision b WHERE "
                            "b.owner_id=a.owner_id AND b.component_id=a.component_id "
                            "AND b.component_revision=a.component_revision AND "
                            "b.calculation_version=a.calculation_version AND b.created_seq<=?4 AND "
                            "b.state_version>a.state_version)",
                            {owner, cid, rev, s});
        while (states.step())
            c["computed_states"].push_back(Json::parse(*states.column_text(0)));
        c["strength_status"] = c["computed_states"].empty() ? "not_computed" : "available";
        result["components"].push_back(std::move(c));
    }
    return result;
}
Json Repository::list_memories(const std::string &owner, std::int64_t offset, std::int64_t limit,
                               std::int64_t snapshot) const {
    if (offset < 0 || limit < 1 || limit > 100)
        throw RequestError(400, "page_invalid");
    Connection db{path_};
    check(db);
    const auto s = snapshot_seq(db, owner, snapshot);
    const auto total = one_int(query(db,
                                     "SELECT count(*) FROM memory WHERE owner_id=?1 AND "
                                     "created_seq<=?2 AND (retired_seq IS NULL OR retired_seq>?2)",
                                     {owner, s}));
    auto q = query(
        db,
        "SELECT memory_id,created_seq,(SELECT substr(CAST(substr(mat.inline_bytes,f.byte_start+1,"
        "f.byte_end-f.byte_start) AS TEXT),1,160) FROM memory_component c JOIN component_evidence "
        "e "
        "ON e.owner_id=c.owner_id AND e.component_id=c.component_id JOIN material_fragment f "
        "ON f.owner_id=e.owner_id AND f.fragment_id=e.fragment_id JOIN material mat ON "
        "mat.owner_id=f.owner_id AND mat.material_id=f.material_id WHERE "
        "c.owner_id=memory.owner_id "
        "AND c.memory_id=memory.memory_id AND e.created_seq<=?2 ORDER BY "
        "e.created_seq,e.evidence_id LIMIT 1) "
        "FROM memory WHERE owner_id=?1 AND created_seq<=?2 AND "
        "(retired_seq IS NULL OR retired_seq>?2) ORDER BY created_seq,memory_id LIMIT ?3 OFFSET ?4",
        {owner, s, limit, offset});
    Json list = Json::array();
    while (q.step())
        list.push_back({{"memory_id", *q.column_text(0)},
                        {"created_seq", q.column_integer(1)},
                        {"source_excerpt", q.column_text(2).value_or("")}});
    return {{"items", list},    {"total", total},
            {"offset", offset}, {"limit", limit},
            {"snapshot", s},    {"has_more", std::int64_t(list.size()) < total - offset}};
}
Json Repository::retire_memory(const std::string &owner, const std::string &memory,
                               const Json &request) const {
    keys(request, {"operation_key", "reason"});
    const auto operation = text(request, "operation_key"), reason = text(request, "reason");
    const auto digest = sha256(Json{{"memory_id", memory}, {"request", request}}.dump());
    Connection db{path_};
    check(db);
    db.begin();
    auto seq = replay_seq(db, owner, operation, digest, "retire_memory:" + reason);
    const bool replay = seq != 0;
    if (!replay) {
        auto row = query(db, "SELECT retired_seq FROM memory WHERE owner_id=?1 AND memory_id=?2",
                         {owner, memory});
        if (!row.step())
            throw RequestError(404, "memory_not_found");
        if (row.column_text(0))
            throw RequestError(409, "memory_already_retired");
        seq = change(db, owner, operation, digest, "retire_memory:" + reason);
        run(db, "UPDATE memory SET retired_seq=?3 WHERE owner_id=?1 AND memory_id=?2",
            {owner, memory, seq});
        commit_checked(db, owner);
    }
    return {{"memory_id", memory},
            {"change_seq", seq},
            {"last_active_snapshot", seq - 1},
            {"replayed", replay}};
}

Json Repository::record_use(const std::string &owner, const Json &request) const {
    keys(request, {"operation_key", "namespace", "event_key", "occurred_at", "components"});
    const auto operation = text(request, "operation_key"), digest = sha256(request.dump());
    const auto &refs = items(request, "components");
    if (refs.empty())
        throw RequestError(400, "used_components_required");
    Connection db{path_};
    check(db);
    db.begin();
    auto seq = replay_seq(db, owner, operation, digest, "record_use");
    const bool replay = seq != 0;
    if (!replay) {
        seq = change(db, owner, operation, digest, "record_use");
        const auto ns = text(request, "namespace"), event = text(request, "event_key");
        const auto at = integer(request, "occurred_at", clock_us());
        std::set<std::pair<std::string, std::int64_t>> seen;
        for (const auto &ref : refs) {
            keys(ref, {"component_id", "component_revision"});
            const auto cid = text(ref, "component_id");
            const auto revision = integer(ref, "component_revision", 0);
            if (revision < 1 || !seen.emplace(cid, revision).second)
                throw RequestError(400, "used_reference_invalid");
            run(db, "INSERT INTO component_activation VALUES(?1,?2,?3,?4,?5,?6,'use',?7,?8)",
                {owner, cid, revision, new_id(db), ns, event, at, seq});
        }
        commit_checked(db, owner);
    }
    return {{"change_seq", seq},
            {"replayed", replay},
            {"recorded_components", refs.size()},
            {"strength_status", "not_computed"}};
}

Json Repository::list_stores(std::int64_t offset, std::int64_t limit) const {
    if (offset < 0 || limit < 1 || limit > 100)
        throw RequestError(400, "page_invalid");
    Connection db{path_};
    check(db);
    auto q = query(db,
                   "SELECT subject_id,external_key,self_entity_id,current_change_seq,display_name "
                   "FROM subject "
                   "ORDER BY external_key,subject_id LIMIT ?1 OFFSET ?2",
                   {limit, offset});
    Json items = Json::array();
    while (q.step())
        items.push_back(
            {{"owner_id", *q.column_text(0)},
             {"external_key", *q.column_text(1)},
             {"self_entity_id", *q.column_text(2)},
             {"change_seq", q.column_integer(3)},
             {"display_name", q.column_text(4) ? Json(*q.column_text(4)) : Json(nullptr)}});
    const auto total = one_int(query(db, "SELECT count(*) FROM subject"));
    return {{"items", items},
            {"total", total},
            {"offset", offset},
            {"limit", limit},
            {"has_more", offset + std::int64_t(items.size()) < total}};
}

Json Repository::get_material(const std::string &owner, const std::string &material) const {
    Connection db{path_};
    check(db);
    auto row =
        query(db,
              "SELECT media_type,CAST(inline_bytes AS TEXT),sha256,byte_length FROM material "
              "WHERE owner_id=?1 AND material_id=?2 AND storage_kind='inline'",
              {owner, material});
    if (!row.step())
        throw RequestError(404, "material_not_found");
    if (!row.column_text(0)->starts_with("text/"))
        throw RequestError(415, "material_not_text");
    return {{"material_id", material},
            {"media_type", *row.column_text(0)},
            {"text", *row.column_text(1)},
            {"sha256", *row.column_text(2)},
            {"byte_length", row.column_integer(3)}};
}

Json Repository::graph(const std::string &owner, const std::string &memory,
                       std::int64_t snapshot) const {
    const auto detail = get_memory(owner, memory, snapshot);
    const auto store = get_store(owner);
    std::map<std::string, Json> nodes;
    Json edges = Json::array();
    for (const auto &c : detail.at("components")) {
        if (c.contains("entity_id")) {
            const auto id = c.at("entity_id").get<std::string>();
            const auto label = c.value("remembered_label", Json(nullptr));
            nodes["entity:" + id] = {{"id", "entity:" + id},
                                     {"kind", c.at("kind")},
                                     {"label", label.is_string() ? label.get<std::string>() : "?"},
                                     {"component_id", c.at("component_id")},
                                     {"component_revision", c.at("component_revision")}};
        }
    }
    for (const auto &c : detail.at("components")) {
        if (c.contains("entity_id"))
            continue;
        const auto cid = c.at("component_id").get<std::string>();
        const auto node_id =
            cid + ":" + std::to_string(c.at("component_revision").get<std::int64_t>());
        auto label = c.value("rule", c.at("kind").get<std::string>());
        if (label.starts_with("surface/"))
            label = label.substr(8);
        if (c.value("negated", false))
            label = "¬ " + label;
        nodes["component:" + node_id] = {{"id", "component:" + node_id},
                                         {"kind", "component"},
                                         {"label", label},
                                         {"component_id", cid},
                                         {"component_revision", c.at("component_revision")},
                                         {"subtitle", c.value("modality", Json(nullptr))}};
        for (const auto &target : c.at("targets")) {
            std::string to;
            const auto role = target.value("role", target.at("slot").get<std::string>());
            if (target.contains("entity_id")) {
                const auto eid = target.at("entity_id").get<std::string>();
                to = "entity:" + eid;
                if (!nodes.contains(to)) {
                    Connection db{path_};
                    auto q = query(db, "SELECT kind FROM entity WHERE owner_id=?1 AND entity_id=?2",
                                   {owner, eid});
                    if (!q.step())
                        throw database::DatabaseError("graph_entity_missing");
                    nodes[to] = {{"id", to},
                                 {"kind", *q.column_text(0)},
                                 {"label", eid == store.at("self_entity_id").get<std::string>()
                                               ? (store.at("display_name").is_string()
                                                      ? store.at("display_name").get<std::string>()
                                                      : store.at("external_key").get<std::string>())
                                               : "?"}};
                }
            } else if (target.contains("component_id")) {
                to = "component:" + target.at("component_id").get<std::string>() + ":" +
                     target.at("component_revision").dump();
                if (!nodes.contains(to))
                    nodes[to] = {{"id", to},
                                 {"kind", "component"},
                                 {"label", target.at("component_id").get<std::string>()},
                                 {"component_id", target.at("component_id")},
                                 {"component_revision", target.at("component_revision")}};
            } else {
                to = "literal:" + cid + ":" + std::to_string(edges.size());
                std::string value = target.contains("text") ? target.at("text").get<std::string>()
                                    : target.contains("decimal")
                                        ? target.at("decimal").get<std::string>()
                                    : target.contains("boolean") ? target.at("boolean").dump()
                                                                 : "?";
                nodes[to] = {{"id", to}, {"kind", "concept"}, {"label", value}};
            }
            const bool actor = role == "actor" || role == "subject" || role == "target";
            edges.push_back({{"id", "edge:" + std::to_string(edges.size())},
                             {"source", actor ? to : "component:" + node_id},
                             {"target", actor ? "component:" + node_id : to},
                             {"label", role}});
        }
        for (const auto &ev : c.at("evidence")) {
            const auto id = "evidence:" + ev.at("material_id").get<std::string>() + ":" +
                            ev.at("byte_start").dump() + ":" + ev.at("byte_end").dump();
            nodes[id] = {{"id", id},
                         {"kind", "evidence"},
                         {"label", ev.at("quote")},
                         {"evidence", ev.at("quote")}};
            edges.push_back({{"id", "edge:" + std::to_string(edges.size())},
                             {"source", "component:" + node_id},
                             {"target", id},
                             {"label", "evidence"}});
        }
    }
    Json result_nodes = Json::array();
    for (const auto &[id, node] : nodes) {
        (void)id;
        result_nodes.push_back(node);
    }
    return {{"nodes", result_nodes},
            {"edges", edges},
            {"memory_id", memory},
            {"snapshot", detail.at("snapshot")}};
}

} // namespace her_memeries::storage
