#pragma once

#include "auth/jwt.hpp"
#include "config.hpp"
#include "handlers/auth_ctrl.hpp"

#include <drogon/drogon.h>

#include <chrono>
#include <cstdio>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <string>

namespace sen322 {
namespace detail {

inline std::string gen_request_uuid() {
    thread_local std::mt19937_64 rng(
        std::random_device{}() ^
        static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())
    );
    uint64_t a = (rng() & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    uint64_t b = (rng() & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char buf[37];
    std::snprintf(
        buf, sizeof(buf),
        "%08x-%04x-%04x-%04x-%012llx",
        static_cast<unsigned>(a >> 32),
        static_cast<unsigned>((a >> 16) & 0xFFFF),
        static_cast<unsigned>(a & 0xFFFF),
        static_cast<unsigned>(b >> 48),
        static_cast<unsigned long long>(b & 0x0000FFFFFFFFFFFFULL)
    );
    return std::string(buf, 36);
}

struct CoursesL1Cache {
    std::shared_mutex mu;
    std::string cached_json;
    std::chrono::steady_clock::time_point expires_at{};

    std::optional<std::string> get() {
        std::shared_lock lock(mu);
        if (!cached_json.empty() && std::chrono::steady_clock::now() < expires_at) {
            return cached_json;
        }
        return std::nullopt;
    }

    void set(std::string payload, std::chrono::seconds ttl) {
        std::unique_lock lock(mu);
        cached_json = std::move(payload);
        expires_at = std::chrono::steady_clock::now() + ttl;
    }
};

constexpr const char* kDirectRegisterSql = R"SQL(
WITH course_check AS (
    SELECT id, capacity, seats_taken
    FROM courses
    WHERE id = $1::uuid
),
already AS (
    SELECT 1 AS exists_flag
    FROM enrollments
    WHERE course_id = $1::uuid AND student_id = $2::uuid
),
seat AS (
    UPDATE courses
    SET seats_taken = seats_taken + 1
    WHERE id = $1::uuid
      AND seats_taken < capacity
      AND NOT EXISTS (SELECT 1 FROM already)
    RETURNING id
),
ins AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT id, $2::uuid, $3::uuid FROM seat
    ON CONFLICT DO NOTHING
    RETURNING id::text
)
SELECT
    EXISTS (SELECT 1 FROM course_check) AS course_exists,
    EXISTS (SELECT 1 FROM already) AS already_enrolled,
    (SELECT id FROM ins LIMIT 1) AS enrollment_id
)SQL";

} // namespace detail

