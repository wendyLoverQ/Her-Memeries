#pragma once

#include <sqlite3.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace her_memeries::database {
struct WriteContext;

using Value =
    std::variant<std::nullptr_t, std::string, std::int64_t, double, std::vector<std::byte>>;

/**
 * 表示数据库文件、连接、查询或事务失败，不将错误转换为成功。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
class DatabaseError : public std::runtime_error {
  public:
    explicit DatabaseError(std::string message, int sqlite_code = 0)
        : std::runtime_error(std::move(message)), sqlite_code(sqlite_code) {}
    int sqlite_code;
};

/**
 * 逐行读取预编译语句，持有连接直到语句释放；读完后不会自动重新执行。
 * 同一连接及其语句不允许多个线程同时使用。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
class Statement {
  public:
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;
    Statement(Statement &&) noexcept = default;
    Statement &operator=(Statement &&other) noexcept;

    [[nodiscard]] bool step();
    [[nodiscard]] int column_count() const;
    [[nodiscard]] std::optional<std::string> column_text(int column) const;
    [[nodiscard]] std::int64_t column_integer(int column) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> column_blob(int column) const;

  private:
    friend class Connection;
    enum class State { prepared, row, done, failed };

    Statement(std::shared_ptr<sqlite3> connection, sqlite3_stmt *statement,
              std::shared_ptr<WriteContext> writer);
    static void finalize(sqlite3_stmt *statement) noexcept;

    std::shared_ptr<sqlite3> connection_;
    std::shared_ptr<WriteContext> writer_;
    std::unique_lock<std::recursive_mutex> write_lock_;
    std::unique_ptr<sqlite3_stmt, decltype(&finalize)> statement_;
    State state_ = State::prepared;
};

/**
 * 打开已有 SQLite 文件，配置外键与 FULL 同步；普通连接不创建数据库。
 * 同一实例不允许多个线程同时使用，关闭连接时未提交事务由 SQLite 回滚。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
class Connection {
  public:
    explicit Connection(const std::string &database_path);

    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    Connection(Connection &&) noexcept = default;
    Connection &operator=(Connection &&) noexcept = default;

    /**
     * 预编译单条 SQL；按 ?1、?2 绑定文本，nullopt 表示 SQL NULL。
     * 参数数量必须匹配；语句逐行读取，不缓存全部结果。
     * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
     */
    [[nodiscard]] Statement prepare(const std::string &sql,
                                    std::span<const std::optional<std::string>> parameters = {});

    /**
     * 按实际类型绑定文本、整数、有限实数、二进制及 NULL，不通过文本代替 BLOB。
     * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
     */
    [[nodiscard]] Statement prepare_values(const std::string &sql,
                                           std::span<const Value> parameters = {});
    void execute_values(const std::string &sql, std::span<const Value> parameters = {});

    /**
     * 执行编译进程序的可信 Schema 文本；不得接受外部请求提供的 SQL。
     * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
     */
    void execute_schema(const std::string &sql);

    /**
     * 执行不返回行的单条 SQL；查询及 RETURNING 使用 prepare()。
     * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
     */
    void execute(const std::string &sql,
                 std::span<const std::optional<std::string>> parameters = {});

    /**
     * 使用 BEGIN IMMEDIATE 显式控制写事务；提交或回滚时要求事务处于活动状态。
     * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
     */
    void begin();
    void commit();
    void rollback();

  private:
    friend void initialize_database(const std::string &database_path);
    Connection(const std::string &database_path, bool create);

    std::shared_ptr<WriteContext> writer_;
    std::shared_ptr<sqlite3> connection_;
};

/**
 * 仅在服务启动时创建缺失的父目录与数据库文件，启用 WAL；已有文件只检查。
 * 不覆盖、重建或转换已有数据库，不创建业务表。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
void initialize_database(const std::string &database_path);

/**
 * 打开已有文件，检查 WAL 并实际读取 SQLite Schema；不创建或修复文件。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
void check_database(const std::string &database_path);

} // namespace her_memeries::database
