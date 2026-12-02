#include "service/memory_service.hpp"
#include "database/sqlite.hpp"
#include "domain/lifespan.hpp"
#include "service/schema_validation.hpp"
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
std::string render_prompt(const std::string &source,
                          const std::map<std::string, std::string> &variables) {
    std::string result;
    std::size_t start = 0;
    while (true) {
        const auto open = source.find("{{", start);
        if (open == std::string::npos) {
            result += source.substr(start);
            break;
        }
        result += source.substr(start, open - start);
        const auto close = source.find("}}", open + 2);
        if (close == std::string::npos)
            throw std::runtime_error("prompt_template_invalid");
        const auto key = source.substr(open + 2, close - open - 2);
        auto value = variables.find(key);
        if (value == variables.end())
            throw std::runtime_error("prompt_variable_missing");
        result += value->second;
        start = close + 2;
    }
    return result;
}

struct Span {
    std::string key, text;
    std::size_t start = 0;
    bool question = false;
};
std::vector<Span> spans(const std::string &source) {
    std::vector<Span> out;
    std::size_t start = 0;
    int counter = 0;
    for (std::size_t at = 0; at < source.size();) {
        std::size_t delimiter = 0;
        for (const auto &mark : {std::string("。"), std::string("！"), std::string("？"),
                                 std::string("?"), std::string("!"), std::string("\n")})
            if (source.compare(at, mark.size(), mark) == 0) {
                delimiter = mark.size();
                break;
            }
        if (!delimiter) {
            ++at;
            continue;
        }
        auto end = at + delimiter;
        std::size_t begin = start;
        while (begin < end && std::isspace(static_cast<unsigned char>(source[begin])))
            ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(source[end - 1])))
            --end;
        if (end > begin) {
            auto value = source.substr(begin, end - begin);
            bool question = value.ends_with("？") || value.ends_with("?") ||
                            value.ends_with("吗。") || value.ends_with("呢。") ||
                            value.ends_with("吗") || value.ends_with("呢");
            out.push_back({"s" + std::to_string(++counter), value, begin, question});
        }
        at += delimiter;
        start = at;
    }
    if (start < source.size()) {
        while (start < source.size() && std::isspace(static_cast<unsigned char>(source[start])))
            ++start;
        if (start < source.size())
            out.push_back({"s" + std::to_string(++counter), source.substr(start), start, false});
    }
    return out;
}
struct Prompt {
    std::string key;
    std::int64_t version;
    std::string system, user;
    Json schema;
    int max_tokens;
    bool enable_thinking;
    int reasoning_budget;
};
Prompt prompt(Connection &db, const std::string &key) {
    auto row = q(db,
                 "SELECT "
                 "Version,SystemPrompt,UserPrompt,OutputSchemaJson,MaxOutputTokens,EnableThinking,"
                 "ReasoningBudget "
                 "FROM "
                 "Prompt WHERE SourceKey=?1 ORDER BY Version DESC LIMIT 1",
                 {key});
    if (!row.step())
        throw RequestError(503, "model_prompt_not_configured");
    const bool thinking = row.column_integer(5) != 0;
    if (thinking && !row.column_text(6))
        throw RequestError(503, "model_reasoning_budget_missing");
    return {key,
            row.column_integer(0),
            *row.column_text(1),
            *row.column_text(2),
            Json::parse(*row.column_text(3)),
            int(row.column_integer(4)),
            thinking,
            thinking ? int(row.column_integer(6)) : 0};
}
Json job_row(Statement &r) {
    Json value = {{"job_id", *r.column_text(0)},       {"kind", *r.column_text(1)},
                  {"status", *r.column_text(2)},       {"phase", *r.column_text(3)},
                  {"created_at", r.column_integer(4)}, {"done_count", r.column_integer(5)},
                  {"total_count", r.column_integer(6)}};
    value["error_code"] = r.column_text(7) ? Json(*r.column_text(7)) : Json(nullptr);
    value["error_detail"] = r.column_text(8) ? Json(*r.column_text(8)) : Json(nullptr);
    value["source_actor_entity_id"] = r.column_text(10) ? Json(*r.column_text(10)) : Json(nullptr);
    if (auto result = r.column_text(9)) {
        value["result"] = Json::parse(*result);
        if (value["result"].contains("memory_ids") && !value["result"]["memory_ids"].empty())
            value["memory_id"] = value["result"]["memory_ids"][0];
    }
    return value;
}
const std::string job_columns = "job_id,kind,status,phase,created_at,done_count,total_count,error_"
                                "code,error_detail,result_json,source_actor_entity_id";
} // namespace

