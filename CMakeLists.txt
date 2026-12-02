cmake_minimum_required(VERSION 3.28)

project(HerMemeries VERSION 0.1.0 LANGUAGES C CXX)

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

FetchContent_Declare(
    sqlite_amalgamation
    URL https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip
    URL_HASH SHA256=0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    TLS_VERIFY TRUE
    SYSTEM
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(sqlite_amalgamation)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    nlohmann_json
    URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.12.0
    URL_HASH SHA256=4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    TLS_VERIFY TRUE
    SYSTEM
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(nlohmann_json)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)

add_library(her_memeries_support STATIC src/support/crypto.cpp)
target_compile_features(her_memeries_support PUBLIC cxx_std_20)
target_include_directories(her_memeries_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(her_memeries_support PRIVATE OpenSSL::Crypto)

add_library(her_memeries_embedding STATIC src/embedding/encoder.cpp)
target_compile_features(her_memeries_embedding PUBLIC cxx_std_20)
target_include_directories(her_memeries_embedding PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(her_memeries_embedding PUBLIC nlohmann_json::nlohmann_json PRIVATE httplib::httplib her_memeries_support)

find_package(Threads REQUIRED)
add_library(her_memeries_sqlite STATIC "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c")
set_target_properties(her_memeries_sqlite PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(her_memeries_sqlite PRIVATE SQLITE_THREADSAFE=1)
target_include_directories(her_memeries_sqlite SYSTEM PUBLIC "${sqlite_amalgamation_SOURCE_DIR}")
target_link_libraries(her_memeries_sqlite PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

add_library(her_memeries_database STATIC src/database/sqlite.cpp)
target_compile_features(her_memeries_database PUBLIC cxx_std_20)
set_target_properties(her_memeries_database PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(her_memeries_database PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(her_memeries_database PUBLIC her_memeries_sqlite)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS docs/design/memory-tables.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/docs/design/memory-tables.sql" HER_MEMERIES_SCHEMA_SQL)
string(LENGTH "${HER_MEMERIES_SCHEMA_SQL}" HER_MEMERIES_SCHEMA_LENGTH)
set(HER_MEMERIES_SCHEMA_PARTS "")
set(HER_MEMERIES_SCHEMA_PART_COUNT 0)
set(HER_MEMERIES_SCHEMA_OFFSET 0)
while(HER_MEMERIES_SCHEMA_OFFSET LESS HER_MEMERIES_SCHEMA_LENGTH)
    string(SUBSTRING "${HER_MEMERIES_SCHEMA_SQL}" ${HER_MEMERIES_SCHEMA_OFFSET} 10000 HER_MEMERIES_SCHEMA_PART)
    string(FIND "${HER_MEMERIES_SCHEMA_PART}" "\n" HER_MEMERIES_SCHEMA_LINE_END REVERSE)
    if(HER_MEMERIES_SCHEMA_LINE_END LESS 0)
        message(FATAL_ERROR "Schema SQL must have lines shorter than 10000 bytes.")
    endif()
    math(EXPR HER_MEMERIES_SCHEMA_PART_LENGTH "${HER_MEMERIES_SCHEMA_LINE_END} + 1")
    string(SUBSTRING "${HER_MEMERIES_SCHEMA_PART}" 0 ${HER_MEMERIES_SCHEMA_PART_LENGTH} HER_MEMERIES_SCHEMA_PART)
    string(APPEND HER_MEMERIES_SCHEMA_PARTS "R\"HERDDL(${HER_MEMERIES_SCHEMA_PART})HERDDL\",\n")
    math(EXPR HER_MEMERIES_SCHEMA_OFFSET "${HER_MEMERIES_SCHEMA_OFFSET} + ${HER_MEMERIES_SCHEMA_PART_LENGTH}")
    math(EXPR HER_MEMERIES_SCHEMA_PART_COUNT "${HER_MEMERIES_SCHEMA_PART_COUNT} + 1")
endwhile()
configure_file(src/database/schema.hpp.in generated/database/schema.hpp @ONLY)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/002_memory_service.sql" HER_MEMERIES_MIGRATION_2)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/002_memory_service.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/003_memory_runtime.sql" HER_MEMERIES_MIGRATION_3)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/003_memory_runtime.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/004_extraction_contract.sql" HER_MEMERIES_MIGRATION_4)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/004_extraction_contract.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/005_semantic_verification.sql" HER_MEMERIES_MIGRATION_5)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/005_semantic_verification.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/006_source_role_contract.sql" HER_MEMERIES_MIGRATION_6)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/006_source_role_contract.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/007_reasoning_budgets.sql" HER_MEMERIES_MIGRATION_7)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/007_reasoning_budgets.sql)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/database/migrations/008_structured_memory_api.sql" HER_MEMERIES_MIGRATION_8)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/database/migrations/008_structured_memory_api.sql)
configure_file(src/database/migrations.hpp.in generated/database/migrations.hpp @ONLY)

add_library(her_memeries_storage STATIC src/storage/repository.cpp)
target_compile_features(her_memeries_storage PUBLIC cxx_std_20)
set_target_properties(her_memeries_storage PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(her_memeries_storage PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(her_memeries_storage PUBLIC her_memeries_database nlohmann_json::nlohmann_json PRIVATE her_memeries_support)

add_executable(her_memeries_server src/server/main.cpp)
target_compile_features(her_memeries_server PRIVATE cxx_std_20)
set_target_properties(her_memeries_server PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(her_memeries_server PRIVATE httplib::httplib)

if(MSVC)
    target_compile_options(her_memeries_server PRIVATE /W4 /WX)
    target_compile_options(her_memeries_database PRIVATE /W4 /WX)
    target_compile_options(her_memeries_storage PRIVATE /W4 /WX)
else()
    target_compile_options(her_memeries_server PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(her_memeries_database PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(her_memeries_storage PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

install(TARGETS her_memeries_server RUNTIME DESTINATION bin)

add_library(her_memeries_domain STATIC src/domain/lifespan.cpp)
target_compile_features(her_memeries_domain PUBLIC cxx_std_20)
target_include_directories(her_memeries_domain PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(her_memeries_service STATIC src/service/memory_service.cpp)
target_compile_features(her_memeries_service PUBLIC cxx_std_20)
target_include_directories(her_memeries_service PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(her_memeries_service PUBLIC her_memeries_storage her_memeries_embedding her_memeries_domain PRIVATE her_memeries_support)
target_link_libraries(her_memeries_server PRIVATE her_memeries_service)
if(MSVC)
    target_compile_options(her_memeries_support PRIVATE /W4 /WX)
    target_compile_options(her_memeries_embedding PRIVATE /W4 /WX)
    target_compile_options(her_memeries_domain PRIVATE /W4 /WX)
    target_compile_options(her_memeries_service PRIVATE /W4 /WX)
else()
    target_compile_options(her_memeries_support PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(her_memeries_embedding PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(her_memeries_domain PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(her_memeries_service PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
