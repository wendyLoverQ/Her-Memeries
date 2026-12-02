#include "sqlite.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>
#include <type_traits>
#include <utility>

namespace her_memeries::database {
/** 写事务由同库进程内门闩排队；连接的未提交事务与句柄同寿命。
 * 连接与语句在同一执行线程中使用。开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
struct WriteContext {
    std::shared_ptr<std::recursive_mutex> gate;
    std::unique_lock<std::recursive_mutex> transaction;
    explicit WriteContext(std::shared_ptr<std::recursive_mutex> value)
        : gate(std::move(value)), transaction(*gate, std::defer_lock) {}
};
namespace {
std::shared_ptr<std::recursive_mutex> write_gate(const std::filesystem::path &path) {
    static std::mutex registry_mutex;
    static std::map<std::string, std::weak_ptr<std::recursive_mutex>> registry;
    std::lock_guard lock(registry_mutex);
    auto &entry = registry[std::filesystem::weakly_canonical(path).string()];
    auto gate = entry.lock();
    if (!gate) {
        gate = std::make_shared<std::recursive_mutex>();
        entry = gate;
    }
    return gate;
}

/**
 * 要求明确的绝对文件路径，禁止内存数据库、相对路径及嵌入 NUL。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
std::filesystem::path validate_database_path(const std::string &database_path) {
    const std::filesystem::path path{database_path};
    if (database_path.find('\0') != std::string::npos || !path.is_absolute() ||
        !path.has_filename() || path.filename() == "." || path.filename() == "..") {
        throw std::invalid_argument("database_path_requires_absolute_file");
    }
    return path;
}

/**
 * 验证已有文件类型与 SQLite 文件头，空文件或其他格式不作为新库初始化。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
void validate_existing_database(const std::filesystem::path &path) {
    std::error_code error;
    const auto status = std::filesystem::status(path, error);
    if (error || !std::filesystem::is_regular_file(status)) {
        throw DatabaseError("database_file_not_accessible");
    }

    std::ifstream file{path, std::ios::binary};
    std::array<char, 16> header{};
    file.read(header.data(), static_cast<std::streamsize>(header.size()));
    constexpr std::array<char, 16> expected{'S', 'Q', 'L', 'i', 't', 'e', ' ', 'f',
                                            'o', 'r', 'm', 'a', 't', ' ', '3', '\0'};
    if (!file) {
        throw DatabaseError("database_file_header_unreadable");
    }
    if (header != expected) {
        throw DatabaseError("database_file_header_invalid");
    }
}

/**
 * 释放 SQLite 句柄；析构路径不能抛异常，释放失败写入标准错误。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
void close_database(sqlite3 *connection) noexcept {
    const int result = sqlite3_close_v2(connection);
    if (result != SQLITE_OK) {
        std::cerr << "database_close_failed: " << sqlite3_errstr(result) << '\n';
    }
}

/**
 * 读取恰好一行一列的非空值，用于检查连接配置，不物化查询全集。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
std::string single_value(Connection &connection, const std::string &sql) {
    auto statement = connection.prepare(sql);
    if (statement.column_count() != 1 || !statement.step()) {
        throw DatabaseError("database_probe_result_invalid");
    }
    const auto value = statement.column_text(0);
    if (!value || statement.step()) {
        throw DatabaseError("database_probe_result_invalid");
    }
    return *value;
}

/**
 * 检查 WAL 与实际 Schema 读取，数据库异常由 SQLite 显式报告。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
void validate_database(Connection &connection) {
    if (single_value(connection, "PRAGMA journal_mode") != "wal") {
        throw DatabaseError("database_journal_mode_requires_wal");
    }
    auto statement = connection.prepare("SELECT type FROM sqlite_schema LIMIT 1");
    while (statement.step()) {
    }
}

void cosine_function(sqlite3_context *context, int argc, sqlite3_value **args) {
    if (argc != 2 || sqlite3_value_type(args[0]) != SQLITE_BLOB ||
        sqlite3_value_type(args[1]) != SQLITE_BLOB) {
        sqlite3_result_error(context, "vector_arguments_invalid", -1);
        return;
    }
    const auto bytes = sqlite3_value_bytes(args[0]);
    if (bytes <= 0 || bytes % 4 != 0 || sqlite3_value_bytes(args[1]) != bytes) {
        sqlite3_result_error(context, "vector_shape_invalid", -1);
        return;
    }
    const auto *a = static_cast<const unsigned char *>(sqlite3_value_blob(args[0]));
    const auto *b = static_cast<const unsigned char *>(sqlite3_value_blob(args[1]));
    double dot = 0, aa = 0, bb = 0;
    for (int at = 0; at < bytes; at += 4) {
        auto read = [](const unsigned char *v) {
            const std::uint32_t bits = std::uint32_t(v[0]) | (std::uint32_t(v[1]) << 8) |
                                       (std::uint32_t(v[2]) << 16) | (std::uint32_t(v[3]) << 24);
            return std::bit_cast<float>(bits);
        };
        const double x = read(a + at), y = read(b + at);
        if (!std::isfinite(x) || !std::isfinite(y)) {
            sqlite3_result_error(context, "vector_number_not_finite", -1);
            return;
        }
        dot += x * y;
        aa += x * x;
        bb += y * y;
    }
    if (aa == 0 || bb == 0) {
        sqlite3_result_error(context, "vector_norm_zero", -1);
        return;
    }
    sqlite3_result_double(context, dot / std::sqrt(aa * bb));
}

} // namespace

Statement::Statement(std::shared_ptr<sqlite3> connection, sqlite3_stmt *statement,
                     std::shared_ptr<WriteContext> writer)
    : connection_(std::move(connection)), writer_(std::move(writer)),
      write_lock_(*writer_->gate, std::defer_lock), statement_(statement, &finalize) {}

Statement &Statement::operator=(Statement &&other) noexcept {
    if (this != &other) {
        Statement previous(std::move(*this));
        connection_ = std::move(other.connection_);
        writer_ = std::move(other.writer_);
        write_lock_ = std::move(other.write_lock_);
        statement_ = std::move(other.statement_);
        state_ = other.state_;
    }
    return *this;
}

void Statement::finalize(sqlite3_stmt *statement) noexcept {
    const int result = sqlite3_finalize(statement);
    if (result != SQLITE_OK) {
        std::cerr << "database_statement_finalize_failed: " << sqlite3_errstr(result) << '\n';
    }
}

bool Statement::step() {
    if (!statement_) {
        throw DatabaseError("database_statement_not_open");
    }
    if (state_ == State::done) {
        return false;
    }
    if (state_ == State::failed) {
        throw DatabaseError("database_statement_already_failed");
    }
    if (!sqlite3_stmt_readonly(statement_.get()) && !write_lock_.owns_lock())
        write_lock_.lock();
    const int result = sqlite3_step(statement_.get());
    if (result == SQLITE_ROW) {
        state_ = State::row;
        return true;
    }
    if (result == SQLITE_DONE) {
        state_ = State::done;
        if (write_lock_.owns_lock())
            write_lock_.unlock();
        return false;
    }
    state_ = State::failed;
    throw DatabaseError(std::string{"database_query_failed: "} + sqlite3_errmsg(connection_.get()),
                        result);
}

int Statement::column_count() const {
    if (!statement_) {
        throw DatabaseError("database_statement_not_open");
    }
    return sqlite3_column_count(statement_.get());
}

std::optional<std::string> Statement::column_text(int column) const {
    if (state_ != State::row || column < 0 || column >= column_count()) {
        throw DatabaseError("database_column_not_available");
    }
    if (sqlite3_column_type(statement_.get(), column) == SQLITE_NULL) {
        return std::nullopt;
    }
    const auto *value = sqlite3_column_text(statement_.get(), column);
    if (value == nullptr) {
        throw DatabaseError("database_column_conversion_failed");
    }
    const int length = sqlite3_column_bytes(statement_.get(), column);
    return std::string{reinterpret_cast<const char *>(value), static_cast<std::size_t>(length)};
}

std::int64_t Statement::column_integer(int column) const {
    if (state_ != State::row || column < 0 || column >= column_count() ||
        sqlite3_column_type(statement_.get(), column) != SQLITE_INTEGER) {
        throw DatabaseError("database_integer_column_invalid");
    }
    return sqlite3_column_int64(statement_.get(), column);
}

std::optional<std::vector<std::byte>> Statement::column_blob(int column) const {
    if (state_ != State::row || column < 0 || column >= column_count()) {
        throw DatabaseError("database_column_not_available");
    }
    if (sqlite3_column_type(statement_.get(), column) == SQLITE_NULL)
        return std::nullopt;
    if (sqlite3_column_type(statement_.get(), column) != SQLITE_BLOB) {
        throw DatabaseError("database_blob_column_invalid");
    }
    const int length = sqlite3_column_bytes(statement_.get(), column);
    if (length == 0)
        return std::vector<std::byte>{};
    const auto *data =
        static_cast<const std::byte *>(sqlite3_column_blob(statement_.get(), column));
    if (!data)
        throw DatabaseError("database_blob_read_failed");
    return std::vector<std::byte>{data, data + length};
}

Connection::Connection(const std::string &database_path) : Connection{database_path, false} {}

Connection::Connection(const std::string &database_path, bool create) {
    const auto path = validate_database_path(database_path);
    if (!create) {
        validate_existing_database(path);
    }

    writer_ = std::make_shared<WriteContext>(write_gate(path));
    sqlite3 *handle = nullptr;
    const int flags =
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | (create ? SQLITE_OPEN_CREATE : 0);
    const int result = sqlite3_open_v2(database_path.c_str(), &handle, flags, nullptr);
    connection_ = std::shared_ptr<sqlite3>{handle, [writer = writer_](sqlite3 *db) {
                                               (void)writer;
                                               close_database(db);
                                           }};
    if (result != SQLITE_OK) {
        throw DatabaseError(std::string{"database_open_failed: "} + (handle == nullptr
                                                                         ? sqlite3_errstr(result)
                                                                         : sqlite3_errmsg(handle)),
                            result);
    }
    if (sqlite3_db_readonly(handle, "main") != 0) {
        throw DatabaseError("database_requires_writable_file");
    }
    if (sqlite3_extended_result_codes(handle, 1) != SQLITE_OK) {
        throw DatabaseError("database_extended_result_codes_failed");
    }
    if (sqlite3_create_function_v2(handle, "her_cosine", 2,
                                   SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_INNOCUOUS, nullptr,
                                   &cosine_function, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw DatabaseError("vector_function_registration_failed");
    execute("PRAGMA foreign_keys = ON");
    execute("PRAGMA synchronous = FULL");
    if (single_value(*this, "PRAGMA foreign_keys") != "1" ||
        single_value(*this, "PRAGMA synchronous") != "2") {
        throw DatabaseError("database_connection_configuration_failed");
    }
}

Statement Connection::prepare(const std::string &sql,
                              std::span<const std::optional<std::string>> parameters) {
    std::vector<Value> values;
    values.reserve(parameters.size());
    for (const auto &parameter : parameters) {
        if (parameter)
            values.emplace_back(*parameter);
        else
            values.emplace_back(nullptr);
    }
    return prepare_values(sql, values);
}

Statement Connection::prepare_values(const std::string &sql, std::span<const Value> parameters) {
    if (!connection_) {
        throw DatabaseError("database_connection_not_open");
    }
    if (sql.find('\0') != std::string::npos ||
        sql.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("database_sql_invalid");
    }
    sqlite3_stmt *handle = nullptr;
    const char *tail = nullptr;
    const int result = sqlite3_prepare_v2(connection_.get(), sql.c_str(),
                                          static_cast<int>(sql.size() + 1), &handle, &tail);
    Statement statement{connection_, handle, writer_};
    if (result != SQLITE_OK) {
        throw DatabaseError(
            std::string{"database_prepare_failed: "} + sqlite3_errmsg(connection_.get()), result);
    }
    if (handle == nullptr ||
        std::string_view{tail}.find_first_not_of(" \t\n\r\f\v") != std::string_view::npos) {
        throw std::invalid_argument("database_sql_requires_single_statement");
    }
    if (parameters.size() != static_cast<std::size_t>(sqlite3_bind_parameter_count(handle))) {
        throw std::invalid_argument("database_parameter_count_mismatch");
    }
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        const auto &parameter = parameters[index];
        const int position = static_cast<int>(index + 1);
        const int bound = std::visit(
            [&](const auto &value) -> int {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, std::nullptr_t>) {
                    return sqlite3_bind_null(handle, position);
                } else if constexpr (std::is_same_v<T, std::string>) {
                    return sqlite3_bind_text64(handle, position, value.data(), value.size(),
                                               SQLITE_TRANSIENT, SQLITE_UTF8);
                } else if constexpr (std::is_same_v<T, std::int64_t>) {
                    return sqlite3_bind_int64(handle, position, value);
                } else if constexpr (std::is_same_v<T, double>) {
                    if (!std::isfinite(value))
                        throw std::invalid_argument("database_number_not_finite");
                    return sqlite3_bind_double(handle, position, value);
                } else {
                    if (value.empty())
                        return sqlite3_bind_zeroblob(handle, position, 0);
                    return sqlite3_bind_blob64(handle, position, value.data(), value.size(),
                                               SQLITE_TRANSIENT);
                }
            },
            parameter);
        if (bound != SQLITE_OK) {
            throw DatabaseError(
                std::string{"database_bind_failed: "} + sqlite3_errmsg(connection_.get()), bound);
        }
    }
    return statement;
}

void Connection::execute(const std::string &sql,
                         std::span<const std::optional<std::string>> parameters) {
    auto statement = prepare(sql, parameters);
    if (statement.column_count() != 0) {
        throw std::invalid_argument("database_execute_requires_no_result_columns");
    }
    if (statement.step()) {
        throw DatabaseError("database_execute_result_invalid");
    }
}

void Connection::execute_values(const std::string &sql, std::span<const Value> parameters) {
    auto statement = prepare_values(sql, parameters);
    if (statement.column_count() != 0) {
        throw std::invalid_argument("database_execute_requires_no_result_columns");
    }
    if (statement.step())
        throw DatabaseError("database_execute_result_invalid");
}

void Connection::execute_schema(const std::string &sql) {
    if (!connection_)
        throw DatabaseError("database_connection_not_open");
    std::lock_guard lock(*writer_->gate);
    char *error = nullptr;
    const int result = sqlite3_exec(connection_.get(), sql.c_str(), nullptr, nullptr, &error);
    const std::string message = error ? error : "";
    sqlite3_free(error);
    if (result != SQLITE_OK)
        throw DatabaseError("database_schema_failed: " + message, result);
}

void Connection::begin() {
    if (!connection_ || sqlite3_get_autocommit(connection_.get()) == 0) {
        throw DatabaseError("database_transaction_not_idle");
    }
    writer_->transaction.lock();
    try {
        execute("BEGIN IMMEDIATE");
    } catch (...) {
        writer_->transaction.unlock();
        throw;
    }
}

void Connection::commit() {
    if (!connection_ || sqlite3_get_autocommit(connection_.get()) != 0) {
        throw DatabaseError("database_transaction_not_active");
    }
    execute("COMMIT");
    writer_->transaction.unlock();
}

void Connection::rollback() {
    if (!connection_ || sqlite3_get_autocommit(connection_.get()) != 0) {
        throw DatabaseError("database_transaction_not_active");
    }
    execute("ROLLBACK");
    writer_->transaction.unlock();
}

void initialize_database(const std::string &database_path) {
    const auto path = validate_database_path(database_path);
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error) {
        throw DatabaseError(std::string{"database_file_status_failed: "} + error.message());
    }
    if (exists) {
        check_database(database_path);
        return;
    }
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        throw DatabaseError(std::string{"database_directory_creation_failed: "} + error.message());
    }
    Connection connection{database_path, true};
    if (single_value(connection, "PRAGMA journal_mode = WAL") != "wal") {
        throw DatabaseError("database_wal_initialization_failed");
    }
    validate_database(connection);
}

void check_database(const std::string &database_path) {
    Connection connection{database_path};
    validate_database(connection);
}

} // namespace her_memeries::database
