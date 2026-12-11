cmake_minimum_required(VERSION 3.20)
project(sen322_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBPQ REQUIRED libpq)
find_package(OpenSSL REQUIRED)

include(FetchContent)
set(BUILD_CTL OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_MYSQL OFF CACHE BOOL "" FORCE)
set(BUILD_SQLITE OFF CACHE BOOL "" FORCE)
set(BUILD_ORM ON CACHE BOOL "" FORCE)
set(BUILD_POSTGRESQL ON CACHE BOOL "" FORCE)
set(BUILD_REDIS ON CACHE BOOL "" FORCE)
set(BUILD_BROTLI OFF CACHE BOOL "" FORCE)
set(BUILD_YAML_CONFIG OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    drogon
    GIT_REPOSITORY https://github.com/drogonframework/drogon.git
    GIT_TAG v1.9.10
    GIT_SHALLOW TRUE
)

set(REDIS_PLUS_PLUS_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(REDIS_PLUS_PLUS_BUILD_SHARED ON CACHE BOOL "" FORCE)
set(REDIS_PLUS_PLUS_BUILD_STATIC OFF CACHE BOOL "" FORCE)
set(REDIS_PLUS_PLUS_USE_TLS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    redis_plus_plus
    GIT_REPOSITORY https://github.com/sewenew/redis-plus-plus.git
    GIT_TAG 1.3.15
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(drogon redis_plus_plus)

add_library(sen322_state STATIC
    src/state/startup.cc
    src/workers/flush_worker.cc
)

target_include_directories(sen322_state PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${LIBPQ_INCLUDE_DIRS}
)

target_link_libraries(sen322_state PUBLIC
    redis++
    ${LIBPQ_LIBRARIES}
    pthread
)

add_executable(sen322_server
    src/main.cc
)
target_link_libraries(sen322_server PRIVATE
    sen322_state
    drogon
    OpenSSL::Crypto
)

add_executable(test_startup src/test_startup.cc)
target_link_libraries(test_startup PRIVATE sen322_state)

add_executable(bench_writebehind src/bench_writebehind.cc)
target_link_libraries(bench_writebehind PRIVATE sen322_state)

add_executable(bench_direct src/bench_direct.cc)
target_link_libraries(bench_direct PRIVATE sen322_state)

add_executable(bench_async_redis src/bench_async_redis.cc)
target_link_libraries(bench_async_redis PRIVATE sen322_state)

add_executable(bench_http_epoll src/bench_http_epoll.cc)
target_link_libraries(bench_http_epoll PRIVATE pthread)

add_executable(timetable_cli src/timetable_cli.cc)
target_include_directories(timetable_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
