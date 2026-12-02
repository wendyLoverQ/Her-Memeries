#pragma once
#include "embedding/encoder.hpp"
#include "storage/repository.hpp"
#include <memory>
#include <string>

namespace her_memeries::service {
/**
 * 接收调用方的结构化记忆，执行校验、持久化、确定性日期推导与本地向量索引。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class MemoryService {
  public:
    MemoryService(std::string database_path, embedding::Encoder &models);
    ~MemoryService();
    MemoryService(const MemoryService &) = delete;
    MemoryService &operator=(const MemoryService &) = delete;
    storage::Json write_memory(const std::string &owner, const storage::Json &input);
    storage::Json reindex(const std::string &owner, const std::string &memory,
                          const storage::Json &request);
    storage::Json jobs(const std::string &owner, std::int64_t offset, std::int64_t limit) const;
    storage::Json job(const std::string &owner, const std::string &id) const;
    storage::Json search(const std::string &owner, const storage::Json &input);
    storage::Json timeline(const std::string &owner, std::int64_t offset, std::int64_t limit) const;
    storage::Json personality(const std::string &owner) const;
    storage::Json add_age_claim(const std::string &owner, const storage::Json &input);
    storage::Json biography(const std::string &owner, const std::string &entity) const;
    bool healthy() const;
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace her_memeries::service
