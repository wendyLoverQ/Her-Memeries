#pragma once
#include "models/gateway.hpp"
#include "storage/repository.hpp"
#include <memory>
#include <string>

namespace her_memeries::service {
/**
 * 在 C++ 后端执行持久作业、模型转换及来源校验；前端只读取状态和操作结果。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class MemoryService {
  public:
    MemoryService(std::string database_path, models::Gateway &models);
    ~MemoryService();
    MemoryService(const MemoryService &) = delete;
    MemoryService &operator=(const MemoryService &) = delete;
    storage::Json ingest(const std::string &owner, const storage::Json &input);
    storage::Json reflect(const std::string &owner, const storage::Json &input);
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
