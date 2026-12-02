#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace her_memeries::storage {

using Json = nlohmann::json;

class RequestError : public std::runtime_error {
  public:
    RequestError(int status, std::string code)
        : std::runtime_error(std::move(code)), status(status) {}
    int status;
};

/**
 * 记忆数据入口；验证领域输入后事务写入，负责所有者隔离、版本与真实分页。
 * 首阶段不执行 LLM 提取、向量召回或未经定义的强化公式。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class Repository {
  public:
    explicit Repository(std::string database_path);
    void initialize_schema() const;
    void migrate_schema() const;
    void check_schema(bool integrity = false) const;
    Json get_extraction_prompt(std::int64_t version) const;
    Json create_store(const Json &request) const;
    Json list_stores(std::int64_t offset, std::int64_t limit) const;
    Json get_store(const std::string &owner) const;
    Json register_rule(const Json &request) const;
    Json write_memory(const std::string &owner, const Json &request,
                      bool enqueue_index = false) const;
    Json queue_index(const std::string &owner, const std::string &memory,
                     const Json &request) const;
    Json get_memory(const std::string &owner, const std::string &memory,
                    std::int64_t snapshot = 0) const;
    Json list_memories(const std::string &owner, std::int64_t offset, std::int64_t limit,
                       std::int64_t snapshot = 0) const;
    Json retire_memory(const std::string &owner, const std::string &memory,
                       const Json &request) const;
    Json record_use(const std::string &owner, const Json &request) const;
    Json get_material(const std::string &owner, const std::string &material) const;
    Json graph(const std::string &owner, const std::string &memory,
               std::int64_t snapshot = 0) const;

  private:
    std::string path_;
};

} // namespace her_memeries::storage
