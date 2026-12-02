#pragma once
#include <filesystem>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace her_memeries::support {
/** 持有数据库进程锁，确保作业恢复与迁移只有一个执行进程。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
class ProcessLock {
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int handle_ = -1;
#endif
  public:
    explicit ProcessLock(const std::filesystem::path &database) {
        const auto file = database.string() + ".process.lock";
#ifdef _WIN32
        handle_ = CreateFileA(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            throw std::runtime_error("database_process_lock_unavailable");
#else
        handle_ = ::open(file.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (handle_ < 0)
            throw std::runtime_error("database_process_lock_unavailable");
        if (flock(handle_, LOCK_EX | LOCK_NB) != 0) {
            close(handle_);
            handle_ = -1;
            throw std::runtime_error("database_already_in_use");
        }
#endif
    }
    ~ProcessLock() {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
#else
        if (handle_ >= 0)
            close(handle_);
#endif
    }
    ProcessLock(const ProcessLock &) = delete;
    ProcessLock &operator=(const ProcessLock &) = delete;
};
} // namespace her_memeries::support
