#pragma once
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace her_memeries::embedding {
struct Embedding {
    std::vector<float> values;
    std::string actual_input;
    std::string model_id;
    std::string model_hash;
    int dimensions = 0;
};

/**
 * 按独立配置加载本地向量资源；与调用方应用无关，不提供聊天或文本生成功能。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class Encoder {
  public:
    Encoder(const std::filesystem::path &config_path,
            const std::filesystem::path &runtime_directory);
    ~Encoder();
    Encoder(const Encoder &) = delete;
    Encoder &operator=(const Encoder &) = delete;
    nlohmann::json status() const;
    Embedding embed(const std::string &input, const std::string &prefix);
    std::string embedding_model() const;
    std::string embedding_hash();
    std::string profile_id() const;
    int context_size() const;
    int dimensions() const;
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace her_memeries::embedding
