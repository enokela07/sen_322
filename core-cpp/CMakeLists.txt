cmake_minimum_required(VERSION 3.20)
project(sen322_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBPQ REQUIRED libpq)
find_package(OpenSSL REQUIRED)

set(REDISPP_ROOT "/home/isaac/redis++-install")
set(HIREDIS_ROOT "/home/isaac/redis-plus-plus")

set(CMAKE_BUILD_RPATH "${REDISPP_ROOT}/lib;${HIREDIS_ROOT}/hiredis/build")

# Point Drogon's FindHiredis at our local hiredis build
set(Hiredis_INCLUDE_DIR "${HIREDIS_ROOT}" CACHE PATH "" FORCE)
set(Hiredis_LIBRARY "${HIREDIS_ROOT}/hiredis/build/libhiredis.so" CACHE FILEPATH "" FORCE)
set(HIREDIS_INCLUDE_DIR "${HIREDIS_ROOT}" CACHE PATH "" FORCE)
set(HIREDIS_LIBRARY "${HIREDIS_ROOT}/hiredis/build/libhiredis.so" CACHE FILEPATH "" FORCE)
list(APPEND CMAKE_PREFIX_PATH "${HIREDIS_ROOT}/hiredis/build")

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
FetchContent_MakeAvailable(drogon)

add_library(sen322_state STATIC
    src/state/startup.cc
    src/workers/flush_worker.cc
)

target_include_directories(sen322_state PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${REDISPP_ROOT}/include
    ${HIREDIS_ROOT}
    ${LIBPQ_INCLUDE_DIRS}
)

target_link_libraries(sen322_state PUBLIC
    "${REDISPP_ROOT}/lib/libredis++.so"
    "${HIREDIS_ROOT}/hiredis/build/libhiredis.so"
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
