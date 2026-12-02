#pragma once
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace her_memeries::models {
struct Embedding {
    std::vector<float> values;
    std::string actual_input;
    std::string model_id;
    std::string model_hash;
    int dimensions = 0;
};

/**
 * 复用已配置的 Elya 本地运行时；分别序列化聊天与向量请求，不发送到远程提供商。
 * 提示词与输出 Schema 由调用方从数据库加载，本层只适配模型协议。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class Gateway {
  public:
    Gateway(const std::filesystem::path &settings, const std::filesystem::path &resources,
            const std::filesystem::path &runtime_directory);
    ~Gateway();
    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;
    nlohmann::json status() const;
    nlohmann::json chat(const std::string &system, const std::string &user,
                        const nlohmann::json &schema, int max_tokens, bool enable_thinking,
                        int reasoning_budget);
    Embedding embed(const std::string &input, const std::string &prefix);
    std::string embedding_model() const;
    std::string chat_model() const;
    std::string embedding_hash();
    std::string chat_hash();
    int dimensions() const;
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace her_memeries::models
