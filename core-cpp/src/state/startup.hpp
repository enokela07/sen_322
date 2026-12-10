#pragma once

#include <cstddef>
#include <cstdlib>
#include <string>

namespace sen322 {

struct StartupConfig {
    StartupConfig() {
        if (const char* value = std::getenv("REG_PG_CONNINFO")) pg_conninfo = value;
        if (const char* value = std::getenv("REG_REDIS_URI")) redis_uri = value;
        if (const char* value = std::getenv("REG_LUA_PATH")) lua_script_path = value;
    }

    std::string pg_conninfo = "host=127.0.0.1 port=5432 dbname=sen322 user=sen322 password=sen322pass";
    std::string redis_uri = "tcp://127.0.0.1:6379";
    std::string lua_script_path = "redis/register.lua";
    std::string stream_key = "reg:stream";
    std::string group_name = "reg_workers";
};

struct StartupResult {
    std::string lua_sha;
    std::size_t courses_hydrated = 0;
    std::size_t enrollments_hydrated = 0;
};

// Loads register.lua, ensures the stream consumer group exists, and rebuilds
// seats:{course} and enrolled:{course} in Redis from Postgres.
StartupResult hydrate_redis(const StartupConfig& cfg);

} // namespace sen322
