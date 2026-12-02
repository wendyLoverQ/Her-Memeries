#pragma once
#include <filesystem>
#include <string>
#include <string_view>
namespace her_memeries::support {
/** 内容校验摘要，不生成语义向量。开发 App：Codex；模型：GPT-6；模型 ID 无法确认。 */
std::string sha256(std::string_view value);
std::string sha256_file(const std::filesystem::path &path);
} // namespace her_memeries::support
