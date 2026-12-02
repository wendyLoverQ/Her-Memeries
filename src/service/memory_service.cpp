#include "service/memory_service.hpp"
#include "database/sqlite.hpp"
#include "domain/lifespan.hpp"
#include "support/crypto.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

namespace her_memeries::service {
namespace {
using database::Connection;
using database::Statement;
using database::Value;
using storage::Json;
using storage::RequestError;
using namespace std::chrono_literals;
Statement q(Connection &db, const std::string &sql, std::initializer_list<Value> values = {}) {
    return db.prepare_values(sql, {values.begin(), values.size()});
}
void run(Connection &db, const std::string &sql, std::initializer_list<Value> values = {}) {
    db.execute_values(sql, {values.begin(), values.size()});
}
std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
std::string str(Statement query) {
    if (!query.step())
        throw RequestError(404, "record_not_found");
    auto value = query.column_text(0);
    if (!value || query.step())
        throw std::runtime_error("unique_result_required");
    return *value;
}
std::int64_t num(Statement query) {
    if (!query.step())
        throw RequestError(404, "record_not_found");
    auto value = query.column_integer(0);
    if (query.step())
        throw std::runtime_error("unique_result_required");
    return value;
}
std::string id(Connection &db) { return str(q(db, "SELECT lower(hex(randomblob(16)))")); }
std::vector<std::byte> blob(const std::string &s) {
    std::vector<std::byte> out(s.size());
    std::memcpy(out.data(), s.data(), s.size());
    return out;
}
std::vector<std::byte> vector_blob(const std::vector<float> &v) {
    std::vector<std::byte> out;
    out.reserve(v.size() * 4);
    for (float f : v) {
        const auto n = std::bit_cast<std::uint32_t>(f);
        for (int shift = 0; shift < 32; shift += 8)
            out.push_back(std::byte((n >> shift) & 255));
    }
    return out;
}
std::string text(const Json &value, const char *key) {
    if (!value.contains(key) || !value[key].is_string() ||
        value[key].get_ref<const std::string &>().empty())
        throw RequestError(400, "text_required:" + std::string(key));
    return value[key].get<std::string>();
}
void keys(const Json &value, std::initializer_list<std::string_view> allowed) {
    if (!value.is_object())
        throw RequestError(400, "object_required");
    for (auto it = value.begin(); it != value.end(); ++it)
        if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end())
            throw RequestError(400, "unknown_field:" + it.key());
}
std::int64_t begin_change(Connection &db, const std::string &owner, const std::string &operation,
                          const std::string &reason) {
    auto seq = num(q(db, "SELECT current_change_seq+1 FROM subject WHERE subject_id=?1", {owner}));
    run(db,
        "INSERT INTO change_set(owner_id,change_seq,operation_key,recorded_at,reason_text) "
        "VALUES(?1,?2,?3,?4,?5)",
        {owner, seq, operation, now(), reason});
    return seq;
}
void commit(Connection &db, const std::string &owner) {
    run(db, "UPDATE change_set SET is_sealed=1 WHERE owner_id=?1 AND is_sealed=0", {owner});
    auto invalid = q(db, "SELECT rule FROM integrity_violation LIMIT 1");
    if (invalid.step())
        throw std::runtime_error("memory_integrity_violation:" + *invalid.column_text(0));
    db.commit();
}
std::string material(Connection &db, const std::string &owner, const std::string &body,
                     const std::string &type, std::int64_t seq) {
    auto value = id(db);
    run(db,
        "INSERT INTO "
        "material(owner_id,material_id,sha256,media_type,byte_length,storage_kind,inline_bytes,"
        "created_seq) VALUES(?1,?2,?3,?4,?5,'inline',?6,?7)",
        {owner, value, support::sha256(body), type, std::int64_t(body.size()), blob(body), seq});
    return value;
}
Json job_row(Statement &r) {
    Json value = {{"job_id", *r.column_text(0)},       {"kind", *r.column_text(1)},
                  {"status", *r.column_text(2)},       {"phase", *r.column_text(3)},
                  {"created_at", r.column_integer(4)}, {"done_count", r.column_integer(5)},
                  {"total_count", r.column_integer(6)}};
    value["error_code"] = r.column_text(7) ? Json(*r.column_text(7)) : Json(nullptr);
    value["error_detail"] = r.column_text(8) ? Json(*r.column_text(8)) : Json(nullptr);
    value["source_actor_entity_id"] = r.column_text(10) ? Json(*r.column_text(10)) : Json(nullptr);
    if (r.column_text(11))
        value["memory_id"] = *r.column_text(11);
    if (auto result = r.column_text(9)) {
        value["result"] = Json::parse(*result);
        if (value["result"].contains("memory_ids") && !value["result"]["memory_ids"].empty())
            value["memory_id"] = value["result"]["memory_ids"][0];
    }
    return value;
}
const std::string job_columns =
    "job_id,kind,status,phase,created_at,done_count,total_count,error_"
    "code,error_detail,result_json,source_actor_entity_id,target_memory_id";
} // namespace

