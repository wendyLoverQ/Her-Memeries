#include "support/crypto.hpp"
#include <array>
#include <fstream>
#include <memory>
#include <openssl/evp.h>
#include <stdexcept>
#include <vector>
namespace her_memeries::support {
namespace {
std::string finish(EVP_MD_CTX *ctx) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> bytes{};
    unsigned int size = 0;
    if (EVP_DigestFinal_ex(ctx, bytes.data(), &size) != 1 || size != 32)
        throw std::runtime_error("sha256_failed");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (unsigned int i = 0; i < size; ++i) {
        result += hex[bytes[i] >> 4];
        result += hex[bytes[i] & 15];
    }
    return result;
}
std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context() {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), &EVP_MD_CTX_free};
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("sha256_failed");
    return ctx;
}
} // namespace
std::string sha256(std::string_view value) {
    auto ctx = context();
    if (EVP_DigestUpdate(ctx.get(), value.data(), value.size()) != 1)
        throw std::runtime_error("sha256_failed");
    return finish(ctx.get());
}
std::string sha256_file(const std::filesystem::path &path) {
    auto ctx = context();
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("model_file_unreadable");
    std::vector<char> block(1024 * 1024);
    while (input) {
        input.read(block.data(), block.size());
        if (input.gcount() > 0 && EVP_DigestUpdate(ctx.get(), block.data(),
                                                   static_cast<std::size_t>(input.gcount())) != 1)
            throw std::runtime_error("sha256_failed");
    }
    if (!input.eof())
        throw std::runtime_error("model_file_read_failed");
    return finish(ctx.get());
}
} // namespace her_memeries::support
