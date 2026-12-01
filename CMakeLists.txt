cmake_minimum_required(VERSION 3.28)

project(HerMemeries VERSION 0.1.0 LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Use an out-of-source build directory.")
endif()

include(FetchContent)

set(HTTPLIB_INSTALL OFF)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF)

FetchContent_Declare(
    cpp_httplib
    URL https://codeload.github.com/yhirose/cpp-httplib/tar.gz/refs/tags/v0.69.0
    URL_HASH SHA256=b3c60c5bc4c86dfa5b84281229d31c5ac975bc1b99707104fa912f9982e342f1
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    TLS_VERIFY TRUE
    SYSTEM
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(cpp_httplib)

add_executable(her_memeries_server src/server/main.cpp)
target_compile_features(her_memeries_server PRIVATE cxx_std_20)
set_target_properties(her_memeries_server PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(her_memeries_server PRIVATE httplib::httplib)

if(MSVC)
    target_compile_options(her_memeries_server PRIVATE /W4 /WX)
else()
    target_compile_options(her_memeries_server PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

install(TARGETS her_memeries_server RUNTIME DESTINATION bin)
