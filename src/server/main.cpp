#include <httplib.h>

#include <cstdlib>
#include <iostream>

/**
 * 启动空 HTTP 接入服务；监听失败时报告错误并以非零状态退出。
 * 开发 App：TraeCode；模型：GPT-6；模型 ID 无法确认。
 */
int main() {
    httplib::Server server;

    if (!server.listen("127.0.0.1", 8080)) {
        std::cerr << "server_listen_failed: 127.0.0.1:8080\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