inline void register_course_routes(drogon::HttpAppFramework& app) {
    static detail::CoursesL1Cache courses_cache;

    // GET /api/v1/courses (L1 cached for 5s)
    app.registerHandler(
        "/api/v1/courses",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized", "Missing or invalid token"));
                return;
            }

            if (auto hit = courses_cache.get()) {
                auto resp = drogon::HttpResponse::newHttpResponse();
                resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
                resp->setBody(std::move(*hit));
                cb(resp);
                return;
            }

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT id::text, code, title, units, capacity, seats_taken "
                "FROM courses ORDER BY code",
                [cb](const drogon::orm::Result& r) {
                    Json::Value arr(Json::arrayValue);
                    for (const auto& row : r) {
                        Json::Value item;
                        item["id"] = row["id"].as<std::string>();
                        item["code"] = row["code"].as<std::string>();
                        item["title"] = row["title"].as<std::string>();
                        item["units"] = row["units"].as<int>();
                        item["capacity"] = row["capacity"].as<int>();
                        item["seats_taken"] = row["seats_taken"].as<int>();
                        arr.append(std::move(item));
                    }
                    Json::StreamWriterBuilder wb;
                    wb["indentation"] = "";
                    std::string body = Json::writeString(wb, arr);
                    courses_cache.set(body, std::chrono::seconds(5));

                    auto resp = drogon::HttpResponse::newHttpResponse();
                    resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
                    resp->setBody(std::move(body));
                    cb(resp);
                },
                [cb](const drogon::orm::DrogonDbException& e) {
                    cb(json_error(drogon::k500InternalServerError, "db_error", e.base().what()));
                }
            );
        },
        {drogon::Get}
    );

    // POST /api/v1/courses/{1}/register
    app.registerHandler(
        "/api/v1/courses/{1}/register",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb,
           const std::string& course_id) {
            auto& state = RuntimeState::instance();
            auto claims = extract_bearer_claims(req, state.jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized", "Missing or invalid token"));
                return;
            }
            if (claims->role != "student") {
                cb(json_error(drogon::k403Forbidden, "forbidden", "Only students can register"));
                return;
            }

            std::string request_id;
            if (auto json = req->getJsonObject(); json && json->isMember("request_id")) {
                request_id = (*json)["request_id"].asString();
            }
            if (request_id.empty()) {
                request_id = detail::gen_request_uuid();
            }

            const std::string student_id = claims->sub;
            state.reg_requests.fetch_add(1, std::memory_order_relaxed);

            if (state.reg_mode == "write-behind") {
                auto redis = drogon::app().getFastRedisClient();
                const std::string seats_key = "seats:" + course_id;
                const std::string enrolled_key = "enrolled:" + course_id;

                redis->execCommandAsync(
                    [cb, course_id, request_id](const drogon::nosql::RedisResult& r) {
                        const std::string status = r.isNil() ? "" : r.asString();
                        if (status == "pending") {
                            Json::Value body;
                            body["status"] = "pending";
                            body["request_id"] = request_id;
                            body["course_id"] = course_id;
                            auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
                            resp->setStatusCode(drogon::k202Accepted);
                            cb(resp);
                        } else if (status == "already_enrolled") {
                            cb(json_error(drogon::k409Conflict, "already_enrolled",
                                          "Student already enrolled in this course"));
                        } else if (status == "course_full") {
                            cb(json_error(drogon::k409Conflict, "course_full",
                                          "Course has no remaining seats"));
                        } else if (status == "course_not_found") {
                            cb(json_error(drogon::k404NotFound, "course_not_found",
                                          "Course not found"));
                        } else {
                            cb(json_error(drogon::k500InternalServerError, "redis_unexpected",
                                          "Unexpected Lua reply: " + status));
                        }
                    },
                    [cb](const std::exception& e) {
                        cb(json_error(drogon::k503ServiceUnavailable, "redis_error", e.what()));
                    },
                    "EVALSHA %s 3 %s %s %s %s %s %s",
                    state.lua_sha.c_str(),
                    seats_key.c_str(),
                    enrolled_key.c_str(),
                    state.stream_key.c_str(),
                    course_id.c_str(),
                    student_id.c_str(),
                    request_id.c_str()
                );
            } else {
                // REG_MODE=direct
                auto db = drogon::app().getFastDbClient();
                db->execSqlAsync(
                    detail::kDirectRegisterSql,
                    [cb, course_id](const drogon::orm::Result& r) {
                        bool course_exists = r[0]["course_exists"].as<bool>();
                        bool already = r[0]["already_enrolled"].as<bool>();
                        if (!course_exists) {
                            cb(json_error(drogon::k404NotFound, "course_not_found",
                                          "Course not found"));
                            return;
                        }
                        if (already) {
                            cb(json_error(drogon::k409Conflict, "already_enrolled",
                                          "Student already enrolled in this course"));
                            return;
                        }
                        if (r[0]["enrollment_id"].isNull()) {
                            cb(json_error(drogon::k409Conflict, "course_full",
                                          "Course has no remaining seats"));
                            return;
                        }
                        Json::Value body;
                        body["status"] = "enrolled";
                        body["enrollment_id"] = r[0]["enrollment_id"].as<std::string>();
                        body["course_id"] = course_id;
                        auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
                        resp->setStatusCode(drogon::k201Created);
                        cb(resp);
                    },
                    [cb](const drogon::orm::DrogonDbException& e) {
                        cb(json_error(drogon::k500InternalServerError, "db_error", e.base().what()));
                    },
                    course_id, student_id, request_id
                );
            }
        },
        {drogon::Post}
    );

    // GET /api/v1/enrollments/me
    app.registerHandler(
        "/api/v1/enrollments/me",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized", "Missing or invalid token"));
                return;
            }

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT e.id::text AS enrollment_id, c.id::text AS course_id, "
                "       c.code, c.title, e.created_at::text "
                "FROM enrollments e "
                "JOIN courses c ON c.id = e.course_id "
                "WHERE e.student_id = $1::uuid "
                "ORDER BY e.created_at DESC",
                [cb](const drogon::orm::Result& r) {
                    Json::Value arr(Json::arrayValue);
                    for (const auto& row : r) {
                        Json::Value item;
                        item["enrollment_id"] = row["enrollment_id"].as<std::string>();
                        item["course_id"] = row["course_id"].as<std::string>();
                        item["code"] = row["code"].as<std::string>();
                        item["title"] = row["title"].as<std::string>();
                        item["created_at"] = row["created_at"].as<std::string>();
                        arr.append(std::move(item));
                    }
                    cb(drogon::HttpResponse::newHttpJsonResponse(arr));
                },
                [cb](const drogon::orm::DrogonDbException& e) {
                    cb(json_error(drogon::k500InternalServerError, "db_error", e.base().what()));
                },
                claims->sub
            );
        },
        {drogon::Get}
    );
}

} // namespace sen322