struct MemoryService::Impl {
    std::string path;
    storage::Repository repository;
    models::Gateway &models;
    Connection anchor;
    std::mutex mutex;
    std::condition_variable_any wake;
    std::jthread worker;
    std::atomic<bool> healthy{true};
    Impl(std::string p, models::Gateway &m)
        : path(std::move(p)), repository(path), models(m), anchor(path) {
        Connection &db = anchor;
        run(db,
            "UPDATE processing_job SET "
            "status='failed',error_code='processing_interrupted',error_detail='The previous "
            "process ended before completing this job.',updated_at=?1 WHERE status='running'",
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
    Json call(const Prompt &p, const std::map<std::string, std::string> &variables) {
        const auto user = render_prompt(p.user, variables);
        auto result = models.chat(p.system, user, p.schema, p.max_tokens, p.enable_thinking,
                                  p.reasoning_budget);
        validate_schema(p.schema, result);
        return result;
    }
    void loop(std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::string owner, job, kind;
            try {
                {
                    Connection db{path};
                    bool has_queued = false;
                    {
                        auto available =
                            q(db, "SELECT 1 FROM processing_job WHERE status='queued' LIMIT 1");
                        has_queued = available.step();
                    }
                    if (!has_queued) {
                        std::unique_lock lock(mutex);
                        wake.wait_for(lock, stop, 1s, [] { return false; });
                        continue;
                    }
                    db.begin();
                    auto row = q(db, "SELECT owner_id,job_id,kind FROM processing_job WHERE "
                                     "status='queued' ORDER BY created_at,job_id LIMIT 1");
                    if (row.step()) {
                        const auto claimed_owner = *row.column_text(0),
                                   claimed_job = *row.column_text(1),
                                   claimed_kind = *row.column_text(2);
                        run(db,
                            "UPDATE processing_job SET "
                            "status='running',phase='preparing',updated_at=?3 WHERE owner_id=?1 "
                            "AND job_id=?2 AND status='queued'",
                            {claimed_owner, claimed_job, now()});
                        db.commit();
                        owner = claimed_owner;
                        job = claimed_job;
                        kind = claimed_kind;
                    } else
                        db.rollback();
                }
                if (job.empty()) {
                    std::unique_lock lock(mutex);
                    wake.wait_for(lock, stop, 1s, [] { return false; });
                    continue;
                }
                const auto result =
                    kind == "ingest" ? process_ingest(owner, job) : process_reflect(owner, job);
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
            throw std::runtime_error("predicate_invalid");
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
    Json process_ingest(const std::string &owner, const std::string &job) {
        std::string mid, source, speaker, author;
        std::optional<std::string> authored;
        Prompt normalizer, framer, verifier;
        {
            Connection read{path};
            auto row =
                q(read,
                  "SELECT "
                  "j.input_material_id,m.inline_bytes,j.source_actor_entity_id,j.source_author,j."
                  "authored_on FROM processing_job j JOIN material m ON m.owner_id=j.owner_id AND "
                  "m.material_id=j.input_material_id WHERE j.owner_id=?1 AND j.job_id=?2",
                  {owner, job});
            if (!row.step())
                throw std::runtime_error("job_source_missing");
            mid = *row.column_text(0);
            source = *row.column_text(1);
            speaker = *row.column_text(2);
            author = row.column_text(3).value_or("");
            authored = row.column_text(4);
            normalizer = prompt(read, "memory.identify");
            framer = prompt(read, "memory.structure");
            verifier = prompt(read, "memory.verify");
        }
        std::vector<Span> all = spans(source);
        std::map<std::string, Span> available;
        std::string rendered;
        Json unresolved = Json::array();
        for (const auto &span : all) {
            if (span.question) {
                unresolved.push_back({{"evidence_id", span.key},
                                      {"reason", "question_not_asserted"},
                                      {"text", span.text}});
                continue;
            }
            available.emplace(span.key, span);
            rendered += '[' + span.key + "] " + span.text + '\n';
        }
        if (rendered.empty())
            return {
                {"memory_ids", Json::array()}, {"unresolved", unresolved}, {"material_id", mid}};
        update(owner, job, "identifying", 0, 0);
        auto notes = call(normalizer, {{"source_lines", rendered}});
        {
            Connection db{path};
            run(db,
                "UPDATE processing_job SET "
                "prompt_key=?3,prompt_version=?4,model_id=?5,model_hash=?6 WHERE owner_id=?1 AND "
                "job_id=?2",
                {owner, job, normalizer.key, normalizer.version, models.chat_model(),
                 models.chat_hash()});
        }
        const auto &memories = notes.at("memories");
        Json memory_ids = Json::array(), runs = Json::array();
        std::int64_t done = 0;
        for (const auto &key : notes.at("unresolved_ids")) {
            const auto k = key.get<std::string>();
            if (!available.contains(k))
                throw std::runtime_error("model_evidence_invalid");
            unresolved.push_back({{"evidence_id", k},
                                  {"reason", "model_unresolved"},
                                  {"text", available.at(k).text}});
        }
        std::set<std::string> covered;
        for (const auto &note : memories)
            for (const auto &ref : note.at("evidence_ids"))
                covered.insert(ref.get<std::string>());
        for (const auto &ref : notes.at("unresolved_ids"))
            covered.insert(ref.get<std::string>());
        for (const auto &[key, span] : available)
            if (!covered.contains(key))
                unresolved.push_back({{"evidence_id", key},
                                      {"reason", "model_span_not_accounted_for"},
                                      {"text", span.text}});
        std::string acquisition;
        {
            Connection db{path};
            db.begin();
            auto seq = begin_change(db, owner, "job/" + job + "/acquisition", "acquire_source");
            acquisition = id(db);
            run(db,
                "INSERT INTO "
                "acquisition(owner_id,acquisition_id,material_id,source_actor_entity_id,source_"
                "namespace,external_key,created_seq,authored_on) "
                "VALUES(?1,?2,?3,?4,'ingest_job',?5,?6,?7)",
                {owner, acquisition, mid, speaker, job, seq,
                 authored ? Value(*authored) : Value(nullptr)});
            commit(db, owner);
        }
        for (const auto &note : memories) {
            ++done;
            update(owner, job, "structuring", done - 1, std::int64_t(memories.size()));
            const auto statement = text(note, "statement");
            Json evidence = Json::array();
            std::string original;
            for (const auto &ref : note.at("evidence_ids")) {
                const auto k = ref.get<std::string>();
                if (!available.contains(k))
                    throw std::runtime_error("model_evidence_invalid");
                const auto &span = available.at(k);
                evidence.push_back({{"quote", span.text}, {"byte_start", span.start}});
                original += span.text + '\n';
            }
            if (evidence.empty())
                throw std::runtime_error("model_evidence_required");
            try {
                auto parsed = call(framer, {{"statement", statement}, {"evidence", original}});
                runs.push_back({{"statement", statement},
                                {"structured", parsed},
                                {"prompt_key", framer.key},
                                {"prompt_version", framer.version}});
                Json candidates = parsed.at("frames");
                for (std::size_t i = 0; i < candidates.size(); ++i)
                    candidates[i]["frame_id"] = "f" + std::to_string(i + 1);
                Json verified{{"checks", Json::array()}};
                for (std::size_t i = 0; i < candidates.size(); ++i) {
                    update(owner, job, "verifying", std::int64_t(i),
                           std::int64_t(candidates.size()));
                    const auto part =
                        call(verifier, {{"evidence", original},
                                        {"frames", Json::array({candidates[i]}).dump()}});
                    for (const auto &check : part.at("checks"))
                        verified["checks"].push_back(check);
                }
                runs.back()["verification"] = {{"prompt_key", verifier.key},
                                               {"prompt_version", verifier.version},
                                               {"result", verified}};
                std::map<std::string, Json> checked;
                for (const auto &check : verified.at("checks")) {
                    const auto key = text(check, "frame_id");
                    if (!checked.emplace(key, check).second)
                        throw std::runtime_error("model_verification_duplicate");
                }
                if (checked.size() != candidates.size())
                    throw std::runtime_error("model_verification_incomplete");
                Json accepted = Json::array();
                for (const auto &frame : candidates) {
                    const auto key = frame.at("frame_id").get<std::string>();
                    if (!checked.contains(key))
                        throw std::runtime_error("model_verification_reference_invalid");
                    const auto &check = checked.at(key);
                    if (check.at("verdict") == "supported")
                        accepted.push_back(frame);
                    else
                        unresolved.push_back(
                            {{"statement", statement},
                             {"frame", frame},
                             {"reason",
                              "model_semantics_" + check.at("verdict").get<std::string>()},
                             {"evidence_ids", note.at("evidence_ids")}});
                }
                parsed["frames"] = accepted;
                for (auto &frame : parsed.at("frames")) {
                    Json roles = Json::array();
                    for (const auto &name :
                         {"actor", "object", "recipient", "sender", "reporter", "place"})
                        if (frame.contains(name) && !frame.at(name).is_null())
                            roles.push_back({{"role", name},
                                             {"kind", frame.at(name).at("kind")},
                                             {"value", frame.at(name).at("value")}});
                    for (const auto &name : {"value", "time"})
                        if (frame.contains(name) && !frame.at(name).is_null())
                            roles.push_back(
                                {{"role", name}, {"kind", "text"}, {"value", frame.at(name)}});
                    frame["roles"] = roles;
                }
                Json entities = Json::array({{{"ref", "source_author"}, {"entity_id", speaker}}});
                if (author != "@self" && !author.empty())
                    entities[0]["name"] = author;
                std::map<std::pair<std::string, std::string>, std::string> local_entities;
                Json components = Json::array(), bindings = Json::array();
                int index = 0;
                for (const auto &frame : parsed.at("frames")) {
                    const auto predicate = text(frame, "predicate");
                    if (predicate == "认为" || predicate == "评价") {
                        const bool has_value =
                            std::any_of(frame.at("roles").begin(), frame.at("roles").end(),
                                        [](const auto &r) { return r.at("role") == "value"; });
                        if (!has_value)
                            throw std::runtime_error("model_evaluation_value_missing");
                    }
                    if (predicate == "收到" || predicate == "购买" || predicate == "赠送") {
                        const bool has_object =
                            std::any_of(frame.at("roles").begin(), frame.at("roles").end(),
                                        [](const auto &r) { return r.at("role") == "object"; });
                        if (!has_object)
                            throw std::runtime_error("model_action_object_missing");
                    }
                    if (predicate == "年龄" || predicate == "年满" || predicate == "岁数") {
                        const bool has_age = std::any_of(
                            frame.at("roles").begin(), frame.at("roles").end(), [](const auto &r) {
                                return r.at("role") == "value" || r.at("role") == "object";
                            });
                        if (!has_age)
                            throw std::runtime_error("model_age_value_missing");
                    }
                    ensure_surface_rule(predicate);
                    const auto ref = "f" + std::to_string(++index);
                    bindings.push_back(
                        {{"ref", ref}, {"scope", "applicability"}, {"description", statement}});
                    Json roles = Json::array();
                    bool actor = false;
                    for (const auto &role : frame.at("roles")) {
                        const auto name = text(role, "role"), kind = text(role, "kind"),
                                   value = text(role, "value");
                        if (name == "actor")
                            actor = true;
                        const bool literal = name == "time" || name == "value";
                        Json target;
                        if (literal)
                            target = value;
                        else if (kind == "unknown")
                            target = nullptr;
                        else if (value == "@source_author")
                            target = {{"entity", "source_author"}};
                        else {
                            if (kind == "person" && original.find(value) == std::string::npos)
                                throw std::runtime_error("model_entity_not_grounded");
                            const auto key = std::make_pair(kind, value);
                            auto found = local_entities.find(key);
                            if (found == local_entities.end()) {
                                const auto eid = "e" + std::to_string(local_entities.size() + 1);
                                local_entities.emplace(key, eid);
                                entities.push_back({{"ref", eid}, {"kind", kind}, {"name", value}});
                                found = local_entities.find(key);
                            }
                            target = {{"entity", found->second}};
                        }
                        roles.push_back({{"slot", literal ? "argument" : "role"},
                                         {"role", name},
                                         {"target", target}});
                    }
                    if (!actor)
                        throw std::runtime_error("model_actor_missing");
                    components.push_back({{"ref", ref},
                                          {"binding", ref},
                                          {"kind", "relation"},
                                          {"rule", "surface/" + predicate},
                                          {"rule_version", 1},
                                          {"modality", frame.at("modality")},
                                          {"negated", frame.at("negated")},
                                          {"roles", roles},
                                          {"evidence", evidence}});
                }
                if (components.empty())
                    throw std::runtime_error("model_structure_empty");
                auto stored = repository.write_memory(
                    owner, {{"operation_key", "job/" + job + "/memory/" + std::to_string(done)},
                            {"source", {{"acquisition_id", acquisition}}},
                            {"entities", entities},
                            {"bindings", bindings},
                            {"components", components}});
                const auto memory = stored.at("memory_id").get<std::string>();
                memory_ids.push_back(memory);
                annotate_life(owner, memory, authored);
                update(owner, job, "embedding", done - 1, std::int64_t(memories.size()));
                embed_memory(owner, memory, "job/" + job + "/vectors/" + std::to_string(done));
            } catch (const std::exception &error) {
                unresolved.push_back({{"statement", statement},
                                      {"reason", std::string(error.what()).substr(0, 500)},
                                      {"evidence_ids", note.at("evidence_ids")}});
            }
            {
                Connection db{path};
                run(db,
                    "UPDATE processing_job SET "
                    "result_json=?3,done_count=?4,total_count=?5,updated_at=?6 WHERE owner_id=?1 "
                    "AND job_id=?2",
                    {owner, job,
                     Json{{"memory_ids", memory_ids},
                          {"unresolved", unresolved},
                          {"model_runs", runs}}
                         .dump(),
                     done, std::int64_t(memories.size()), now()});
            }
        }
        return {{"memory_ids", memory_ids},
                {"unresolved", unresolved},
                {"model_runs", runs},
                {"material_id", mid}};
    }
    void embed_memory(const std::string &, const std::string &, const std::string &);
    void annotate_life(const std::string &, const std::string &,
                       const std::optional<std::string> &);
    Json process_reflect(const std::string &, const std::string &);
};

MemoryService::MemoryService(std::string path, models::Gateway &models)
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
Json MemoryService::ingest(const std::string &owner, const Json &input) {
    if (!healthy())
        throw RequestError(503, "worker_unavailable");
    keys(input,
         {"operation_key", "text", "source_author", "authored_on", "source_actor_entity_id"});
    const auto operation = text(input, "operation_key"), source = text(input, "text"),
               author = text(input, "source_author");
    if (!impl_->models.status().at("extraction").at("configured").get<bool>())
        throw RequestError(503, "model_not_configured");
    Value authored = nullptr;
    if (input.contains("authored_on") && !input["authored_on"].is_null()) {
        const auto d = text(input, "authored_on");
        auto parsed = domain::parse_calendar(d);
        if (!parsed || parsed->precision != "day")
            throw RequestError(400, "date_invalid");
        authored = d;
    }
    Connection db{impl_->path};
    db.begin();
    const auto hash = support::sha256(input.dump());
    auto existing =
        q(db,
          "SELECT job_id,request_sha256 FROM processing_job WHERE owner_id=?1 AND operation_key=?2",
          {owner, operation});
    if (existing.step()) {
        if (existing.column_text(1) != hash)
            throw RequestError(409, "operation_key_conflict");
        return job(owner, *existing.column_text(0));
    }
    const auto jobid = id(db);
    auto seq = begin_change(db, owner, "job/" + operation + "/input", "ingest_input");
    const auto mid = material(db, owner, source, "text/plain; charset=utf-8", seq);
    const auto self = str(q(db, "SELECT self_entity_id FROM subject WHERE subject_id=?1", {owner}));
    const bool known = input.contains("source_actor_entity_id");
    const auto speaker = known               ? text(input, "source_actor_entity_id")
                         : author == "@self" ? self
                                             : id(db);
    if (known) {
        if (num(q(
                db,
                "SELECT count(*) FROM entity WHERE owner_id=?1 AND entity_id=?2 AND kind='person'",
                {owner, speaker})) != 1)
            throw RequestError(404, "source_actor_not_found");
        if (author == "@self" && speaker != self)
            throw RequestError(400, "source_actor_conflict");
    } else if (author != "@self") {
        run(db,
            "INSERT INTO entity(owner_id,entity_id,kind,resolution_state,created_seq) "
            "VALUES(?1,?2,'person','local',?3)",
            {owner, speaker, seq});
    }
    const auto time = now();
    run(db,
        "INSERT INTO "
        "processing_job(owner_id,job_id,operation_key,request_sha256,kind,status,phase,input_"
        "material_id,source_actor_entity_id,source_author,authored_on,created_at,updated_at) "
        "VALUES(?1,?2,?3,?4,'ingest','queued','queued',?5,?6,?7,?8,?9,?9)",
        {owner, jobid, operation, hash, mid, speaker, author, authored, time});
    commit(db, owner);
    impl_->wake.notify_all();
    return job(owner, jobid);
}
Json MemoryService::reflect(const std::string &owner, const Json &input) {
    if (!healthy())
        throw RequestError(503, "worker_unavailable");
    keys(input, {"operation_key"});
    const auto op = text(input, "operation_key");
    if (!impl_->models.status().at("extraction").at("configured").get<bool>())
        throw RequestError(503, "model_not_configured");
    Connection db{impl_->path};
    impl_->repository.get_store(owner);
    db.begin();
    auto existing =
        q(db, "SELECT job_id,kind FROM processing_job WHERE owner_id=?1 AND operation_key=?2",
          {owner, op});
    if (existing.step()) {
        if (existing.column_text(1) != "reflect")
            throw RequestError(409, "operation_key_conflict");
        return job(owner, *existing.column_text(0));
    }
    const auto jid = id(db);
    const auto time = now();
    run(db,
        "INSERT INTO "
        "processing_job(owner_id,job_id,operation_key,request_sha256,kind,status,phase,created_at,"
        "updated_at) VALUES(?1,?2,?3,?4,'reflect','queued','queued',?5,?5)",
        {owner, jid, op, support::sha256(input.dump()), time});
    db.commit();
    impl_->wake.notify_all();
    return job(owner, jid);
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
                                                           models::Gateway &models) {
    const auto hash = models.embedding_hash();
    const auto key = "embeddinggemma/" + hash;
    auto old = q(
        db, "SELECT profile_id,space_id FROM embedding_profile WHERE profile_key=?1 AND version=1",
        {key});
    if (old.step())
        return {*old.column_text(0), *old.column_text(1)};
    throw RequestError(503, "embedding_profile_not_configured");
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
        const auto encoded = models.embed(projection.text, prefix);
        Json deps = Json::array();
        for (const auto &[dep, ver] : projection.dependencies)
            deps.push_back({dep, ver});
        const auto digest = support::sha256(profile + deps.dump());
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
    keys(input, {"query", "limit", "entity_id", "modality", "negated"});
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
        {owner, profile, vector_blob(vector.values), std::int64_t(limit),
         input.contains("entity_id") ? Value(text(input, "entity_id")) : Value(nullptr),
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

Json MemoryService::Impl::process_reflect(const std::string &owner, const std::string &job) {
    const auto self = repository.get_store(owner).at("self_entity_id").get<std::string>();
    std::int64_t snapshot;
    {
        Connection db{path};
        snapshot =
            num(q(db, "SELECT current_change_seq FROM subject WHERE subject_id=?1", {owner}));
    }
    std::int64_t processed = 0, batches = 0;
    while (true) {
        std::int64_t previous = 0, cursor = 0;
        std::string cursor_id;
        Prompt instruction;
        Json context = Json::array(), previous_items = Json::array(), bio;
        std::map<std::string, std::pair<std::string, std::string>> quote_refs;
        using Ref = std::tuple<std::string, std::int64_t, std::string>;
        std::map<std::string, Ref> refs;
        std::map<std::string, std::string> local_ids;
        std::map<std::string, std::set<std::string>> source_materials;
        bool has_more = false;
        std::int64_t next_seq = 0;
        std::string next_id;
        {
            Connection db{path};
            instruction = prompt(db, "memory.reflect");
            bio = biography_value(db, owner, self, snapshot);
            auto head =
                q(db,
                  "SELECT "
                  "revision,processed_seq,processed_component_id,prompt_key,prompt_version,source_"
                  "snapshot_seq "
                  "FROM personality_revision WHERE owner_id=?1 AND is_sealed=1 ORDER BY revision "
                  "DESC LIMIT 1",
                  {owner});
            bool rebuild = false;
            if (head.step()) {
                previous = head.column_integer(0);
                cursor = head.column_integer(1);
                cursor_id = *head.column_text(2);
                rebuild = head.column_text(3) != instruction.key ||
                          head.column_integer(4) != instruction.version;
                const auto prior_bio = biography_value(db, owner, self, head.column_integer(5));
                rebuild = rebuild || prior_bio.at("status") != bio.at("status") ||
                          prior_bio.at("birth_earliest") != bio.at("birth_earliest") ||
                          prior_bio.at("birth_latest") != bio.at("birth_latest");
                auto stale = q(db,
                               "SELECT 1 FROM personality_evidence e JOIN component_revision r "
                               "ON r.owner_id=e.owner_id AND r.component_id=e.component_id AND "
                               "r.component_revision=e.component_revision "
                               "JOIN memory_component c ON c.owner_id=r.owner_id AND "
                               "c.component_id=r.component_id "
                               "JOIN memory m ON m.owner_id=c.owner_id AND m.memory_id=c.memory_id "
                               "WHERE e.owner_id=?1 AND e.revision=?2 AND (r.valid_to_seq IS NOT "
                               "NULL OR m.retired_seq IS NOT NULL) LIMIT 1",
                               {owner, previous});
                rebuild = rebuild || stale.step();
            }
            if (rebuild) {
                cursor = 0;
                cursor_id.clear();
            }
            auto add_source = [&](const std::string &cid, std::int64_t rev,
                                  const std::string &mid) {
                const auto key = cid + ":" + std::to_string(rev);
                if (local_ids.contains(key))
                    return local_ids.at(key);
                auto detail = repository.get_memory(owner, mid, snapshot);
                auto found = std::find_if(
                    detail["components"].begin(), detail["components"].end(), [&](const auto &c) {
                        return c.at("component_id") == cid && c.at("component_revision") == rev;
                    });
                if (found == detail["components"].end())
                    throw std::runtime_error("personality_source_changed");
                auto local = "m" + std::to_string(refs.size() + 1);
                refs.emplace(local, Ref{cid, rev, mid});
                local_ids.emplace(key, local);
                Json quotes = Json::array(), indexed_quotes = Json::array();
                std::set<std::string> seen_quotes;
                for (const auto &e : found->at("evidence")) {
                    quotes.push_back(e.at("quote"));
                    source_materials[local].insert(str(
                        q(db, "SELECT sha256 FROM material WHERE owner_id=?1 AND material_id=?2",
                          {owner, e.at("material_id").get<std::string>()})));
                    for (const auto &span : spans(e.at("quote").get<std::string>()))
                        if (seen_quotes.insert(span.text).second) {
                            const auto qid =
                                local + "q" + std::to_string(indexed_quotes.size() + 1);
                            indexed_quotes.push_back({{"id", qid}, {"text", span.text}});
                            quote_refs.emplace(qid, std::make_pair(local, span.text));
                        }
                }
                context.push_back({{"id", local},
                                   {"memory", project_component(*found, detail, self).text},
                                   {"source_quotes", quotes},
                                   {"quotes", indexed_quotes},
                                   {"modality", found->at("modality")}});
                return local;
            };
            if (previous && !rebuild) {
                auto items =
                    q(db,
                      "SELECT item_id,kind,title,statement,status,event_quote,meaning_quote FROM "
                      "personality_item "
                      "WHERE owner_id=?1 AND revision=?2 ORDER BY item_id",
                      {owner, previous});
                while (items.step()) {
                    Json ids = Json::array();
                    auto ev = q(db,
                                "SELECT e.component_id,e.component_revision,c.memory_id FROM "
                                "personality_evidence e "
                                "JOIN memory_component c ON c.owner_id=e.owner_id AND "
                                "c.component_id=e.component_id "
                                "WHERE e.owner_id=?1 AND e.revision=?2 AND e.item_id=?3 ORDER BY "
                                "e.component_id",
                                {owner, previous, *items.column_text(0)});
                    while (ev.step())
                        ids.push_back(add_source(*ev.column_text(0), ev.column_integer(1),
                                                 *ev.column_text(2)));
                    Json item{{"kind", *items.column_text(1)},
                              {"title", *items.column_text(2)},
                              {"statement", *items.column_text(3)},
                              {"status", *items.column_text(4)},
                              {"evidence_ids", ids}};
                    if (items.column_text(5))
                        item["event_quote"] = *items.column_text(5);
                    if (items.column_text(6))
                        item["meaning_quote"] = *items.column_text(6);
                    previous_items.push_back(item);
                }
            }
            auto rows = q(
                db,
                "SELECT c.component_id,r.component_revision,c.memory_id,r.valid_from_seq FROM "
                "memory_component c "
                "JOIN component_revision r ON r.owner_id=c.owner_id AND "
                "r.component_id=c.component_id "
                "JOIN memory m ON m.owner_id=c.owner_id AND m.memory_id=c.memory_id "
                "WHERE c.owner_id=?1 AND r.valid_from_seq<=?3 AND (r.valid_to_seq IS NULL OR "
                "r.valid_to_seq>?3) "
                "AND (m.retired_seq IS NULL OR m.retired_seq>?3) AND c.kind IN "
                "('relation','action','state') "
                "AND (r.valid_from_seq>?4 OR (r.valid_from_seq=?4 AND c.component_id>?5)) AND "
                "EXISTS("
                "SELECT 1 FROM component_target t WHERE t.owner_id=c.owner_id AND "
                "t.component_id=c.component_id "
                "AND t.component_revision=r.component_revision AND t.entity_id=?2 "
                "AND t.slot_kind IN ('role','target') AND coalesce(t.slot_symbol,'')<>'reporter') "
                "ORDER BY r.valid_from_seq,c.component_id LIMIT 9",
                {owner, self, snapshot, cursor, cursor_id});
            int count = 0;
            while (rows.step()) {
                if (++count > 8) {
                    has_more = true;
                    break;
                }
                next_id = *rows.column_text(0);
                next_seq = rows.column_integer(3);
                add_source(next_id, rows.column_integer(1), *rows.column_text(2));
                ++processed;
            }
            if (count == 0)
                return {{"profile_updated", batches > 0},
                        {"revision", previous},
                        {"reason", previous ? "up_to_date" : "insufficient_self_evidence"},
                        {"unresolved", Json::array()}};
        }
        update(owner, job, "reflecting", processed - 1, processed + (has_more ? 1 : 0));
        auto model_context = context;
        for (auto &entry : model_context)
            entry.erase("source_quotes");
        const auto selected = call(instruction, {{"memories", model_context.dump()},
                                                 {"previous", previous_items.dump()},
                                                 {"biography", bio.dump()}});
        auto quote = [&](const Json &value) -> const std::pair<std::string, std::string> & {
            if (!value.is_string() || !quote_refs.contains(value.get<std::string>()))
                throw std::runtime_error("personality_quote_reference_invalid");
            return quote_refs.at(value.get<std::string>());
        };
        Json output{{"claims", Json::array()}, {"core_memories", Json::array()}};
        std::set<std::string> selected_statements;
        for (const auto &qid : selected.at("self_statements")) {
            const auto &[local, statement] = quote(qid);
            if (!selected_statements.insert(statement).second)
                continue;
            output["claims"].push_back({{"title", statement},
                                        {"statement", statement},
                                        {"status", "supported"},
                                        {"evidence_ids", Json::array({local})}});
        }
        for (const auto &hypothesis : selected.at("hypotheses")) {
            Json ids = Json::array();
            for (const auto &qid : hypothesis.at("quote_ids"))
                ids.push_back(quote(qid).first);
            output["claims"].push_back({{"title", text(hypothesis, "statement")},
                                        {"statement", text(hypothesis, "statement")},
                                        {"status", "hypothesis"},
                                        {"evidence_ids", ids}});
        }
        for (const auto &core : selected.at("core_memories")) {
            const auto &[event_id, event] = quote(core.at("event_quote_id"));
            const auto &[meaning_id, meaning] = quote(core.at("meaning_quote_id"));
            if (core.at("event_quote_id") == core.at("meaning_quote_id"))
                throw std::runtime_error("personality_core_distinct_quotes_required");
            bool same_source = false;
            for (const auto &material : source_materials.at(event_id))
                same_source = same_source || source_materials.at(meaning_id).contains(material);
            if (!same_source)
                throw std::runtime_error("personality_core_source_link_required");
            output["core_memories"].push_back(
                {{"title", event},
                 {"statement", meaning},
                 {"status", "supported"},
                 {"evidence_ids", Json::array({event_id, meaning_id})},
                 {"event_quote", event},
                 {"meaning_quote", meaning}});
        }
        auto validate_entry = [&](const Json &entry, bool core) {
            std::set<std::string> materials;
            bool literal = false, event_literal = false, meaning_literal = false;
            for (const auto &v : entry.at("evidence_ids")) {
                const auto local = v.get<std::string>();
                if (!refs.contains(local))
                    throw std::runtime_error("personality_evidence_invalid");
                materials.insert(source_materials.at(local).begin(),
                                 source_materials.at(local).end());
                for (const auto &c : context)
                    if (c.at("id") == local)
                        for (const auto &quote : c.at("source_quotes")) {
                            const auto source = quote.get<std::string>();
                            literal = literal ||
                                      source.find(text(entry, "statement")) != std::string::npos;
                            if (core) {
                                event_literal =
                                    event_literal ||
                                    source.find(text(entry, "event_quote")) != std::string::npos;
                                meaning_literal =
                                    meaning_literal ||
                                    source.find(text(entry, "meaning_quote")) != std::string::npos;
                            }
                        }
            }
            if (entry.at("status") == "supported" && !literal)
                throw std::runtime_error("personality_self_quote_invalid");
            if (entry.at("status") == "hypothesis" &&
                (materials.size() < 2 || !text(entry, "statement").starts_with("这些记录提示")))
                throw std::runtime_error("personality_independent_evidence_required");
            if (core && (!event_literal || !meaning_literal || entry.at("status") != "supported"))
                throw std::runtime_error("personality_core_meaning_required");
        };
        for (const auto &entry : output.at("claims"))
            validate_entry(entry, false);
        for (const auto &entry : output.at("core_memories"))
            validate_entry(entry, true);
        const auto model_hash = models.chat_hash();
        Connection db{path};
        db.begin();
        if (num(q(db,
                  "SELECT coalesce(max(revision),0) FROM personality_revision WHERE owner_id=?1",
                  {owner})) != previous)
            throw std::runtime_error("personality_revision_conflict");
        for (const auto &[local, ref] : refs) {
            (void)local;
            const auto &[cid, rev, mid] = ref;
            if (num(q(db,
                      "SELECT count(*) FROM component_revision r JOIN memory m ON "
                      "m.owner_id=r.owner_id "
                      "WHERE r.owner_id=?1 AND r.component_id=?2 AND r.component_revision=?3 AND "
                      "r.valid_to_seq IS NULL "
                      "AND m.memory_id=?4 AND m.retired_seq IS NULL",
                      {owner, cid, rev, mid})) != 1)
                throw std::runtime_error("personality_source_changed");
        }
        const auto revision = previous + 1;
        run(db,
            "INSERT INTO "
            "personality_revision(owner_id,revision,source_snapshot_seq,model_id,model_hash,prompt_"
            "key,prompt_version,"
            "generated_at,input_digest,processed_seq,processed_component_id,scope_complete) "
            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)",
            {owner, revision, snapshot, models.chat_model(), model_hash, instruction.key,
             instruction.version, now(),
             support::sha256(context.dump() + previous_items.dump() + bio.dump()), next_seq,
             next_id, std::int64_t(!has_more)});
        auto save = [&](const Json &entry, const std::string &kind) {
            const auto item = id(db);
            run(db, "INSERT INTO personality_item VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)",
                {owner, revision, item, kind, text(entry, "title"), text(entry, "statement"),
                 text(entry, "status"),
                 entry.contains("event_quote") ? Value(text(entry, "event_quote")) : Value(nullptr),
                 entry.contains("meaning_quote") ? Value(text(entry, "meaning_quote"))
                                                 : Value(nullptr)});
            std::set<std::string> unique;
            for (const auto &value : entry.at("evidence_ids")) {
                const auto local = value.get<std::string>();
                if (!unique.insert(local).second)
                    continue;
                const auto &[cid, rev, mid] = refs.at(local);
                (void)mid;
                run(db, "INSERT INTO personality_evidence VALUES(?1,?2,?3,?4,?5)",
                    {owner, revision, item, cid, rev});
            }
        };
        for (const auto &entry : output.at("claims"))
            save(entry, "trait");
        for (const auto &entry : output.at("core_memories"))
            save(entry, "core_memory");
        run(db, "UPDATE personality_revision SET is_sealed=1 WHERE owner_id=?1 AND revision=?2",
            {owner, revision});
        commit(db, owner);
        ++batches;
        run(db,
            "UPDATE processing_job SET result_json=?3,done_count=?4,total_count=?5,updated_at=?6 "
            "WHERE owner_id=?1 AND job_id=?2",
            {owner, job,
             Json{{"revision", revision}, {"processed_components", processed}, {"batches", batches}}
                 .dump(),
             processed, processed + (has_more ? 1 : 0), now()});
        if (!has_more)
            return {{"profile_updated", true},
                    {"revision", revision},
                    {"processed_components", processed},
                    {"batches", batches},
                    {"unresolved", Json::array()}};
    }
}

} // namespace her_memeries::service
