#include "state/startup.hpp"

#include <libpq-fe.h>
#include <sw/redis++/redis++.h>

#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

namespace sen322 {
namespace {

struct PgConnDeleter {
  void operator()(PGconn *conn) const {
    if (conn)
      PQfinish(conn);
  }
};

struct PgResultDeleter {
  void operator()(PGresult *res) const {
    if (res)
      PQclear(res);
  }
};

using PgConnPtr = std::unique_ptr<PGconn, PgConnDeleter>;
using PgResultPtr = std::unique_ptr<PGresult, PgResultDeleter>;

std::string read_file_text(const std::string &path) {
  std::ifstream in(path);
  if (!in) {
    throw std::runtime_error("Failed to open Lua script: " + path);
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

} // namespace

StartupResult hydrate_redis(const StartupConfig &cfg) {
  PgConnPtr pg(PQconnectdb(cfg.pg_conninfo.c_str()));
  if (!pg || PQstatus(pg.get()) != CONNECTION_OK) {
    std::string err =
        pg ? PQerrorMessage(pg.get()) : "PQconnectdb returned null";
    throw std::runtime_error("Postgres connection failed: " + err);
  }

  sw::redis::Redis redis(cfg.redis_uri);
  StartupResult out;

  // 1. Load register.lua into Redis script cache.
  const std::string lua_src = read_file_text(cfg.lua_script_path);
  out.lua_sha = redis.script_load(lua_src);

  // 2. Ensure stream + consumer group exist (ignore BUSYGROUP on restart).
  try {
    redis.xgroup_create(cfg.stream_key, cfg.group_name, "0", true);
  } catch (const sw::redis::ReplyError &e) {
    if (std::string(e.what()).find("BUSYGROUP") == std::string::npos) {
      throw;
    }
  }

  // 3. Hydrate seats:{course} and clear stale enrolled:{course} sets.
  {
    PgResultPtr res(
        PQexec(pg.get(),
               "SELECT id::text, (capacity - seats_taken)::text FROM courses"));
    if (!res || PQresultStatus(res.get()) != PGRES_TUPLES_OK) {
      throw std::runtime_error(std::string("Courses query failed: ") +
                               PQerrorMessage(pg.get()));
    }

    const int nrows = PQntuples(res.get());
    auto pipe = redis.pipeline(false);
    for (int i = 0; i < nrows; ++i) {
      std::string course_id = PQgetvalue(res.get(), i, 0);
      std::string remaining = PQgetvalue(res.get(), i, 1);
      pipe.set("seats:" + course_id, remaining);
      pipe.del("enrolled:" + course_id);
    }
    if (nrows > 0) {
      pipe.exec();
    }
    out.courses_hydrated = static_cast<std::size_t>(nrows);
  }

  // 4. Hydrate enrolled:{course} sets from existing enrollments in chunks.
  {
    PgResultPtr res(PQexec(
        pg.get(), "SELECT course_id::text, student_id::text FROM enrollments"));
    if (!res || PQresultStatus(res.get()) != PGRES_TUPLES_OK) {
      throw std::runtime_error(std::string("Enrollments query failed: ") +
                               PQerrorMessage(pg.get()));
    }

    const int nrows = PQntuples(res.get());
    constexpr int kChunk = 5000;
    auto pipe = redis.pipeline(false);
    int buffered = 0;

    for (int i = 0; i < nrows; ++i) {
      std::string course_id = PQgetvalue(res.get(), i, 0);
      std::string student_id = PQgetvalue(res.get(), i, 1);
      pipe.sadd("enrolled:" + course_id, student_id);
      if (++buffered == kChunk) {
        pipe.exec();
        pipe = redis.pipeline(false);
        buffered = 0;
      }
    }
    if (buffered > 0) {
      pipe.exec();
    }
    out.enrollments_hydrated = static_cast<std::size_t>(nrows);
  }

  return out;
}

} // namespace sen322
