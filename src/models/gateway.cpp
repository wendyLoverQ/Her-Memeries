#include "models/gateway.hpp"
#include "support/crypto.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <httplib.h>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace her_memeries::models {
namespace {
using Json = nlohmann::json;
using namespace std::chrono_literals;
std::string replace(std::string value, const std::string &key, const std::string &replacement) {
    std::size_t at = 0;
    while ((at = value.find(key, at)) != std::string::npos) {
        value.replace(at, key.size(), replacement);
        at += replacement.size();
    }
    return value;
}
struct Process {
#ifdef _WIN32
    HANDLE handle = nullptr;
#else
    pid_t pid = -1;
#endif
    bool alive() {
#ifdef _WIN32
        return handle && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
#else
        if (pid <= 0)
            return false;
        int status = 0;
        const auto result = waitpid(pid, &status, WNOHANG);
        if (result == 0)
            return true;
        pid = -1;
        return false;
#endif
    }
    void start(const std::vector<std::string> &args, const std::filesystem::path &log_path) {
        stop();
#ifdef _WIN32
        auto quote = [](const std::wstring &value) {
            std::wstring out = L"\"";
            std::size_t slashes = 0;
            for (auto ch : value) {
                if (ch == L'\\') {
                    ++slashes;
                    continue;
                }
                if (ch == L'\"')
                    out.append(slashes * 2 + 1, L'\\');
                else
                    out.append(slashes, L'\\');
                slashes = 0;
                out += ch;
            }
            out.append(slashes * 2, L'\\');
            return out + L"\"";
        };
        std::wstring command;
        for (const auto &arg : args) {
            if (!command.empty())
                command += L' ';
            command += quote(std::filesystem::path(arg).wstring());
        }
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE log = CreateFileW(log_path.wstring().c_str(), FILE_APPEND_DATA,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE)
            throw std::runtime_error("model_log_open_failed");
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = log;
        startup.hStdError = log;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION info{};
        const BOOL ok = CreateProcessW(
            std::filesystem::path(args[0]).wstring().c_str(), command.data(), nullptr, nullptr,
            TRUE, CREATE_NO_WINDOW, nullptr,
            std::filesystem::path(args[0]).parent_path().wstring().c_str(), &startup, &info);
        CloseHandle(log);
        if (!ok)
            throw std::runtime_error("model_process_start_failed");
        CloseHandle(info.hThread);
        handle = info.hProcess;
#else
        const int log = open(log_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (log < 0)
            throw std::runtime_error("model_log_open_failed");
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
#if defined(__APPLE__)
        posix_spawn_file_actions_addchdir(&actions,
                                          std::filesystem::path(args[0]).parent_path().c_str());
#elif defined(__linux__)
        posix_spawn_file_actions_addchdir_np(&actions,
                                             std::filesystem::path(args[0]).parent_path().c_str());
#endif
        posix_spawn_file_actions_adddup2(&actions, log, STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, log, STDERR_FILENO);
        posix_spawn_file_actions_addclose(&actions, log);
        std::vector<char *> values;
        for (const auto &arg : args)
            values.push_back(const_cast<char *>(arg.c_str()));
        values.push_back(nullptr);
        const auto code =
            posix_spawn(&pid, args[0].c_str(), &actions, nullptr, values.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(log);
        if (code != 0) {
            pid = -1;
            throw std::runtime_error("model_process_start_failed");
        }
#endif
    }
    void stop() {
#ifdef _WIN32
        if (handle) {
            if (alive()) {
                TerminateProcess(handle, 1);
                WaitForSingleObject(handle, 5000);
            }
            CloseHandle(handle);
            handle = nullptr;
        }
#else
        if (pid > 0) {
            kill(pid, SIGTERM);
            for (int i = 0; i < 50; ++i) {
                int status = 0;
                const auto result = waitpid(pid, &status, WNOHANG);
                if (result == pid || result < 0) {
                    pid = -1;
                    return;
                }
                std::this_thread::sleep_for(100ms);
            }
            kill(pid, SIGKILL);
            int status = 0;
            waitpid(pid, &status, 0);
            pid = -1;
        }
#endif
    }
    ~Process() { stop(); }
};
struct Runtime {
    std::string name;
    std::filesystem::path executable, model, log;
    bool embedding = false, configured = false;
    int context = 8192, threads = 2, dimension = 0, port = 0;
    std::string hash;
    std::mutex gate;
    Process process;
    std::atomic<int> state{0};
    Json request(const std::string &path, const Json &body, int timeout = 180) {
        httplib::Client client("127.0.0.1", port);
        client.set_connection_timeout(5);
        client.set_read_timeout(timeout);
        client.set_write_timeout(30);
        auto response = client.Post(path, body.dump(), "application/json");
        if (!response)
            throw std::runtime_error("model_connection_failed");
        if (response->status != 200)
            throw std::runtime_error("model_http_error:" + std::to_string(response->status) + ":" +
                                     response->body.substr(0, 600));
        return Json::parse(response->body);
    }
    void start() {
        if (!configured)
            throw std::runtime_error("model_not_configured");
        if (process.alive())
            return;
        state = 1;
        try {
            if (!std::filesystem::is_regular_file(executable) ||
                !std::filesystem::is_regular_file(model))
                throw std::runtime_error("model_resource_missing");
            if (hash.empty())
                hash = support::sha256_file(model);
            {
                httplib::Server probe;
                port = probe.bind_to_any_port("127.0.0.1");
                probe.stop();
                if (port <= 0)
                    throw std::runtime_error("model_port_unavailable");
            }
            std::vector<std::string> args{executable.string(),
                                          "--model",
                                          model.string(),
                                          "--alias",
                                          name,
                                          "--host",
                                          "127.0.0.1",
                                          "--port",
                                          std::to_string(port),
                                          "--ctx-size",
                                          std::to_string(context),
                                          "--parallel",
                                          "1",
                                          "--sleep-idle-seconds",
                                          "120",
                                          "--no-context-shift"};
            if (embedding)
                args.insert(args.end(),
                            {"--threads", std::to_string(threads), "--n-gpu-layers", "0",
                             "--embedding", "--pooling", "mean", "--embd-normalize", "2"});
            else
                args.insert(args.end(), {"--n-gpu-layers", "all", "--flash-attn", "auto",
                                         "--reasoning-budget", "2048"});
            process.start(args, log);
            const auto end = std::chrono::steady_clock::now() + 180s;
            while (std::chrono::steady_clock::now() < end) {
                if (!process.alive())
                    throw std::runtime_error("model_process_exited");
                httplib::Client health("127.0.0.1", port);
                health.set_connection_timeout(1);
                health.set_read_timeout(2);
                auto result = health.Get("/health");
                if (result && result->status == 200) {
                    state = 2;
                    return;
                }
                std::this_thread::sleep_for(200ms);
            }
            throw std::runtime_error("model_startup_timeout");
        } catch (...) {
            state = 3;
            process.stop();
            throw;
        }
    }
};
std::filesystem::path resolved(const std::string &input, const std::filesystem::path &resources) {
#ifdef _WIN32
    const std::string target = "win32-x64", executable = "llama-server.exe";
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
    const std::string target = "darwin-arm64", executable = "llama-server";
#else
    const std::string target = "darwin-x64", executable = "llama-server";
#endif
#else
    const std::string target = "linux-x64", executable = "llama-server";
#endif
    auto path = std::filesystem::path(
        replace(replace(replace(input, "%ELYA_RESOURCE_ROOT%", resources.string()),
                        "%ELYA_LOCAL_AI_RUNTIME_TARGET%", target),
                "%ELYA_LOCAL_AI_EXECUTABLE%", executable));
    if (!path.is_absolute() || path.string().find('%') != std::string::npos)
        throw std::runtime_error("model_path_invalid");
    return path;
}
} // namespace
struct Gateway::Impl {
    Runtime chat, embedding;
};
Gateway::Gateway(const std::filesystem::path &settings, const std::filesystem::path &resources,
                 const std::filesystem::path &runtime_directory)
    : impl_(std::make_unique<Impl>()) {
    impl_->chat.name = "Qwen 3.5 9B";
    impl_->embedding.name = "EmbeddingGemma 300M";
    if (settings.empty() && resources.empty())
        return;
    if (!settings.is_absolute() || !resources.is_absolute() || !runtime_directory.is_absolute())
        throw std::runtime_error("model_configuration_path_invalid");
    std::ifstream file(settings);
    if (!file)
        throw std::runtime_error("model_settings_unreadable");
    Json root;
    file >> root;
    const auto &e = root.at("Elya"), &chat = e.at("LocalLlm"), &emb = e.at("MemoryEmbedding");
    const auto &models = chat.at("Models");
    auto selected = std::find_if(models.begin(), models.end(),
                                 [](const auto &m) { return m.at("ModelId") == "qwen-3.5-9b"; });
    if (selected == models.end())
        throw std::runtime_error("elya_chat_model_not_found");
    std::filesystem::create_directories(runtime_directory);
    impl_->chat.executable = resolved(chat.at("RuntimePath"), resources);
    impl_->chat.model = resolved(selected->at("ModelPath"), resources);
    impl_->chat.name = selected->at("ProviderModelId");
    impl_->chat.log = runtime_directory / "chat-model.log";
    impl_->chat.configured = true;
    impl_->embedding.executable = resolved(emb.at("RuntimePath"), resources);
    impl_->embedding.model = resolved(emb.at("ModelPath"), resources);
    impl_->embedding.name = emb.at("ModelId");
    impl_->embedding.log = runtime_directory / "embedding-model.log";
    impl_->embedding.context = emb.at("ContextSize");
    impl_->embedding.dimension = emb.at("Dimensions");
    impl_->embedding.threads = emb.at("Threads");
    impl_->embedding.embedding = true;
    impl_->embedding.configured = true;
}
Gateway::~Gateway() = default;
Json Gateway::status() const {
    auto status = [](const Runtime &r) {
        const char *states[] = {"not_started", "loading", "ready", "error"};
        return Json{
            {"configured", r.configured}, {"name", r.name}, {"state", states[r.state.load()]}};
    };
    return {{"extraction", status(impl_->chat)}, {"embedding", status(impl_->embedding)}};
}
Json Gateway::chat(const std::string &system, const std::string &user, const Json &schema,
                   int max_tokens, bool enable_thinking, int reasoning_budget) {
    auto &r = impl_->chat;
    std::lock_guard lock(r.gate);
    r.start();
    if (max_tokens <= 0 || max_tokens >= r.context || reasoning_budget < 0 ||
        reasoning_budget >= max_tokens)
        throw std::runtime_error("model_token_budget_invalid");
    const Json messages = Json::array(
        {{{"role", "system"}, {"content", system}}, {{"role", "user"}, {"content", user}}});
    const auto formatted = r.request(
        "/apply-template",
        {{"messages", messages}, {"chat_template_kwargs", {{"enable_thinking", enable_thinking}}}});
    const auto tokens = r.request("/tokenize", {{"content", formatted.at("prompt")},
                                                {"add_special", true},
                                                {"parse_special", true}})
                            .at("tokens")
                            .size();
    if (tokens + static_cast<std::size_t>(max_tokens) + 32 > static_cast<std::size_t>(r.context))
        throw std::runtime_error("model_context_exceeded");
    auto output = r.request("/v1/chat/completions",
                            {{"model", r.name},
                             {"messages", messages},
                             {"temperature", 0},
                             {"max_tokens", max_tokens},
                             {"reasoning_budget_tokens", reasoning_budget},
                             {"stream", false},
                             {"chat_template_kwargs", {{"enable_thinking", enable_thinking}}},
                             {"response_format", {{"type", "json_object"}, {"schema", schema}}}},
                            240);
    const auto &choice = output.at("choices").at(0);
    if (choice.at("finish_reason") != "stop")
        throw std::runtime_error("model_generation_incomplete");
    return Json::parse(choice.at("message").at("content").get<std::string>());
}
Embedding Gateway::embed(const std::string &input, const std::string &prefix) {
    auto &r = impl_->embedding;
    std::lock_guard lock(r.gate);
    r.start();
    const auto actual = prefix + input;
    const auto tokens =
        r.request("/tokenize",
                  {{"content", actual}, {"add_special", true}, {"parse_special", false}})
            .at("tokens")
            .size();
    if (tokens > static_cast<std::size_t>(r.context))
        throw std::runtime_error("embedding_context_exceeded");
    auto response = r.request("/v1/embeddings", {{"model", r.name}, {"input", actual}});
    const auto &data = response.at("data");
    if (data.size() != 1)
        throw std::runtime_error("embedding_count_invalid");
    auto values = data.at(0).at("embedding").get<std::vector<float>>();
    if (values.size() != static_cast<std::size_t>(r.dimension) ||
        !std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("embedding_values_invalid");
    double norm = 0;
    for (auto v : values)
        norm += static_cast<double>(v) * v;
    if (std::abs(std::sqrt(norm) - 1) > 0.001)
        throw std::runtime_error("embedding_normalization_invalid");
    return {std::move(values), actual, r.name, r.hash, r.dimension};
}
std::string Gateway::embedding_model() const { return impl_->embedding.name; }
std::string Gateway::chat_model() const { return impl_->chat.name; }
std::string Gateway::embedding_hash() {
    auto &r = impl_->embedding;
    std::lock_guard lock(r.gate);
    r.start();
    return r.hash;
}
std::string Gateway::chat_hash() {
    auto &r = impl_->chat;
    std::lock_guard lock(r.gate);
    r.start();
    return r.hash;
}
int Gateway::dimensions() const { return impl_->embedding.dimension; }
void Gateway::stop() {
    std::scoped_lock lock(impl_->chat.gate, impl_->embedding.gate);
    impl_->chat.process.stop();
    impl_->embedding.process.stop();
}
} // namespace her_memeries::models
