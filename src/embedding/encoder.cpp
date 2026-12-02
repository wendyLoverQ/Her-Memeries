#include "embedding/encoder.hpp"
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

namespace her_memeries::embedding {
namespace {
using Json = nlohmann::json;
using namespace std::chrono_literals;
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
    bool configured = false;
    int context = 512, threads = 2, dimension = 0, port = 0;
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
            args.insert(args.end(), {"--threads", std::to_string(threads), "--n-gpu-layers", "0",
                                     "--embedding", "--pooling", "mean", "--embd-normalize", "2"});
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
} // namespace
struct Encoder::Impl {
    Runtime embedding;
    std::string profile;
};
Encoder::Encoder(const std::filesystem::path &config_path,
                 const std::filesystem::path &runtime_directory)
    : impl_(std::make_unique<Impl>()) {
    if (config_path.empty())
        return;
    if (!config_path.is_absolute() || !runtime_directory.is_absolute())
        throw std::runtime_error("embedding_configuration_path_invalid");
    std::ifstream file(config_path);
    if (!file)
        throw std::runtime_error("embedding_configuration_unreadable");
    Json config;
    file >> config;
    const auto required_text = [&](const char *key) {
        if (!config.contains(key) || !config[key].is_string() ||
            config[key].get_ref<const std::string &>().empty())
            throw std::runtime_error("embedding_configuration_invalid");
        return config[key].get<std::string>();
    };
    auto &r = impl_->embedding;
    r.executable = required_text("runtime_path");
    r.model = required_text("model_path");
    r.name = required_text("model_id");
    impl_->profile = required_text("profile_id");
    r.context = config.at("context_size").get<int>();
    r.dimension = config.at("dimensions").get<int>();
    r.threads = config.at("threads").get<int>();
    if (!r.executable.is_absolute() || !r.model.is_absolute() || r.context <= 0 ||
        r.dimension <= 0 || r.threads <= 0)
        throw std::runtime_error("embedding_configuration_invalid");
    std::filesystem::create_directories(runtime_directory);
    r.log = runtime_directory / "embedding-model.log";
    r.configured = true;
}
Encoder::~Encoder() = default;
Json Encoder::status() const {
    auto status = [](const Runtime &r) {
        const char *states[] = {"not_started", "loading", "ready", "error"};
        return Json{
            {"configured", r.configured}, {"name", r.name}, {"state", states[r.state.load()]}};
    };
    return status(impl_->embedding);
}
Embedding Encoder::embed(const std::string &input, const std::string &prefix) {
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
std::string Encoder::embedding_model() const { return impl_->embedding.name; }
std::string Encoder::embedding_hash() {
    auto &r = impl_->embedding;
    std::lock_guard lock(r.gate);
    r.start();
    return r.hash;
}
std::string Encoder::profile_id() const { return impl_->profile; }
int Encoder::context_size() const { return impl_->embedding.context; }
int Encoder::dimensions() const { return impl_->embedding.dimension; }
void Encoder::stop() {
    std::lock_guard lock(impl_->embedding.gate);
    impl_->embedding.process.stop();
}
} // namespace her_memeries::embedding
