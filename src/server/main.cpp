#include "database/sqlite.hpp"
#include "embedding/encoder.hpp"
#include "service/memory_service.hpp"
#include "storage/repository.hpp"
#include "support/process_lock.hpp"
#include <filesystem>

#include <httplib.h>

#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

namespace {
volatile std::sig_atomic_t shutdown_requested = 0;
void request_shutdown(int) { shutdown_requested = 1; }
using her_memeries::storage::Json;
using her_memeries::storage::RequestError;

void send_json(httplib::Response &response, const Json &value, int status = 200) {
    response.status = status;
    response.set_content(value.dump(), "application/json; charset=utf-8");
}
std::int64_t number(const std::string &text, std::int64_t default_value) {
    if (text.empty())
        return default_value;
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
        throw RequestError(400, "integer_parameter_invalid");
    return value;
}
Json body(const httplib::Request &request) {
    if (request.get_header_value("Content-Type").find("application/json") != 0) {
        throw RequestError(415, "json_content_type_required");
    }
    return Json::parse(request.body);
}
} // namespace

/**
 * 启动 C++ 数据服务；仅明确 --initialize-schema 命令创建业务结构，普通启动不升级已有库。
 * HTTP 线程处理请求，后端持久队列执行确定性注记和本地向量索引。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
int main(int argc, char **argv) {
    try {
        const char *configured_path = std::getenv("HER_MEMERIES_DATABASE_PATH");
        if (configured_path == nullptr || configured_path[0] == '\0') {
            throw std::invalid_argument("config_missing: HER_MEMERIES_DATABASE_PATH");
        }
        if (!std::filesystem::path(configured_path).is_absolute())
            throw std::invalid_argument("database_path_must_be_absolute");
        const std::string database_path =
            std::filesystem::weakly_canonical(configured_path).string();
        if (!std::filesystem::path(database_path).is_absolute())
            throw std::invalid_argument("database_path_must_be_absolute");
        if (argc == 2 && std::string(argv[1]) == "--initialize-schema")
            std::filesystem::create_directories(std::filesystem::path(database_path).parent_path());
        her_memeries::support::ProcessLock process_lock{database_path};
        her_memeries::storage::Repository repository{database_path};
        if (argc == 2 && std::string(argv[1]) == "--check-schema") {
            repository.check_schema(true);
            std::cout << "memory_schema_ok\n";
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "--migrate-schema") {
            repository.migrate_schema();
            std::cout << "memory_schema_migrated\n";
            return EXIT_SUCCESS;
        }
        if (argc > 2 || (argc == 2 && std::string(argv[1]) != "--initialize-schema")) {
            throw std::invalid_argument("unknown_command");
        }
        her_memeries::database::initialize_database(database_path);
        if (argc == 2) {
            repository.initialize_schema();
            std::cout << "memory_schema_initialized\n";
            return EXIT_SUCCESS;
        }
        repository.check_schema();
        const char *port_text = std::getenv("HER_MEMERIES_PORT");
        const auto port = number(port_text ? port_text : "", 8080);
        if (port < 1 || port > 65535)
            throw std::invalid_argument("config_invalid: HER_MEMERIES_PORT");
        const auto environment_path = [](const char *key) {
            const char *v = std::getenv(key);
            return std::filesystem::path(v ? v : "");
        };
        her_memeries::embedding::Encoder models{environment_path("HER_EMBEDDING_CONFIG_PATH"),
                                                environment_path("HER_EMBEDDING_RUNTIME_DIR")};
        her_memeries::service::MemoryService memory_service{database_path, models};
        httplib::Server server;
        server.set_payload_max_length(2 * 1024 * 1024);
        server.Get("/health/live",
                   [](const auto &, auto &response) { send_json(response, {{"status", "ok"}}); });
        server.Get("/health/ready", [&](const auto &, auto &response) {
            try {
                repository.check_schema();
                if (!memory_service.healthy()) {
                    send_json(response, {{"code", "worker_unavailable"}}, 503);
                    return;
                }
                send_json(response, {{"status", "ok"}});
            } catch (const std::exception &error) {
                std::cerr << "database_readiness_failed: " << error.what() << '\n';
                send_json(response, {{"code", "database_unavailable"}}, 503);
            }
        });
        server.Get("/v1/embedding/status", [&](const auto &, auto &response) {
            send_json(response, Json{{"embedding", models.status()}});
        });
        server.Get(R"(/v1/prompts/memory\.extract/([0-9]+))",
                   [&](const auto &request, auto &response) {
                       send_json(response,
                                 repository.get_extraction_prompt(number(request.matches[1], 0)));
                   });
        server.Get("/v1/stores", [&](const auto &request, auto &response) {
            send_json(response,
                      repository.list_stores(number(request.get_param_value("offset"), 0),
                                             number(request.get_param_value("limit"), 20)));
        });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/materials/([0-9a-f]{32}))", [&](const auto &request,
                                                                                auto &response) {
            send_json(response, repository.get_material(request.matches[1], request.matches[2]));
        });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/graph)", [&](const auto &request, auto &response) {
            send_json(response,
                      repository.graph(request.matches[1], request.get_param_value("memory_id"),
                                       number(request.get_param_value("snapshot"), 0)));
        });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/jobs)", [&](const auto &request, auto &response) {
            send_json(response, memory_service.jobs(request.matches[1],
                                                    number(request.get_param_value("offset"), 0),
                                                    number(request.get_param_value("limit"), 20)));
        });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/jobs/([0-9a-f]{32}))", [&](const auto &request,
                                                                           auto &response) {
            send_json(response, memory_service.job(request.matches[1], request.matches[2]));
        });
        server.Post(
            R"(/v1/stores/([0-9a-f]{32})/search)", [&](const auto &request, auto &response) {
                send_json(response, memory_service.search(request.matches[1], body(request)));
            });
        server.Get(
            R"(/v1/stores/([0-9a-f]{32})/timeline)", [&](const auto &request, auto &response) {
                send_json(response,
                          memory_service.timeline(request.matches[1],
                                                  number(request.get_param_value("offset"), 0),
                                                  number(request.get_param_value("limit"), 30)));
            });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/personality)",
                   [&](const auto &request, auto &response) {
                       send_json(response, memory_service.personality(request.matches[1]));
                   });
        server.Get(
            R"(/v1/stores/([0-9a-f]{32})/biography)", [&](const auto &request, auto &response) {
                send_json(response, memory_service.biography(request.matches[1],
                                                             request.get_param_value("entity_id")));
            });
        server.Post(
            R"(/v1/stores/([0-9a-f]{32})/age-claims)", [&](const auto &request, auto &response) {
                send_json(response, memory_service.add_age_claim(request.matches[1], body(request)),
                          201);
            });
        server.Post("/v1/stores", [&](const auto &request, auto &response) {
            const Json result = repository.create_store(body(request));
            send_json(response, result, result.at("created").get<bool>() ? 201 : 200);
        });
        server.Get(R"(/v1/stores/([0-9a-f]{32}))", [&](const auto &request, auto &response) {
            send_json(response, repository.get_store(request.matches[1]));
        });
        server.Post("/v1/rules", [&](const auto &request, auto &response) {
            send_json(response, repository.register_rule(body(request)), 201);
        });
        server.Post(
            R"(/v1/stores/([0-9a-f]{32})/memories)", [&](const auto &request, auto &response) {
                const Json result = memory_service.write_memory(request.matches[1], body(request));
                send_json(response, result, result.at("replayed").get<bool>() ? 200 : 201);
            });
        server.Get(
            R"(/v1/stores/([0-9a-f]{32})/memories)", [&](const auto &request, auto &response) {
                send_json(response,
                          repository.list_memories(request.matches[1],
                                                   number(request.get_param_value("offset"), 0),
                                                   number(request.get_param_value("limit"), 20),
                                                   number(request.get_param_value("snapshot"), 0)));
            });
        server.Get(R"(/v1/stores/([0-9a-f]{32})/memories/([0-9a-f]{32}))", [&](const auto &request,
                                                                               auto &response) {
            send_json(response,
                      repository.get_memory(request.matches[1], request.matches[2],
                                            number(request.get_param_value("snapshot"), 0)));
        });
        server.Post(R"(/v1/stores/([0-9a-f]{32})/memories/([0-9a-f]{32})/index)",
                    [&](const auto &request, auto &response) {
                        send_json(response,
                                  memory_service.reindex(request.matches[1], request.matches[2],
                                                         body(request)),
                                  202);
                    });
        server.Post(R"(/v1/stores/([0-9a-f]{32})/memories/([0-9a-f]{32})/retire)",
                    [&](const auto &request, auto &response) {
                        send_json(response,
                                  repository.retire_memory(request.matches[1], request.matches[2],
                                                           body(request)));
                    });
        server.Post(R"(/v1/stores/([0-9a-f]{32})/uses)", [&](const auto &request, auto &response) {
            const Json result = repository.record_use(request.matches[1], body(request));
            send_json(response, result, result.at("replayed").get<bool>() ? 200 : 201);
        });
        server.set_exception_handler(
            [](const auto &, auto &response, std::exception_ptr exception) {
                try {
                    std::rethrow_exception(exception);
                } catch (const RequestError &error) {
                    const std::string message{error.what()};
                    const auto separator = message.find(':');
                    Json payload{{"code", message.substr(0, separator)}};
                    if (separator != std::string::npos)
                        payload["detail"] = message.substr(separator + 1);
                    send_json(response, payload, error.status);
                } catch (const Json::exception &) {
                    send_json(response, {{"code", "invalid_json_payload"}}, 400);
                } catch (const her_memeries::database::DatabaseError &error) {
                    std::cerr << "database_request_failed: " << error.what() << '\n';
                    const bool constraint = (error.sqlite_code & 0xff) == SQLITE_CONSTRAINT;
                    const bool busy = (error.sqlite_code & 0xff) == SQLITE_BUSY;
                    send_json(response,
                              {{"code", constraint ? "data_constraint_violation"
                                        : busy     ? "database_busy"
                                                   : "database_request_failed"}},
                              constraint ? 422
                              : busy     ? 409
                                         : 500);
                } catch (const std::exception &error) {
                    std::cerr << "request_failed: " << error.what() << '\n';
                    send_json(response, {{"code", "internal_error"}}, 500);
                }
            });
        const auto web_root = environment_path("HER_MEMERIES_WEB_ROOT");
        if (!web_root.empty()) {
            if (!web_root.is_absolute() || !std::filesystem::is_directory(web_root) ||
                !server.set_mount_point("/", web_root.string()))
                throw std::invalid_argument("web_root_invalid");
        }
        std::signal(SIGINT, request_shutdown);
        std::signal(SIGTERM, request_shutdown);
        std::jthread shutdown_watcher([&](std::stop_token stop) {
            while (!stop.stop_requested() && !shutdown_requested)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (shutdown_requested)
                server.stop();
        });
        if (!server.listen("127.0.0.1", static_cast<int>(port))) {
            throw std::runtime_error("server_listen_failed");
        }
        memory_service.stop();
        models.stop();
    } catch (const std::exception &error) {
        std::cerr << "server_startup_failed: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
