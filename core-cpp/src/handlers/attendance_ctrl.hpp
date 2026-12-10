#pragma once

#include "auth/jwt.hpp"
#include "config.hpp"
#include "handlers/auth_ctrl.hpp"

#include <drogon/drogon.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>

#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <regex>
#include <stdexcept>
#include <string>

namespace sen322 {
namespace attendance_detail {

constexpr int kQrTokenTtlSeconds = 20;
constexpr int kChallengeTtlSeconds = 300;

inline bool is_uuid(const std::string& value) {
    static const std::regex pattern(
        "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-"
        "[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
    );
    return std::regex_match(value, pattern);
}

inline bool is_hex_token(const std::string& value) {
    if (value.size() != 64) return false;
    for (unsigned char c : value) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

inline std::string random_token() {
    unsigned char bytes[32];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) {
        throw std::runtime_error("Secure random token generation failed");
    }
    return detail::to_hex(bytes, sizeof(bytes));
}

inline bool constant_time_equal(const std::string& left, const std::string& right) {
    return left.size() == right.size() &&
           CRYPTO_memcmp(left.data(), right.data(), left.size()) == 0;
}

inline bool assigned_lecturer(const JwtClaims& claims) {
    return claims.role == "lecturer";
}

inline drogon::HttpResponsePtr redis_error() {
    return json_error(
        drogon::k503ServiceUnavailable,
        "attendance_temporarily_unavailable",
        "QR attendance is temporarily unavailable. Please try again."
    );
}

inline bool has_string_fields(const Json::Value& json,
                              std::initializer_list<const char*> fields) {
    for (const char* field : fields) {
        if (!json.isMember(field) || !json[field].isString() ||
            json[field].asString().empty()) {
            return false;
        }
    }
    return true;
}

} // namespace attendance_detail

inline void register_attendance_routes(drogon::HttpAppFramework& app) {
    using attendance_detail::is_uuid;

    // GET /api/v1/attendance/courses
    app.registerHandler(
        "/api/v1/attendance/courses",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized",
                              "Missing or invalid token"));
                return;
            }
            if (!attendance_detail::assigned_lecturer(*claims)) {
                cb(json_error(drogon::k403Forbidden, "forbidden",
                              "Only lecturers can view attendance courses"));
                return;
            }

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT c.id::text, c.code, c.title "
                "FROM courses c "
                "JOIN course_lecturers cl ON cl.course_id = c.id "
                "WHERE cl.user_id = $1::uuid "
                "ORDER BY c.code",
                [cb](const drogon::orm::Result& rows) {
                    Json::Value courses(Json::arrayValue);
                    for (const auto& row : rows) {
                        Json::Value course;
                        course["id"] = row["id"].as<std::string>();
                        course["code"] = row["code"].as<std::string>();
                        course["title"] = row["title"].as<std::string>();
                        courses.append(std::move(course));
                    }
                    cb(drogon::HttpResponse::newHttpJsonResponse(courses));
                },
                [cb](const drogon::orm::DrogonDbException&) {
                    cb(json_error(drogon::k500InternalServerError, "db_error",
                                  "Could not load assigned courses"));
                },
                claims->sub
            );
        },
        {drogon::Get}
    );

    // POST /api/v1/attendance/sessions
    app.registerHandler(
        "/api/v1/attendance/sessions",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized",
                              "Missing or invalid token"));
                return;
            }
            if (!attendance_detail::assigned_lecturer(*claims)) {
                cb(json_error(drogon::k403Forbidden, "forbidden",
                              "Only lecturers can open attendance sessions"));
                return;
            }

            auto json = req->getJsonObject();
            if (!json || !attendance_detail::has_string_fields(*json, {"course_id"}) ||
                !is_uuid((*json)["course_id"].asString())) {
                cb(json_error(drogon::k400BadRequest, "invalid_body",
                              "course_id must be a UUID"));
                return;
            }

            const std::string course_id = (*json)["course_id"].asString();
            const std::string lecturer_id = claims->sub;
            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT EXISTS(SELECT 1 FROM courses WHERE id = $1::uuid) AS course_exists, "
                "EXISTS(SELECT 1 FROM course_lecturers "
                "       WHERE course_id = $1::uuid AND user_id = $2::uuid) AS assigned",
                [cb, db, course_id, lecturer_id](const drogon::orm::Result& r) {
                    if (!r[0]["course_exists"].as<bool>()) {
                        cb(json_error(drogon::k404NotFound, "course_not_found",
                                      "Course was not found"));
                        return;
                    }
                    if (!r[0]["assigned"].as<bool>()) {
                        cb(json_error(drogon::k403Forbidden, "course_access_denied",
                                      "You are not assigned to this course"));
                        return;
                    }

                    db->execSqlAsync(
                        "INSERT INTO attendance_sessions (course_id) "
                        "VALUES ($1::uuid) "
                        "RETURNING id::text, course_id::text, opened_at::text",
                        [cb](const drogon::orm::Result& inserted) {
                            Json::Value body;
                            body["session_id"] = inserted[0]["id"].as<std::string>();
                            body["course_id"] = inserted[0]["course_id"].as<std::string>();
                            body["opened_at"] = inserted[0]["opened_at"].as<std::string>();
                            auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
                            resp->setStatusCode(drogon::k201Created);
                            cb(resp);
                        },
                        [cb](const drogon::orm::DrogonDbException&) {
                            cb(json_error(drogon::k500InternalServerError, "db_error",
                                          "Could not create attendance session"));
                        },
                        course_id
                    );
                },
                [cb](const drogon::orm::DrogonDbException&) {
                    cb(json_error(drogon::k500InternalServerError, "db_error",
                                  "Could not verify course assignment"));
                },
                course_id, lecturer_id
            );
        },
        {drogon::Post}
    );

    // GET /api/v1/attendance/sessions/{1}/qr
    app.registerHandler(
        "/api/v1/attendance/sessions/{1}/qr",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb,
           const std::string& session_id) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized",
                              "Missing or invalid token"));
                return;
            }
            if (!attendance_detail::assigned_lecturer(*claims)) {
                cb(json_error(drogon::k403Forbidden, "forbidden",
                              "Only lecturers can issue attendance QR codes"));
                return;
            }
            if (!is_uuid(session_id)) {
                cb(json_error(drogon::k400BadRequest, "invalid_session_id",
                              "session_id must be a UUID"));
                return;
            }

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT s.id::text "
                "FROM attendance_sessions s "
                "JOIN course_lecturers cl ON cl.course_id = s.course_id "
                "WHERE s.id = $1::uuid AND cl.user_id = $2::uuid "
                "AND s.closed_at IS NULL",
                [cb, session_id](const drogon::orm::Result& r) {
                    if (r.empty()) {
                        cb(json_error(drogon::k404NotFound, "attendance_session_not_found",
                                      "Open attendance session was not found"));
                        return;
                    }

                    std::string token;
                    try {
                        token = attendance_detail::random_token();
                    } catch (const std::exception&) {
                        cb(json_error(drogon::k500InternalServerError, "token_generation_failed",
                                      "Could not generate an attendance QR token"));
                        return;
                    }

                    const std::string key = "attendance:qr:" + session_id;
                    auto redis = drogon::app().getFastRedisClient();
                    redis->execCommandAsync(
                        [cb, token](const drogon::nosql::RedisResult& result) {
                            if (result.isNil() || result.asString() != "OK") {
                                cb(attendance_detail::redis_error());
                                return;
                            }
                            Json::Value body;
                            body["token"] = token;
                            body["expires_in"] = attendance_detail::kQrTokenTtlSeconds;
                            cb(drogon::HttpResponse::newHttpJsonResponse(body));
                        },
                        [cb](const std::exception&) {
                            cb(attendance_detail::redis_error());
                        },
                        "SET %s %s EX 20",
                        key.c_str(), token.c_str()
                    );
                },
                [cb](const drogon::orm::DrogonDbException&) {
                    cb(json_error(drogon::k500InternalServerError, "db_error",
                                  "Could not verify attendance session"));
                },
                session_id, claims->sub
            );
        },
        {drogon::Get}
    );

    // POST /api/v1/attendance/challenges
    app.registerHandler(
        "/api/v1/attendance/challenges",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto json = req->getJsonObject();
            if (!json ||
                !attendance_detail::has_string_fields(*json, {"session_id", "qr_token"}) ||
                !is_uuid((*json)["session_id"].asString()) ||
                !attendance_detail::is_hex_token((*json)["qr_token"].asString())) {
                cb(json_error(drogon::k400BadRequest, "invalid_body",
                              "session_id and a valid QR token are required"));
                return;
            }

            const std::string session_id = (*json)["session_id"].asString();
            const std::string qr_token = (*json)["qr_token"].asString();
            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT closed_at IS NULL AS is_open "
                "FROM attendance_sessions WHERE id = $1::uuid",
                [cb, session_id, qr_token](const drogon::orm::Result& r) {
                    if (r.empty()) {
                        cb(json_error(drogon::k404NotFound, "attendance_session_not_found",
                                      "Attendance session was not found"));
                        return;
                    }
                    if (!r[0]["is_open"].as<bool>()) {
                        cb(json_error(drogon::k409Conflict, "attendance_session_closed",
                                      "This attendance session is closed"));
                        return;
                    }

                    const std::string qr_key = "attendance:qr:" + session_id;
                    auto redis = drogon::app().getFastRedisClient();
                    redis->execCommandAsync(
                        [cb, session_id, qr_token, redis](const drogon::nosql::RedisResult& r) {
                            if (r.isNil() ||
                                !attendance_detail::constant_time_equal(r.asString(), qr_token)) {
                                cb(json_error(drogon::k401Unauthorized, "invalid_or_expired_qr",
                                              "The QR code is invalid or has expired"));
                                return;
                            }

                            std::string challenge;
                            try {
                                challenge = attendance_detail::random_token();
                            } catch (const std::exception&) {
                                cb(json_error(drogon::k500InternalServerError,
                                              "token_generation_failed",
                                              "Could not create a check-in challenge"));
                                return;
                            }

                            const std::string challenge_key =
                                "attendance:challenge:" + challenge;
                            redis->execCommandAsync(
                                [cb, challenge](const drogon::nosql::RedisResult& created) {
                                    if (created.isNil() || created.asString() != "OK") {
                                        cb(json_error(drogon::k503ServiceUnavailable,
                                                      "challenge_creation_failed",
                                                      "Could not start check-in. Scan the QR code again"));
                                        return;
                                    }
                                    Json::Value body;
                                    body["challenge_token"] = challenge;
                                    body["expires_in"] = attendance_detail::kChallengeTtlSeconds;
                                    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
                                    resp->setStatusCode(drogon::k201Created);
                                    cb(resp);
                                },
                                [cb](const std::exception&) {
                                    cb(attendance_detail::redis_error());
                                },
                                "SET %s %s EX 300 NX",
                                challenge_key.c_str(), session_id.c_str()
                            );
                        },
                        [cb](const std::exception&) {
                            cb(attendance_detail::redis_error());
                        },
                        "GET %s",
                        qr_key.c_str()
                    );
                },
                [cb](const drogon::orm::DrogonDbException&) {
                    cb(json_error(drogon::k500InternalServerError, "db_error",
                                  "Could not verify attendance session"));
                },
                session_id
            );
        },
        {drogon::Post}
    );

    // POST /api/v1/attendance/scan
    app.registerHandler(
        "/api/v1/attendance/scan",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto json = req->getJsonObject();
            if (!json ||
                !attendance_detail::has_string_fields(
                    *json, {"challenge_token", "id_number", "full_name"}) ||
                !attendance_detail::is_hex_token((*json)["challenge_token"].asString()) ||
                (*json)["id_number"].asString().size() > 32 ||
                (*json)["full_name"].asString().size() > 120) {
                cb(json_error(drogon::k400BadRequest, "invalid_body",
                              "A valid challenge_token, id_number, and full_name are required"));
                return;
            }

            const std::string challenge = (*json)["challenge_token"].asString();
            const std::string id_number = (*json)["id_number"].asString();
            const std::string full_name = (*json)["full_name"].asString();
            const std::string challenge_key = "attendance:challenge:" + challenge;
            auto redis = drogon::app().getFastRedisClient();
            redis->execCommandAsync(
                [cb, id_number, full_name, challenge_key, redis](
                    const drogon::nosql::RedisResult& challenge_result) {
                    if (challenge_result.isNil()) {
                        cb(json_error(drogon::k401Unauthorized,
                                      "invalid_or_expired_challenge",
                                      "The check-in form has expired. Scan the current QR code again"));
                        return;
                    }
                    const std::string session_id = challenge_result.asString();
                    if (!attendance_detail::is_uuid(session_id)) {
                        cb(json_error(drogon::k401Unauthorized,
                                      "invalid_or_expired_challenge",
                                      "The check-in challenge is invalid"));
                        return;
                    }

                    auto db = drogon::app().getFastDbClient();
                    db->execSqlAsync(
                        "SELECT "
                        "  EXISTS(SELECT 1 FROM attendance_sessions WHERE id = $1::uuid) "
                        "      AS session_exists, "
                        "  EXISTS(SELECT 1 FROM attendance_sessions "
                        "         WHERE id = $1::uuid AND closed_at IS NULL) AS session_open, "
                        "  (SELECT id::text FROM users "
                        "   WHERE id_number = $2 AND role = 'student' "
                        "     AND lower(regexp_replace(btrim(name), '[[:space:]]+', ' ', 'g')) "
                        "       = lower(regexp_replace(btrim($3), '[[:space:]]+', ' ', 'g')) "
                        "   LIMIT 1) AS student_id",
                        [cb, session_id, id_number, full_name, challenge_key, redis, db](
                            const drogon::orm::Result& check) {
                            if (!check[0]["session_exists"].as<bool>()) {
                                cb(json_error(drogon::k404NotFound,
                                              "attendance_session_not_found",
                                              "Attendance session was not found"));
                                return;
                            }
                            if (!check[0]["session_open"].as<bool>()) {
                                cb(json_error(drogon::k409Conflict,
                                              "attendance_session_closed",
                                              "This attendance session is closed"));
                                return;
                            }
                            if (check[0]["student_id"].isNull()) {
                                cb(json_error(drogon::k401Unauthorized,
                                              "student_identity_not_verified",
                                              "The student ID number and full name could not be verified"));
                                return;
                            }

                            const std::string student_id =
                                check[0]["student_id"].as<std::string>();
                            redis->execCommandAsync(
                                [cb, session_id, student_id, id_number, full_name, db](
                                    const drogon::nosql::RedisResult& consumed) {
                                    if (consumed.isNil() ||
                                        consumed.asString() != session_id) {
                                        cb(json_error(drogon::k401Unauthorized,
                                                      "invalid_or_expired_challenge",
                                                      "The check-in form has expired. Scan the current QR code again"));
                                        return;
                                    }

                                    db->execSqlAsync(
                                        "WITH open_session AS MATERIALIZED ("
                                        "  SELECT id FROM attendance_sessions "
                                        "  WHERE id = $1::uuid AND closed_at IS NULL "
                                        "  FOR UPDATE"
                                        "), matching_student AS MATERIALIZED ("
                                        "  SELECT id FROM users "
                                        "  WHERE id = $2::uuid AND id_number = $3 "
                                        "    AND role = 'student' "
                                        "    AND lower(regexp_replace(btrim(name), "
                                        "      '[[:space:]]+', ' ', 'g')) "
                                        "      = lower(regexp_replace(btrim($4), "
                                        "      '[[:space:]]+', ' ', 'g'))"
                                        "), inserted AS ("
                                        "  INSERT INTO attendance (session_id, student_id) "
                                        "  SELECT open_session.id, matching_student.id "
                                        "  FROM open_session CROSS JOIN matching_student "
                                        "  ON CONFLICT DO NOTHING "
                                        "  RETURNING scanned_at::text"
                                        ") "
                                        "SELECT "
                                        "  EXISTS(SELECT 1 FROM open_session) AS session_open, "
                                        "  EXISTS(SELECT 1 FROM matching_student) AS identity_valid, "
                                        "  (SELECT scanned_at FROM inserted LIMIT 1) AS scanned_at, "
                                        "  EXISTS(SELECT 1 FROM attendance "
                                        "         WHERE session_id = $1::uuid "
                                        "           AND student_id = $2::uuid) AS already_scanned",
                                        [cb](const drogon::orm::Result& inserted) {
                                            if (!inserted[0]["session_open"].as<bool>()) {
                                                cb(json_error(drogon::k409Conflict,
                                                              "attendance_session_closed",
                                                              "This attendance session is closed"));
                                                return;
                                            }
                                            if (!inserted[0]["identity_valid"].as<bool>()) {
                                                cb(json_error(drogon::k401Unauthorized,
                                                              "student_identity_not_verified",
                                                              "The student ID number and full name could not be verified"));
                                                return;
                                            }
                                            if (inserted[0]["scanned_at"].isNull()) {
                                                if (inserted[0]["already_scanned"].as<bool>()) {
                                                    cb(json_error(drogon::k409Conflict,
                                                                  "already_scanned",
                                                                  "Attendance has already been recorded for this session"));
                                                } else {
                                                    cb(json_error(drogon::k500InternalServerError,
                                                                  "attendance_write_failed",
                                                                  "Could not record attendance"));
                                                }
                                                return;
                                            }

                                            Json::Value body;
                                            body["status"] = "recorded";
                                            body["scanned_at"] =
                                                inserted[0]["scanned_at"].as<std::string>();
                                            auto resp =
                                                drogon::HttpResponse::newHttpJsonResponse(body);
                                            resp->setStatusCode(drogon::k201Created);
                                            cb(resp);
                                        },
                                        [cb](const drogon::orm::DrogonDbException&) {
                                            cb(json_error(drogon::k500InternalServerError,
                                                          "db_error",
                                                          "Could not record attendance"));
                                        },
                                        session_id, student_id, id_number, full_name
                                    );
                                },
                                [cb](const std::exception&) {
                                    cb(attendance_detail::redis_error());
                                },
                                "GETDEL %s",
                                challenge_key.c_str()
                            );
                        },
                        [cb](const drogon::orm::DrogonDbException&) {
                            cb(json_error(drogon::k500InternalServerError, "db_error",
                                          "Could not verify student identity"));
                        },
                        session_id, id_number, full_name
                    );
                },
                [cb](const std::exception&) {
                    cb(attendance_detail::redis_error());
                },
                "GET %s",
                challenge_key.c_str()
            );
        },
        {drogon::Post}
    );

    // POST /api/v1/attendance/sessions/{1}/close
    app.registerHandler(
        "/api/v1/attendance/sessions/{1}/close",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb,
           const std::string& session_id) {
            auto claims = extract_bearer_claims(req, RuntimeState::instance().jwt_secret);
            if (!claims) {
                cb(json_error(drogon::k401Unauthorized, "unauthorized",
                              "Missing or invalid token"));
                return;
            }
            if (!attendance_detail::assigned_lecturer(*claims)) {
                cb(json_error(drogon::k403Forbidden, "forbidden",
                              "Only lecturers can close attendance sessions"));
                return;
            }
            if (!is_uuid(session_id)) {
                cb(json_error(drogon::k400BadRequest, "invalid_session_id",
                              "session_id must be a UUID"));
                return;
            }

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "UPDATE attendance_sessions s "
                "SET closed_at = COALESCE(s.closed_at, now()) "
                "FROM course_lecturers cl "
                "WHERE s.id = $1::uuid AND cl.course_id = s.course_id "
                "  AND cl.user_id = $2::uuid "
                "RETURNING s.id::text, s.closed_at::text",
                [cb](const drogon::orm::Result& r) {
                    if (r.empty()) {
                        cb(json_error(drogon::k404NotFound, "attendance_session_not_found",
                                      "Attendance session was not found"));
                        return;
                    }
                    Json::Value body;
                    body["session_id"] = r[0]["id"].as<std::string>();
                    body["closed_at"] = r[0]["closed_at"].as<std::string>();
                    cb(drogon::HttpResponse::newHttpJsonResponse(body));
                },
                [cb](const drogon::orm::DrogonDbException&) {
                    cb(json_error(drogon::k500InternalServerError, "db_error",
                                  "Could not close attendance session"));
                },
                session_id, claims->sub
            );
        },
        {drogon::Post}
    );
}

} // namespace sen322
