# Her-Memeries

研究并模拟人脑记忆的形成、组织、提取、更新和遗忘机制。

## 工程

当前主语言为 **C++20**。工程已建立空 HTTP 服务入口；记忆内容结构、计算机制、数据库接入和后台计算尚未实现。

| 职责 | 选型 | 当前范围 |
| --- | --- | --- |
| 主语言 | C++20 | 服务与后续记忆机制内核 |
| 构建 | CMake 3.28+ + Ninja | Debug／Release 预设、独立构建目录、安装目标 |
| HTTP 接入 | cpp-httplib 0.69.0 | 仅建立服务入口；阻塞 I/O 与工作线程处理连接，不承担后台记忆计算 |
| 格式 | clang-format，LLVM 风格 | 四空格缩进、100 列宽 |
| 持久化方向 | PostgreSQL + pgvector | 尚未接入，不创建表或执行迁移 |

cpp-httplib 通过 CMake FetchContent 获取，版本与源码归档 SHA-256 固定在 `CMakeLists.txt`，构建不跟随 `master`。当前仅启用 HTTP，TLS 与压缩支持没有启用。其 [MIT 许可证](https://github.com/yhirose/cpp-httplib/blob/v0.69.0/LICENSE)随依赖源码保留。

2026-12-01 核对官方仓库：cpp-httplib 17,020 Star、CMake 8,176 Star、Ninja 13,400 Star、LLVM 41,674 Star，均满足本仓库的选型门槛。框架依据：[cpp-httplib](https://github.com/yhirose/cpp-httplib/tree/v0.69.0)、[CMake](https://github.com/Kitware/CMake)、[Ninja](https://github.com/ninja-build/ninja)、[LLVM](https://github.com/llvm/llvm-project)。

### 构建与运行

需要 C++20 编译器、CMake 3.28+ 和 Ninja。macOS 可以安装构建与格式工具：

```bash
brew install cmake ninja clang-format
cmake --preset debug
cmake --build --preset debug
./build/debug/her_memeries_server
```

服务监听 `127.0.0.1:8080`，目前没有注册业务路由，请求返回框架的 404。停止服务使用 `Ctrl+C`。首次配置需要下载固定版本的依赖源码。

Release 构建与格式检查：

```bash
cmake --preset release
cmake --build --preset release
clang-format --dry-run --Werror src/server/main.cpp
```

后续记忆机制与接入层分开组织，具体对象与计算过程由原始研究推导后再实现。历史 Python 主语言及 FastAPI 服务方案已撤回，当前工程选型以本节及构建配置为准。