struct MemoryService::Impl {
    std::string path;
    storage::Repository repository;
    embedding::Encoder &models;
    Connection anchor;
    std::mutex mutex;
    std::condition_variable_any wake;
    std::jthread worker;
    std::atomic<bool> healthy{true};
    Impl(std::string p, embedding::Encoder &m)
        : path(std::move(p)), repository(path), models(m), anchor(path) {
        Connection &db = anchor;
        run(db,
            "UPDATE processing_job SET "
            "status='failed',error_code='processing_interrupted',error_detail='The previous "
            "process ended before completing this job.',updated_at=?1 WHERE status='running' AND "
            "kind='embedding'",
            {now()});
        worker = std::jthread([this](std::stop_token stop) { loop(stop); });
    }
    void update(const std::string &owner, const std::string &job, const std::string &phase,
                std::int64_t done, std::int64_t total) {
        Connection db{path};
        run(db,
            "UPDATE processing_job SET phase=?3,done_count=?4,total_count=?5,updated_at=?6 WHERE "
            "owner_id=?1 AND job_id=?2 AND status='running'",
            {owner, job, phase, done, total, now()});
    }
    void loop(std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::string owner, job, memory;
            try {
                {
                    Connection db{path};
                    bool has_queued = false;
                    {
                        auto available = q(db, "SELECT 1 FROM processing_job WHERE status='queued' "
                                               "AND kind='embedding' LIMIT 1");
                        has_queued = available.step();
                    }
                    if (!has_queued) {
                        std::unique_lock lock(mutex);
                        wake.wait_for(lock, stop, 1s, [] { return false; });
                        continue;
                    }
                    db.begin();
                    auto row = q(
                        db,
                        "SELECT owner_id,job_id,target_memory_id FROM processing_job WHERE "
                        "status='queued' AND kind='embedding' ORDER BY created_at,job_id LIMIT 1");
                    if (row.step()) {
                        const auto claimed_owner = *row.column_text(0),
                                   claimed_job = *row.column_text(1),
                                   claimed_memory = *row.column_text(2);
                        run(db,
                            "UPDATE processing_job SET "
                            "status='running',phase='preparing',updated_at=?3 WHERE owner_id=?1 "
                            "AND job_id=?2 AND status='queued'",
                            {claimed_owner, claimed_job, now()});
                        db.commit();
                        owner = claimed_owner;
                        job = claimed_job;
                        memory = claimed_memory;
                    } else
                        db.rollback();
                }
                if (job.empty()) {
                    std::unique_lock lock(mutex);
                    wake.wait_for(lock, stop, 1s, [] { return false; });
                    continue;
                }
                const auto result = process_index(owner, job, memory);
                const bool partial =
                    result.contains("unresolved") && !result.at("unresolved").empty();
                Connection db{path};
                run(db,
                    "UPDATE processing_job SET status=?3,phase='done',result_json=?4,updated_at=?5 "
                    "WHERE owner_id=?1 AND job_id=?2",
                    {owner, job, std::string(partial ? "partial" : "completed"), result.dump(),
                     now()});
            } catch (const std::exception &error) {
                const auto *sqlite_error = dynamic_cast<const database::DatabaseError *>(&error);
                if (job.empty() && sqlite_error &&
                    (sqlite_error->sqlite_code & 0xff) == SQLITE_BUSY) {
                    std::unique_lock lock(mutex);
                    wake.wait_for(lock, stop, 1s, [] { return false; });
                    continue;
                }
                if (!job.empty()) {
                    try {
                        Connection db{path};
                        std::string message = error.what();
                        auto split = message.find(':');
                        run(db,
                            "UPDATE processing_job SET "
                            "status='failed',phase='failed',error_code=?3,error_detail=?4,updated_"
                            "at=?5 WHERE owner_id=?1 AND job_id=?2",
                            {owner, job, message.substr(0, split), message.substr(0, 1200), now()});
                    } catch (const std::exception &storage_error) {
                        healthy.store(false);
                        std::cerr << "job_failure_persistence_failed: " << storage_error.what()
                                  << '\n';
                        return;
                    }
                } else {
                    healthy.store(false);
                    std::cerr << "job_queue_failed: " << error.what() << '\n';
                    return;
                }
            }
        }
    }
    void ensure_surface_rule(const std::string &predicate) {
        if (predicate.empty() || predicate.size() > 240)
            throw RequestError(400, "predicate_invalid");
        const auto key = "surface/" + predicate;
        Connection db{path};
        auto existing = q(db,
                          "SELECT rule_id FROM semantic_rule WHERE rule_key=?1 AND version=1 AND "
                          "rule_kind='relation'",
                          {key});
        if (existing.step())
            return;
        Json slots = Json::array();
        for (const auto &name : {"actor", "object", "recipient", "sender", "reporter", "place"})
            slots.push_back({{"name", name},
                             {"kind", "role"},
                             {"target_type", "entity"},
                             {"min", std::string(name) == "actor" ? 1 : 0},
                             {"max", 1}});
        for (const auto &name : {"value", "time"})
            slots.push_back({{"name", name},
                             {"kind", "argument"},
                             {"target_type", "text"},
                             {"min", 0},
                             {"max", 1}});
        repository.register_rule(
            {{"key", key},
             {"version", 1},
             {"kind", "relation"},
             {"definition",
              "Surface expression: " + predicate +
                  ". Roles retain the source meaning; no additional logical axioms are implied."},
             {"slots", slots}});
    }
    Json process_index(const std::string &owner, const std::string &job,
                       const std::string &memory) {
        std::optional<std::string> authored;
        {
            Connection db{path};
            auto row =
                q(db, "SELECT authored_on FROM processing_job WHERE owner_id=?1 AND job_id=?2",
                  {owner, job});
            if (!row.step())
                throw RequestError(404, "job_not_found");
            authored = row.column_text(0);
        }
        update(owner, job, "annotating", 0, 1);
        annotate_life(owner, memory, authored);
        update(owner, job, "embedding", 0, 1);
        embed_memory(owner, memory, "job/" + job + "/vectors");
        update(owner, job, "done", 1, 1);
        return {{"memory_ids", Json::array({memory})},
                {"index_status", "ready"},
                {"profile_id", models.profile_id()}};
    }
    void embed_memory(const std::string &, const std::string &, const std::string &);
    void annotate_life(const std::string &, const std::string &,
                       const std::optional<std::string> &);
};

MemoryService::MemoryService(std::string path, embedding::Encoder &models)
    : impl_(std::make_unique<Impl>(std::move(path), models)) {}
MemoryService::~MemoryService() { stop(); }
bool MemoryService::healthy() const { return impl_->healthy.load(); }
void MemoryService::stop() {
    if (impl_ && impl_->worker.joinable()) {
        impl_->worker.request_stop();
        impl_->wake.notify_all();
        impl_->worker.join();
    }
}
/** 接收上游结构化关系；后端分配引用并原子保存内容与索引任务，不进行语义提取。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
Json MemoryService::write_memory(const std::string &owner, const Json &input) {
    if (!healthy())
        throw RequestError(503, "worker_unavailable");
    keys(input, {"operation_key", "source", "relations"});
    const auto operation = text(input, "operation_key");
    const auto &source = input.at("source");
    keys(source, {"text", "author", "actor_entity_id", "actor_identity", "authored_on", "namespace",
                  "key"});
    const auto original = text(source, "text"), author = text(source, "author");
    const auto self = impl_->repository.get_store(owner).at("self_entity_id").get<std::string>();
    Json entities = Json::array();
    Json speaker{{"ref", "source_author"}, {"kind", "person"}};
    if (source.contains("actor_entity_id") && source.contains("actor_identity"))
        throw RequestError(400, "source_identity_mixed");
    if (source.contains("actor_identity")) {
        if (author == "@self")
            throw RequestError(400, "source_actor_conflict");
        const auto &identity = source.at("actor_identity");
        keys(identity, {"namespace", "key"});
        speaker["identity_namespace"] = text(identity, "namespace");
        speaker["identity_key"] = text(identity, "key");
    } else if (source.contains("actor_entity_id")) {
        const auto eid = text(source, "actor_entity_id");
        if (author == "@self" && eid != self)
            throw RequestError(400, "source_actor_conflict");
        speaker["entity_id"] = eid;
    } else if (author == "@self")
        speaker["entity_id"] = self;
    if (author != "@self")
        speaker["name"] = author;
    entities.push_back(speaker);
    Json saved_source{{"text", original},
                      {"namespace", source.value("namespace", std::string("structured_api"))},
                      {"key", source.value("key", operation)},
                      {"speaker_ref", "source_author"}};
    if (source.contains("authored_on") && !source["authored_on"].is_null()) {
        auto date = domain::parse_calendar(text(source, "authored_on"));
        if (!date || date->precision != "day")
            throw RequestError(400, "date_invalid");
        saved_source["authored_on"] = domain::format_date(date->earliest);
    }
    if (!input.contains("relations") || !input["relations"].is_array() ||
        input["relations"].empty())
        throw RequestError(400, "relations_required");
    const std::set<std::string> kinds{"person", "object", "place", "concept"};
    const std::set<std::string> modes{"asserted", "reported",    "planned",
                                      "imagined", "conditional", "undetermined"};
    std::map<std::string, std::pair<std::string, Json>> mentions;
    auto target = [&](const Json &value) -> Json {
        if (value.is_null())
            return nullptr;
        if (value.is_string()) {
            if (value == "@owner")
                return {{"entity", "self"}};
            if (value != "@source_author")
                throw RequestError(400, "entity_reference_invalid");
            return {{"entity", "source_author"}};
        }
        keys(value, {"entity_id", "identity", "kind", "label", "ref"});
        if ((value.contains("ref") &&
             (value.contains("entity_id") || value.contains("identity"))) ||
            (value.contains("entity_id") && value.contains("identity")))
            throw RequestError(400, "entity_reference_mixed");
        if (value.contains("kind") && !kinds.contains(text(value, "kind")))
            throw RequestError(400, "entity_kind_invalid");
        Json entity;
        std::string key;
        if (value.contains("entity_id")) {
            const auto eid = text(value, "entity_id");
            entity["entity_id"] = eid;
            key = "id/" + eid;
            if (value.contains("kind"))
                entity["kind"] = text(value, "kind");
            if (value.contains("label"))
                entity["name"] = text(value, "label");
        } else if (value.contains("identity")) {
            const auto &identity = value.at("identity");
            keys(identity, {"namespace", "key"});
            const auto kind = text(value, "kind"), ns = text(identity, "namespace"),
                       external = text(identity, "key");
            entity = {{"kind", kind}, {"identity_namespace", ns}, {"identity_key", external}};
            if (value.contains("label"))
                entity["name"] = text(value, "label");
            key = "external/" + Json::array({ns, external}).dump();
        } else {
            const auto kind = text(value, "kind"), label = text(value, "label");
            entity = {{"kind", kind}, {"name", label}};
            key = value.contains("ref") ? "ref/" + text(value, "ref")
                                        : "mention/" + Json::array({kind, label}).dump();
        }
        auto found = mentions.find(key);
        if (found != mentions.end()) {
            if (found->second.second != entity)
                throw RequestError(400, "entity_reference_conflict");
            return {{"entity", found->second.first}};
        }
        const auto local = "entity_" + std::to_string(mentions.size() + 1);
        mentions.emplace(key, std::make_pair(local, entity));
        entity["ref"] = local;
        entities.push_back(entity);
        return {{"entity", local}};
    };
    Json components = Json::array(), bindings = Json::array(), rules = Json::array();
    std::set<std::string> registered;
    for (const auto &relation : input.at("relations")) {
        keys(relation, {"predicate", "actor", "object", "recipient", "sender", "reporter", "place",
                        "value", "time", "negated", "modality", "evidence"});
        const auto predicate = text(relation, "predicate"), mode = text(relation, "modality");
        if (predicate.size() > 240)
            throw RequestError(400, "predicate_invalid");
        if (!modes.contains(mode))
            throw RequestError(400, "modality_invalid");
        if (!relation.contains("actor"))
            throw RequestError(400, "actor_required");
        if (!relation.contains("negated") || !relation["negated"].is_boolean())
            throw RequestError(400, "boolean_required:negated");
        if (!relation.contains("evidence") || !relation["evidence"].is_array() ||
            relation["evidence"].empty())
            throw RequestError(400, "evidence_required");
        const auto ref = "relation_" + std::to_string(components.size() + 1);
        Json roles = Json::array();
        for (const auto &name : {"actor", "object", "recipient", "sender", "reporter", "place"})
            if (relation.contains(name))
                roles.push_back(
                    {{"slot", "role"}, {"role", name}, {"target", target(relation.at(name))}});
        for (const auto &name : {"value", "time"})
            if (relation.contains(name)) {
                const auto value =
                    relation.at(name).is_null() ? Json(nullptr) : Json(text(relation, name));
                roles.push_back({{"slot", "argument"}, {"role", name}, {"target", value}});
            }
        bindings.push_back({{"ref", ref}, {"scope", "applicability"}});
        components.push_back({{"ref", ref},
                              {"binding", ref},
                              {"kind", "relation"},
                              {"rule", "surface/" + predicate},
                              {"rule_version", 1},
                              {"modality", mode},
                              {"negated", relation.at("negated")},
                              {"roles", roles},
                              {"evidence", relation.at("evidence")}});
        if (registered.insert(predicate).second) {
            Json slots = Json::array();
            for (const auto &name : {"actor", "object", "recipient", "sender", "reporter", "place"})
                slots.push_back({{"name", name},
                                 {"kind", "role"},
                                 {"target_type", "entity"},
                                 {"min", std::string(name) == "actor" ? 1 : 0},
                                 {"max", 1}});
            for (const auto &name : {"value", "time"})
                slots.push_back({{"name", name},
                                 {"kind", "argument"},
                                 {"target_type", "text"},
                                 {"min", 0},
                                 {"max", 1}});
            rules.push_back({{"key", "surface/" + predicate},
                             {"version", 1},
                             {"kind", "relation"},
                             {"definition", "Surface expression: " + predicate +
                                                ". Roles retain the source meaning; no additional "
                                                "logical axioms are implied."},
                             {"slots", slots}});
        }
    }
    auto result = impl_->repository.write_memory(owner,
                                                 {{"operation_key", operation},
                                                  {"source", saved_source},
                                                  {"entities", entities},
                                                  {"bindings", bindings},
                                                  {"components", components},
                                                  {"rules", rules}},
                                                 true);
    impl_->wake.notify_all();
    return result;
}
Json MemoryService::reindex(const std::string &owner, const std::string &memory,
                            const Json &input) {
    if (!healthy())
        throw RequestError(503, "worker_unavailable");
    const auto result = impl_->repository.queue_index(owner, memory, input);
    impl_->wake.notify_all();
    return job(owner, result.at("job_id").get<std::string>());
}
Json MemoryService::jobs(const std::string &owner, std::int64_t offset, std::int64_t limit) const {
    if (offset < 0 || limit < 1 || limit > 100)
        throw RequestError(400, "page_invalid");
    impl_->repository.get_store(owner);
    Connection db{impl_->path};
    auto rows = q(db,
                  "SELECT " + job_columns +
                      " FROM processing_job WHERE owner_id=?1 ORDER BY created_at DESC,job_id "
                      "LIMIT ?2 OFFSET ?3",
                  {owner, limit, offset});
    Json result = Json::array();
    while (rows.step())
        result.push_back(job_row(rows));
    const auto total = num(q(db, "SELECT count(*) FROM processing_job WHERE owner_id=?1", {owner}));
    return {{"items", result},
            {"total", total},
            {"offset", offset},
            {"limit", limit},
            {"has_more", offset + std::int64_t(result.size()) < total}};
}
Json MemoryService::job(const std::string &owner, const std::string &jobid) const {
    Connection db{impl_->path};
    auto row =
        q(db, "SELECT " + job_columns + " FROM processing_job WHERE owner_id=?1 AND job_id=?2",
          {owner, jobid});
    if (!row.step())
        throw RequestError(404, "job_not_found");
    return job_row(row);
}

namespace {
struct Projection {
    std::string text;
    std::vector<std::pair<std::string, std::int64_t>> dependencies;
};
Projection project_component(const Json &component, const Json &detail, const std::string &self) {
    Projection result;
    result.dependencies.emplace_back(component.at("component_id").get<std::string>(),
                                     component.at("component_revision").get<std::int64_t>());
    auto predicate = component.value("rule", component.at("kind").get<std::string>());
    if (predicate.starts_with("surface/"))
        predicate = predicate.substr(8);
    result.text = "关系：" + predicate + "；否定：" +
                  (component.value("negated", false) ? "是" : "否") + "；表达性质：" +
                  component.value("modality", Json("undetermined")).dump();
    for (const auto &target : component.at("targets")) {
        std::string label;
        if (target.contains("entity_id")) {
            const auto eid = target.at("entity_id").get<std::string>();
            std::set<std::string> labels;
            for (const auto &candidate : detail.at("components"))
                if (candidate.value("entity_id", std::string{}) == eid &&
                    candidate.contains("remembered_label") &&
                    candidate["remembered_label"].is_string()) {
                    labels.insert(candidate["remembered_label"].get<std::string>());
                    result.dependencies.emplace_back(
                        candidate["component_id"].get<std::string>(),
                        candidate["component_revision"].get<std::int64_t>());
                }
            if (labels.size() > 1)
                throw std::runtime_error("projection_entity_label_ambiguous");
            if (!labels.empty())
                label = *labels.begin();
            else
                label = eid == self ? "我" : "未命名参与者";
        } else if (target.contains("text"))
            label = target["text"].get<std::string>();
        else if (target.contains("decimal"))
            label = target["decimal"].get<std::string>();
        else if (target.contains("boolean"))
            label = target["boolean"].dump();
        else if (target.at("kind") == "undetermined")
            label = "未确定";
        else
            throw std::runtime_error("projection_target_not_supported");
        result.text +=
            "；" + target.value("role", target.at("slot").get<std::string>()) + "：" + label;
    }
    std::sort(result.dependencies.begin(), result.dependencies.end());
    result.dependencies.erase(std::unique(result.dependencies.begin(), result.dependencies.end()),
                              result.dependencies.end());
    return result;
}
std::pair<std::string, std::string> embedding_registration(Connection &db,
                                                           embedding::Encoder &models) {
    const auto profile = models.profile_id();
    if (profile.empty())
        throw RequestError(503, "embedding_not_configured");
    auto row = q(db,
                 "SELECT "
                 "p.space_id,s.model_artifact_sha256,s.dimension,p.context_limit,s.pooling,s."
                 "normalization,s.distance_metric "
                 "FROM embedding_profile p JOIN embedding_space s ON s.space_id=p.space_id WHERE "
                 "p.profile_id=?1",
                 {profile});
    if (!row.step())
        throw RequestError(503, "embedding_profile_not_configured");
    const auto hash = models.embedding_hash();
    if (row.column_text(1) != hash || row.column_integer(2) != models.dimensions() ||
        row.column_integer(3) != models.context_size() || row.column_text(4) != "mean" ||
        row.column_text(5) != "L2" || row.column_text(6) != "cosine")
        throw RequestError(503, "embedding_profile_mismatch");
    return {profile, *row.column_text(0)};
}
} // namespace

void MemoryService::Impl::embed_memory(const std::string &owner, const std::string &memory,
                                       const std::string &operation) {
    auto detail = repository.get_memory(owner, memory);
    const auto self = repository.get_store(owner).at("self_entity_id").get<std::string>();
    Connection registration{path};
    const auto [profile, space] = embedding_registration(registration, models);
    (void)space;
    for (const auto &component : detail.at("components")) {
        if (component.contains("entity_id"))
            continue;
        const auto cid = component.at("component_id").get<std::string>();
        const auto revision = component.at("component_revision").get<std::int64_t>();
        const auto projection = project_component(component, detail, self);
        const auto prefix =
            str(q(registration, "SELECT document_prefix FROM embedding_profile WHERE profile_id=?1",
                  {profile}));
        Json deps = Json::array();
        for (const auto &[dep, ver] : projection.dependencies)
            deps.push_back({dep, ver});
        const auto digest = support::sha256(profile + deps.dump());
        {
            auto current =
                q(registration,
                  "SELECT 1 FROM component_embedding WHERE owner_id=?1 AND component_id=?2 "
                  "AND component_revision=?3 AND profile_id=?4 AND dependency_digest=?5 AND "
                  "valid_to_seq IS NULL",
                  {owner, cid, revision, profile, digest});
            if (current.step())
                continue;
        }
        const auto encoded = models.embed(projection.text, prefix);
        Connection db{path};
        db.begin();
        if (num(q(db,
                  "SELECT count(*) FROM component_revision WHERE owner_id=?1 AND component_id=?2 "
                  "AND component_revision=?3 AND valid_to_seq IS NULL",
                  {owner, cid, revision})) != 1)
            throw std::runtime_error("embedding_source_changed");
        for (const auto &[dep, ver] : projection.dependencies)
            if (num(q(db,
                      "SELECT count(*) FROM component_revision WHERE owner_id=?1 AND "
                      "component_id=?2 AND component_revision=?3 AND valid_to_seq IS NULL",
                      {owner, dep, ver})) != 1)
                throw std::runtime_error("embedding_dependency_changed");
        auto existing = q(db,
                          "SELECT embedding_id FROM component_embedding WHERE owner_id=?1 AND "
                          "component_id=?2 AND component_revision=?3 AND profile_id=?4 AND "
                          "dependency_digest=?5 AND valid_to_seq IS NULL",
                          {owner, cid, revision, profile, digest});
        if (existing.step()) {
            db.rollback();
            continue;
        }
        const auto seq = begin_change(db, owner, operation + "/" + cid, "embed_component");
        run(db,
            "UPDATE component_embedding SET valid_to_seq=?5 WHERE owner_id=?1 AND component_id=?2 "
            "AND component_revision=?3 AND profile_id=?4 AND valid_to_seq IS NULL",
            {owner, cid, revision, profile, seq});
        const auto input =
                       material(db, owner, encoded.actual_input, "text/plain; charset=utf-8", seq),
                   eid = id(db);
        run(db,
            "INSERT INTO "
            "component_embedding(owner_id,component_id,component_revision,embedding_id,profile_id,"
            "source_snapshot_seq,input_material_id,dependency_digest,vector_bytes,created_seq) "
            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)",
            {owner, cid, revision, eid, profile, detail.at("snapshot").get<std::int64_t>(), input,
             digest, vector_blob(encoded.values), seq});
        for (const auto &[dep, ver] : projection.dependencies)
            run(db,
                "INSERT INTO "
                "embedding_dependency(owner_id,embedding_id,dependency_id,dependency_kind,"
                "component_id,component_revision,resolution_mode) "
                "VALUES(?1,?2,?3,'component',?4,?5,'resolved_identity')",
                {owner, eid, id(db), dep, ver});
        commit(db, owner);
    }
}

Json MemoryService::search(const std::string &owner, const Json &input) {
    keys(input, {"query", "limit", "entity_id", "entity_identity", "modality", "negated"});
    if (input.contains("entity_id") && input.contains("entity_identity"))
        throw RequestError(400, "entity_reference_mixed");
    if (input.contains("negated") && !input["negated"].is_boolean())
        throw RequestError(400, "boolean_required:negated");
    if (input.contains("modality")) {
        const std::set<std::string> modes{"asserted", "reported",    "planned",
                                          "imagined", "conditional", "undetermined"};
        if (!modes.contains(text(input, "modality")))
            throw RequestError(400, "modality_invalid");
    }
    const auto query = text(input, "query");
    const auto limit = input.value("limit", 12);
    if (limit < 1 || limit > 100)
        throw RequestError(400, "page_invalid");
    impl_->repository.get_store(owner);
    Connection db{impl_->path};
    const auto [profile, space] = embedding_registration(db, impl_->models);
    (void)space;
    const auto query_prefix =
        str(q(db, "SELECT query_prefix FROM embedding_profile WHERE profile_id=?1", {profile}));
    const auto document_prefix =
        str(q(db, "SELECT document_prefix FROM embedding_profile WHERE profile_id=?1", {profile}));
    Value entity_filter = nullptr;
    if (input.contains("entity_id"))
        entity_filter = text(input, "entity_id");
    if (input.contains("entity_identity")) {
        const auto &identity = input.at("entity_identity");
        keys(identity, {"namespace", "key"});
        auto entity = q(db,
                        "SELECT entity_id FROM entity WHERE owner_id=?1 AND identity_namespace=?2 "
                        "AND identity_key=?3",
                        {owner, text(identity, "namespace"), text(identity, "key")});
        if (!entity.step())
            throw RequestError(404, "entity_not_found");
        entity_filter = *entity.column_text(0);
    }
    const auto vector = impl_->models.embed(query, query_prefix);
    auto values = q(
        db,
        "SELECT e.component_id,e.component_revision,c.memory_id,CAST(m.inline_bytes AS "
        "TEXT),her_cosine(e.vector_bytes,?3) similarity,(SELECT count(*) FROM component_activation "
        "a WHERE a.owner_id=e.owner_id AND a.component_id=e.component_id AND "
        "a.component_revision=e.component_revision AND a.activation_kind='use') uses,"
        "(SELECT max(a.occurred_at) FROM component_activation a WHERE a.owner_id=e.owner_id AND "
        "a.component_id=e.component_id AND a.component_revision=e.component_revision AND "
        "a.activation_kind='use') last_used,"
        "(SELECT p.event_latest FROM temporal_projection p JOIN component_symbol s ON "
        "s.owner_id=p.owner_id "
        "AND s.component_id=p.component_id AND s.component_revision=p.component_revision WHERE "
        "p.owner_id=e.owner_id "
        "AND p.component_id=e.component_id AND p.component_revision=e.component_revision AND "
        "s.modality IN ('asserted','reported') "
        "AND p.event_latest<=date('now','localtime')) "
        "event_latest,cs.modality,cs.negated,sr.rule_key FROM "
        "component_embedding e JOIN memory_component c ON c.owner_id=e.owner_id AND "
        "c.component_id=e.component_id JOIN component_revision r ON r.owner_id=e.owner_id AND "
        "r.component_id=e.component_id AND r.component_revision=e.component_revision JOIN memory "
        "mem ON mem.owner_id=c.owner_id AND mem.memory_id=c.memory_id JOIN component_symbol cs ON "
        "cs.owner_id=e.owner_id AND cs.component_id=e.component_id AND "
        "cs.component_revision=e.component_revision JOIN semantic_rule sr ON sr.rule_id=cs.rule_id "
        "JOIN material m ON "
        "m.owner_id=e.owner_id AND m.material_id=e.input_material_id WHERE e.owner_id=?1 AND "
        "e.profile_id=?2 AND e.valid_to_seq IS NULL AND r.valid_to_seq IS NULL AND mem.retired_seq "
        "IS NULL AND (?6 IS NULL OR cs.modality=?6) AND (?7 IS NULL OR cs.negated=?7) AND (?5 IS "
        "NULL OR EXISTS(SELECT 1 FROM component_target t WHERE "
        "t.owner_id=c.owner_id AND t.component_id=c.component_id AND "
        "t.component_revision=r.component_revision AND t.entity_id=?5)) AND NOT EXISTS(SELECT 1 "
        "FROM embedding_dependency d WHERE d.owner_id=e.owner_id AND d.embedding_id=e.embedding_id "
        "AND d.resolution_mode='resolved_identity' AND NOT EXISTS(SELECT 1 FROM component_revision "
        "dr WHERE dr.owner_id=d.owner_id AND dr.component_id=d.component_id AND "
        "dr.component_revision=d.component_revision AND dr.valid_to_seq IS NULL)) ORDER BY "
        "round(similarity,2) DESC,uses DESC,event_latest DESC,last_used DESC,similarity "
        "DESC,e.component_id LIMIT ?4",
        {owner, profile, vector_blob(vector.values), std::int64_t(limit), entity_filter,
         input.contains("modality") ? Value(text(input, "modality")) : Value(nullptr),
         input.contains("negated") ? Value(std::int64_t(input["negated"].get<bool>()))
                                   : Value(nullptr)});
    Json result = Json::array();
    while (values.step()) {
        const auto cid = *values.column_text(0), mid = *values.column_text(2);
        const auto revision = values.column_integer(1);
        std::string projected = *values.column_text(3);
        const std::string &prefix = document_prefix;
        if (projected.starts_with(prefix))
            projected = projected.substr(prefix.size());
        auto evidence =
            q(db,
              "SELECT CAST(substr(m.inline_bytes,f.byte_start+1,f.byte_end-f.byte_start) AS TEXT) "
              "FROM component_evidence e JOIN material_fragment f ON f.owner_id=e.owner_id AND "
              "f.fragment_id=e.fragment_id JOIN material m ON m.owner_id=f.owner_id AND "
              "m.material_id=f.material_id WHERE e.owner_id=?1 AND e.component_id=?2 AND "
              "e.component_revision=?3 ORDER BY e.created_seq,e.evidence_id LIMIT 1",
              {owner, cid, revision});
        result.push_back(
            {{"memory_id", mid},
             {"component_id", cid},
             {"component_revision", revision},
             {"text", projected},
             {"similarity", std::stod(*values.column_text(4))},
             {"use_count", values.column_integer(5)},
             {"last_used_at",
              values.column_text(6) ? Json(values.column_integer(6)) : Json(nullptr)},
             {"event_latest", values.column_text(7) ? Json(*values.column_text(7)) : Json(nullptr)},
             {"evidence", evidence.step() ? *evidence.column_text(0) : ""},
             {"modality", values.column_text(8) ? Json(*values.column_text(8)) : Json(nullptr)},
             {"negated", values.column_integer(9) != 0},
             {"rule", *values.column_text(10)},
             {"source", "model_extracted"}});
    }
    return {{"items", result},
            {"model", vector.model_id},
            {"ranking_policy", "semantic-band-use-and-event-date-v1"},
            {"answerability", "candidates_only"}};
}

namespace {
std::optional<int> age_number(const std::string &value) {
    static const std::regex pattern(R"(^\s*([0-9]{1,4})\s*(?:周岁|岁)?\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern))
        return std::nullopt;
    const auto number = std::stoi(match[1]);
    return number;
}
std::string role_value(const Json &component, const std::string &role, const Json &detail) {
    for (const auto &target : component.at("targets"))
        if (target.value("role", std::string{}) == role ||
            target.value("slot", std::string{}) == role) {
            if (target.contains("text"))
                return target["text"].get<std::string>();
            if (target.contains("decimal"))
                return target["decimal"].get<std::string>();
            if (target.contains("entity_id"))
                for (const auto &node : detail.at("components"))
                    if (node.value("entity_id", std::string{}) ==
                            target["entity_id"].get<std::string>() &&
                        node.value("remembered_label", Json(nullptr)).is_string())
                        return node["remembered_label"].get<std::string>();
        }
    return {};
}
std::optional<std::string> actor_id(const Json &component) {
    for (const auto &target : component.at("targets"))
        if ((target.value("role", std::string{}) == "actor" ||
             target.value("slot", std::string{}) == "target") &&
            target.contains("entity_id"))
            return target["entity_id"].get<std::string>();
    return std::nullopt;
}
Json biography_value(Connection &db, const std::string &owner, const std::string &entity,
                     std::int64_t snapshot = 0) {
    if (num(q(db, "SELECT count(*) FROM entity WHERE owner_id=?1 AND entity_id=?2",
              {owner, entity})) != 1)
        throw RequestError(404, "entity_not_found");
    if (!snapshot)
        snapshot =
            num(q(db, "SELECT current_change_seq FROM subject WHERE subject_id=?1", {owner}));
    auto rows = q(
        db,
        "SELECT "
        "b.claim_id,b.kind,b.age_years,b.age_basis,b.reference_date,b.birth_date,b.component_id,b."
        "component_revision FROM biographical_claim b JOIN component_revision r ON "
        "r.owner_id=b.owner_id AND r.component_id=b.component_id AND "
        "r.component_revision=b.component_revision JOIN memory_component c ON "
        "c.owner_id=r.owner_id AND c.component_id=r.component_id JOIN memory m ON "
        "m.owner_id=c.owner_id AND m.memory_id=c.memory_id WHERE b.owner_id=?1 AND b.entity_id=?2 "
        "AND b.created_seq<=?3 AND r.valid_from_seq<=?3 AND (r.valid_to_seq IS NULL OR "
        "r.valid_to_seq>?3) "
        "AND (m.retired_seq IS NULL OR m.retired_seq>?3) ORDER BY b.created_seq,b.claim_id",
        {owner, entity, snapshot});
    std::vector<domain::DateRange> ranges;
    Json claims = Json::array(), assumptions = Json::array();
    while (rows.step()) {
        const auto kind = *rows.column_text(1);
        Json entry = {{"claim_id", *rows.column_text(0)},
                      {"kind", kind},
                      {"component_id", *rows.column_text(6)},
                      {"component_revision", rows.column_integer(7)}};
        if (kind == "birth_date") {
            entry["birth_date"] = *rows.column_text(5);
            auto date = domain::parse_calendar(*rows.column_text(5));
            if (date)
                ranges.push_back(*date);
            else
                entry["calculation_status"] = "unsupported_date";
        } else if (kind == "age") {
            const auto age = int(rows.column_integer(2));
            entry["age_years"] = age;
            entry["age_basis"] = *rows.column_text(3);
            if (auto ref = rows.column_text(4)) {
                entry["reference_date"] = *ref;
                auto date = domain::parse_calendar(*ref);
                if (date) {
                    try {
                        ranges.push_back(domain::birth_from_completed_age(age, *date));
                        if (*rows.column_text(3) == "unspecified")
                            assumptions.push_back({{"claim_id", *rows.column_text(0)},
                                                   {"code", "age_basis_assumed_completed_years"}});
                    } catch (const std::invalid_argument &) {
                        entry["calculation_status"] = "calendar_range_unsupported";
                    }
                }
            } else
                entry["calculation_status"] = "reference_date_missing";
        }
        claims.push_back(entry);
    }
    const auto estimate = domain::intersect_birth_ranges(ranges);
    Json out = {{"entity_id", entity},
                {"claims", claims},
                {"assumptions", assumptions},
                {"status", estimate.conflict ? "conflict"
                           : estimate.range  ? "estimated"
                                             : "unknown"},
                {"birth_earliest", nullptr},
                {"birth_latest", nullptr},
                {"stage_windows", Json::array()}};
    if (estimate.range) {
        out["birth_earliest"] = domain::format_date(estimate.range->earliest);
        out["birth_latest"] = domain::format_date(estimate.range->latest);
        out["precision"] = estimate.range->precision;
        for (const auto &[stage, lo, hi] : std::vector<std::tuple<std::string, int, int>>{
                 {"childhood", 0, 12}, {"adolescence", 12, 18}, {"adulthood", 18, 0}}) {
            try {
                Json window{{"stage", stage},
                            {"start_earliest", domain::format_date(domain::birthday_at(
                                                   estimate.range->earliest, lo))},
                            {"start_latest",
                             domain::format_date(domain::birthday_at(estimate.range->latest, lo))},
                            {"end_earliest", nullptr},
                            {"end_latest", nullptr}};
                if (hi) {
                    window["end_earliest"] = domain::format_date(
                        domain::birthday_at(estimate.range->earliest, hi) - std::chrono::days(1));
                    window["end_latest"] = domain::format_date(
                        domain::birthday_at(estimate.range->latest, hi) - std::chrono::days(1));
                }
                out["stage_windows"].push_back(window);
            } catch (const std::invalid_argument &) {
                out["assumptions"].push_back({{"code", "stage_calendar_range_unsupported"}});
            }
        }
        out["stage_policy"] = "display-ages-0-11-12-17-18plus-v1";
        out["birthday_policy"] = "gregorian-march1-for-feb29-v1";
    }
    return out;
}
} // namespace

void MemoryService::Impl::annotate_life(const std::string &owner, const std::string &memory,
                                        const std::optional<std::string> &authored) {
    auto detail = repository.get_memory(owner, memory);
    Connection db{path};
    db.begin();
    auto applied = q(db, "SELECT 1 FROM change_set WHERE owner_id=?1 AND operation_key=?2",
                     {owner, "life/" + memory});
    if (applied.step()) {
        db.rollback();
        return;
    }
    const auto seq = begin_change(db, owner, "life/" + memory, "annotate_life");
    for (const auto &component : detail.at("components")) {
        if (!component.contains("rule"))
            continue;
        const auto cid = component.at("component_id").get<std::string>();
        const auto revision = component.at("component_revision").get<std::int64_t>();
        auto predicate = component.at("rule").get<std::string>();
        if (predicate.starts_with("surface/"))
            predicate = predicate.substr(8);
        const auto value = role_value(component, "value", detail),
                   object = role_value(component, "object", detail),
                   temporal = role_value(component, "time", detail);
        auto date =
            temporal.empty()
                ? std::optional<domain::DateRange>{}
                : domain::resolve_time(temporal,
                                       authored ? domain::parse_calendar(*authored) : std::nullopt);
        std::string date_basis =
            temporal.empty() ? "not_provided"
            : date           ? (domain::parse_calendar(temporal) ? "reported_calendar"
                                                                 : "relative_to_source_date")
                             : "unresolved";
        const auto actor = actor_id(component);
        std::string kind, basis, reference, birth, stage;
        int age = -1;
        if (actor && !component.value("negated", false) &&
            (component.value("modality", Json(nullptr)) == "asserted" ||
             component.value("modality", Json(nullptr)) == "reported")) {
            if (predicate == "年龄" || predicate == "年满" || predicate == "岁数") {
                if (auto number = age_number(!value.empty() ? value : object)) {
                    kind = "age";
                    age = *number;
                    basis = (!value.empty() ? value : object).find("周岁") != std::string::npos
                                ? "completed_years"
                                : "unspecified";
                    if (date)
                        reference = domain::range_label(*date);
                    else if (temporal.empty() && authored) {
                        reference = *authored;
                        date = domain::parse_calendar(*authored);
                        date_basis = "age_reference";
                    }
                }
            } else if (predicate == "出生日期" || predicate == "出生于" || predicate == "生日") {
                if (auto parsed = domain::parse_calendar(!value.empty() ? value : object)) {
                    kind = "birth_date";
                    birth = domain::range_label(*parsed);
                    date = parsed;
                    date_basis = "reported_birth";
                }
            } else if (predicate == "人生阶段" &&
                       (value == "童年" || value == "青少年" || value == "成年")) {
                kind = "reported_stage";
                stage = value == "童年"     ? "childhood"
                        : value == "青少年" ? "adolescence"
                                            : "adulthood";
            }
            if (!kind.empty())
                run(db,
                    "INSERT INTO "
                    "biographical_claim(owner_id,claim_id,entity_id,kind,age_years,age_basis,"
                    "reference_date,birth_date,reported_stage,component_id,component_revision,"
                    "created_seq) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)",
                    {owner, id(db), *actor, kind,
                     age < 0 ? Value(nullptr) : Value(std::int64_t(age)),
                     basis.empty() ? Value(nullptr) : Value(basis),
                     reference.empty() ? Value(nullptr) : Value(reference),
                     birth.empty() ? Value(nullptr) : Value(birth),
                     stage.empty() ? Value(nullptr) : Value(stage), cid, revision, seq});
        }
        Value acq = nullptr;
        if (!component.at("evidence").empty())
            acq = component["evidence"][0]["acquisition_id"].get<std::string>();
        run(db, "INSERT INTO temporal_projection VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,'calendar-v1')",
            {owner, cid, revision, temporal.empty() ? Value(nullptr) : Value(temporal),
             date ? Value(domain::format_date(date->earliest)) : Value(nullptr),
             date ? Value(domain::format_date(date->latest)) : Value(nullptr),
             date ? Value(date->precision) : Value(nullptr), date_basis, acq});
    }
    commit(db, owner);
}

Json MemoryService::biography(const std::string &owner, const std::string &entity) const {
    impl_->repository.get_store(owner);
    Connection db{impl_->path};
    const auto target =
        entity.empty()
            ? str(q(db, "SELECT self_entity_id FROM subject WHERE subject_id=?1", {owner}))
            : entity;
    return biography_value(db, owner, target);
}

Json MemoryService::add_age_claim(const std::string &owner, const Json &input) {
    keys(input, {"operation_key", "age_years", "as_of", "age_basis", "birth_date"});
    const auto op = text(input, "operation_key");
    const bool birth = input.contains("birth_date");
    if (birth &&
        (input.contains("age_years") || input.contains("as_of") || input.contains("age_basis")))
        throw RequestError(400, "biography_claim_kind_conflict");
    std::string statement, date;
    std::int64_t age = 0;
    std::string basis = "completed_years";
    if (birth) {
        date = text(input, "birth_date");
        if (!domain::parse_calendar(date))
            throw RequestError(400, "date_invalid");
        statement = "本人提供的出生日期：" + date;
    } else {
        if (!input.contains("age_years") || !input["age_years"].is_number_integer())
            throw RequestError(400, "age_required");
        age = input["age_years"].get<std::int64_t>();
        if (age < 0 || age > 9998)
            throw RequestError(400, "age_invalid");
        date = text(input, "as_of");
        if (!domain::parse_calendar(date))
            throw RequestError(400, "date_invalid");
        basis = input.value("age_basis", std::string("completed_years"));
        if (basis != "completed_years" && basis != "unspecified")
            throw RequestError(400, "age_basis_invalid");
        statement = "本人在 " + date + " 报告年龄 " + std::to_string(age) +
                    (basis == "completed_years" ? " 周岁。" : " 岁（口径未说明）。");
    }
    const auto predicate = birth ? "出生日期" : "年龄";
    impl_->ensure_surface_rule(predicate);
    const auto self = impl_->repository.get_store(owner).at("self_entity_id").get<std::string>();
    Json value = birth ? Json(date)
                       : Json(std::to_string(age) + (basis == "completed_years" ? "周岁" : "岁"));
    auto result = impl_->repository.write_memory(
        owner,
        {{"operation_key", op},
         {"source",
          {{"text", statement},
           {"namespace", "biography_form"},
           {"key", op},
           {"speaker_entity_id", self}}},
         {"entities", Json::array()},
         {"bindings", Json::array({{{"ref", "b"}, {"scope", "applicability"}}})},
         {"components",
          Json::array(
              {{{"ref", "claim"},
                {"binding", "b"},
                {"kind", "relation"},
                {"rule", std::string("surface/") + predicate},
                {"modality", "asserted"},
                {"negated", false},
                {"roles",
                 Json::array(
                     {{{"slot", "role"}, {"role", "actor"}, {"target", {{"entity", "self"}}}},
                      {{"slot", "argument"}, {"role", "value"}, {"target", value}},
                      {{"slot", "argument"}, {"role", "time"}, {"target", date}}})},
                {"evidence", Json::array({{{"quote", statement}, {"byte_start", 0}}})}}})}});
    impl_->annotate_life(owner, result.at("memory_id"), std::nullopt);
    return biography(owner, self);
}

Json MemoryService::timeline(const std::string &owner, std::int64_t offset,
                             std::int64_t limit) const {
    if (offset < 0 || limit < 1 || limit > 100)
        throw RequestError(400, "page_invalid");
    const auto self = impl_->repository.get_store(owner).at("self_entity_id").get<std::string>();
    Connection db{impl_->path};
    const auto snapshot =
        num(q(db, "SELECT current_change_seq FROM subject WHERE subject_id=?1", {owner}));
    const auto bio = biography_value(db, owner, self, snapshot);
    std::optional<domain::DateRange> birth;
    if (bio.at("status") == "estimated") {
        const auto lo = domain::parse_calendar(bio.at("birth_earliest").get<std::string>()),
                   hi = domain::parse_calendar(bio.at("birth_latest").get<std::string>());
        if (lo && hi)
            birth = domain::DateRange{lo->earliest, hi->latest, "range"};
    }
    auto rows =
        q(db,
          "SELECT m.memory_id,min(p.event_earliest),max(p.event_latest),json_group_array(DISTINCT "
          "p.basis) FILTER(WHERE p.basis IS NOT NULL) FROM memory m LEFT JOIN "
          "memory_component c ON c.owner_id=m.owner_id AND c.memory_id=m.memory_id LEFT JOIN "
          "component_revision r ON r.owner_id=c.owner_id AND r.component_id=c.component_id AND "
          "r.valid_from_seq<=?4 AND (r.valid_to_seq IS NULL OR r.valid_to_seq>?4) LEFT JOIN "
          "temporal_projection p ON p.owner_id=r.owner_id AND "
          "p.component_id=r.component_id AND p.component_revision=r.component_revision WHERE "
          "m.owner_id=?1 AND m.created_seq<=?4 AND (m.retired_seq IS NULL OR m.retired_seq>?4) "
          "GROUP BY m.memory_id ORDER BY "
          "min(p.event_earliest) IS NULL,min(p.event_earliest),m.created_seq,m.memory_id LIMIT ?2 "
          "OFFSET ?3",
          {owner, limit, offset, snapshot});
    Json entries = Json::array();
    while (rows.step()) {
        const auto memory = *rows.column_text(0);
        const auto detail = impl_->repository.get_memory(owner, memory, snapshot);
        Json entry = {
            {"memory_id", memory},       {"label", memory},         {"event_date", nullptr},
            {"date_precision", nullptr}, {"stage", "unknown"},      {"age_min", nullptr},
            {"age_max", nullptr},        {"date_basis", "unknown"}, {"evidence", ""}};
        std::optional<domain::DateRange> dates;
        if (rows.column_text(1) && rows.column_text(2)) {
            const auto lo = domain::parse_calendar(*rows.column_text(1)),
                       hi = domain::parse_calendar(*rows.column_text(2));
            if (lo && hi)
                dates = domain::DateRange{lo->earliest, hi->latest,
                                          lo->earliest == hi->latest ? "day" : "range"};
        }
        const auto bases = Json::parse(rows.column_text(3).value_or("[]"));
        entry["date_bases"] = bases;
        entry["date_basis"] =
            bases.size() == 1 ? bases[0] : Json(bases.empty() ? "unknown" : "mixed");
        bool age_basis_unspecified = false;
        entry["date_assumptions"] = Json::array();
        bool self_involved = false;
        for (const auto &c : detail.at("components")) {
            if (!c.contains("rule"))
                continue;
            if (entry["label"] == memory) {
                auto label = c.at("rule").get<std::string>();
                entry["label"] = label.starts_with("surface/") ? label.substr(8) : label;
            }
            for (const auto &target : c.at("targets"))
                if (target.value("entity_id", std::string{}) == self &&
                    target.value("role", std::string{}) != "reporter")
                    self_involved = true;
            if (entry["evidence"] == "" && !c.at("evidence").empty())
                entry["evidence"] = c["evidence"][0]["quote"];
            auto claim =
                q(db,
                  "SELECT kind,age_years,reported_stage,age_basis FROM biographical_claim WHERE "
                  "owner_id=?1 AND entity_id=?2 AND component_id=?3 AND "
                  "component_revision=?4 AND created_seq<=?5 ORDER BY created_seq DESC LIMIT 1",
                  {owner, self, c.at("component_id").get<std::string>(),
                   c.at("component_revision").get<std::int64_t>(), snapshot});
            if (claim.step()) {
                if (claim.column_text(0) == "reported_stage")
                    entry["stage"] = *claim.column_text(2);
                else if (claim.column_text(0) == "event_age" || claim.column_text(0) == "age") {
                    const int age = int(claim.column_integer(1));
                    age_basis_unspecified =
                        age_basis_unspecified || claim.column_text(3) == "unspecified";
                    entry["age_min"] = entry["age_min"].is_null()
                                           ? age
                                           : std::min(age, entry["age_min"].get<int>());
                    entry["age_max"] = entry["age_max"].is_null()
                                           ? age
                                           : std::max(age, entry["age_max"].get<int>());
                    entry["stage"] = domain::life_stage(
                        {entry["age_min"].get<int>(), entry["age_max"].get<int>()});
                    if (!dates)
                        entry["date_basis"] = "reported_age";
                }
            }
        }
        if (!dates && birth && self_involved) {
            try {
                if (!entry["age_min"].is_null()) {
                    dates = domain::DateRange{
                        domain::birthday_at(birth->earliest, entry["age_min"].get<int>()),
                        domain::birthday_at(birth->latest, entry["age_max"].get<int>() + 1) -
                            std::chrono::days(1),
                        "range"};
                    entry["date_basis"] = "reported_event_age_and_birth";
                    if (age_basis_unspecified)
                        entry["date_assumptions"].push_back(
                            "event_age_basis_assumed_completed_years");
                } else if (entry["stage"] == "childhood" || entry["stage"] == "adolescence") {
                    const int first = entry["stage"] == "childhood" ? 0 : 12,
                              last = entry["stage"] == "childhood" ? 12 : 18;
                    dates = domain::DateRange{
                        domain::birthday_at(birth->earliest, first),
                        domain::birthday_at(birth->latest, last) - std::chrono::days(1), "range"};
                    entry["date_basis"] = "reported_stage_and_birth";
                }
            } catch (const std::invalid_argument &) {
                entry["date_basis"] = "calendar_range_unsupported";
            }
        }
        if (dates) {
            entry["event_date"] = domain::range_label(*dates);
            entry["date_precision"] = dates->precision;
            if (birth && self_involved && entry["age_min"].is_null() &&
                entry["stage"] == "unknown") {
                const auto age = domain::age_at(*birth, *dates);
                entry["age_min"] = age.minimum;
                entry["age_max"] = age.maximum;
                entry["stage"] = domain::life_stage(age);
            }
        }
        entry["subject_involved"] = self_involved;
        entries.push_back(entry);
    }
    const auto total = num(q(db,
                             "SELECT count(*) FROM memory WHERE owner_id=?1 AND created_seq<=?2 "
                             "AND (retired_seq IS NULL OR retired_seq>?2)",
                             {owner, snapshot}));
    return {{"items", entries},
            {"total", total},
            {"offset", offset},
            {"limit", limit},
            {"has_more", offset + std::int64_t(entries.size()) < total},
            {"biography", bio},
            {"snapshot", snapshot}};
}

Json MemoryService::personality(const std::string &owner) const {
    impl_->repository.get_store(owner);
    Connection db{impl_->path};
    auto head =
        q(db,
          "SELECT revision,generated_at,model_id,source_snapshot_seq,scope_complete FROM "
          "personality_revision WHERE owner_id=?1 AND is_sealed=1 ORDER BY revision DESC LIMIT 1",
          {owner});
    if (!head.step())
        return {{"revision", 0},
                {"claims", Json::array()},
                {"core_memories", Json::array()},
                {"status", "not_generated"}};
    const auto revision = head.column_integer(0);
    Json result = {{"revision", revision},
                   {"generated_at", head.column_integer(1)},
                   {"model", *head.column_text(2)},
                   {"snapshot", head.column_integer(3)},
                   {"claims", Json::array()},
                   {"core_memories", Json::array()},
                   {"status", head.column_integer(4) ? "available" : "partial"}};
    auto items = q(db,
                   "SELECT item_id,kind,title,statement,status,event_quote,meaning_quote FROM "
                   "personality_item WHERE "
                   "owner_id=?1 AND revision=?2 ORDER BY item_id",
                   {owner, revision});
    while (items.step()) {
        const auto item = *items.column_text(0);
        Json refs = Json::array(), details = Json::array();
        auto evidence =
            q(db,
              "SELECT e.component_id,e.component_revision,c.memory_id,r.valid_to_seq,m.retired_seq "
              "FROM personality_evidence e JOIN memory_component c ON c.owner_id=e.owner_id AND "
              "c.component_id=e.component_id JOIN component_revision r ON r.owner_id=e.owner_id "
              "AND r.component_id=e.component_id AND r.component_revision=e.component_revision "
              "JOIN memory m ON m.owner_id=c.owner_id AND m.memory_id=c.memory_id WHERE "
              "e.owner_id=?1 AND e.revision=?2 AND e.item_id=?3",
              {owner, revision, item});
        while (evidence.step()) {
            refs.push_back(*evidence.column_text(0));
            details.push_back({{"component_id", *evidence.column_text(0)},
                               {"component_revision", evidence.column_integer(1)},
                               {"memory_id", *evidence.column_text(2)}});
            if (evidence.column_text(3) || evidence.column_text(4))
                result["status"] = "stale_evidence";
        }
        if (items.column_text(1) == "trait")
            result["claims"].push_back({{"claim_id", item},
                                        {"title", *items.column_text(2)},
                                        {"statement", *items.column_text(3)},
                                        {"status", *items.column_text(4)},
                                        {"evidence_ids", refs},
                                        {"evidence", details}});
        else if (!details.empty())
            result["core_memories"].push_back({{"memory_id", details[0]["memory_id"]},
                                               {"title", *items.column_text(2)},
                                               {"reason", *items.column_text(3)},
                                               {"event_quote", items.column_text(5).value_or("")},
                                               {"meaning_quote", items.column_text(6).value_or("")},
                                               {"evidence", details},
                                               {"snapshot", head.column_integer(3)},
                                               {"status", *items.column_text(4)}});
    }
    return result;
}

} // namespace her_memeries::service
