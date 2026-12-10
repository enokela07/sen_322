#pragma once

#include "auth/jwt.hpp"
#include "config.hpp"

#include <drogon/drogon.h>

#include <string>

namespace sen322 {

inline drogon::HttpResponsePtr json_error(drogon::HttpStatusCode code,
                                          const std::string& err_code,
                                          const std::string& msg) {
    Json::Value body;
    body["error"] = err_code;
    body["message"] = msg;
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    return resp;
}

inline void register_auth_routes(drogon::HttpAppFramework& app) {
    // POST /api/v1/auth/register
    app.registerHandler(
        "/api/v1/auth/register",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto json = req->getJsonObject();
            if (!json || !json->isMember("name") || !json->isMember("email") ||
                !json->isMember("password") || !json->isMember("role")) {
                cb(json_error(drogon::k400BadRequest, "invalid_body",
                              "Required fields: name, email, password, role"));
                return;
            }

            const std::string name = (*json)["name"].asString();
            const std::string email = (*json)["email"].asString();
            const std::string password = (*json)["password"].asString();
            const std::string role = (*json)["role"].asString();

            if (role != "student" && role != "lecturer" && role != "admin") {
                cb(json_error(drogon::k400BadRequest, "invalid_role",
                              "role must be student, lecturer, or admin"));
                return;
            }

            const std::string pw_hash = hash_password(password);
            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "INSERT INTO users (role, name, email, password_hash) "
                "VALUES ($1, $2, $3, $4) RETURNING id::text, name, email, role",
                [cb](const drogon::orm::Result& r) {
                    Json::Value body;
                    body["id"] = r[0]["id"].as<std::string>();
                    body["name"] = r[0]["name"].as<std::string>();
                    body["email"] = r[0]["email"].as<std::string>();
                    body["role"] = r[0]["role"].as<std::string>();
                    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
                    resp->setStatusCode(drogon::k201Created);
                    cb(resp);
                },
                [cb](const drogon::orm::DrogonDbException& e) {
                    std::string msg = e.base().what();
                    if (msg.find("unique") != std::string::npos ||
                        msg.find("duplicate") != std::string::npos) {
                        cb(json_error(drogon::k409Conflict, "email_exists",
                                      "Email already registered"));
                    } else {
                        cb(json_error(drogon::k500InternalServerError, "db_error", msg));
                    }
                },
                role, name, email, pw_hash
            );
        },
        {drogon::Post}
    );

    // POST /api/v1/auth/login
    app.registerHandler(
        "/api/v1/auth/login",
        [](const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto json = req->getJsonObject();
            if (!json || !json->isMember("email") || !json->isMember("password")) {
                cb(json_error(drogon::k400BadRequest, "invalid_body",
                              "Required fields: email, password"));
                return;
            }

            const std::string email = (*json)["email"].asString();
            const std::string password = (*json)["password"].asString();

            auto db = drogon::app().getFastDbClient();
            db->execSqlAsync(
                "SELECT id::text, name, role, password_hash FROM users WHERE email = $1",
                [cb, password](const drogon::orm::Result& r) {
                    if (r.empty()) {
                        cb(json_error(drogon::k401Unauthorized, "invalid_credentials",
                                      "Invalid email or password"));
                        return;
                    }
                    const std::string stored = r[0]["password_hash"].as<std::string>();
                    if (!verify_password(password, stored)) {
                        cb(json_error(drogon::k401Unauthorized, "invalid_credentials",
                                      "Invalid email or password"));
                        return;
                    }
                    const std::string id = r[0]["id"].as<std::string>();
                    const std::string name = r[0]["name"].as<std::string>();
                    const std::string role = r[0]["role"].as<std::string>();

                    Json::Value body;
                    body["token"] = sign_jwt(id, role, RuntimeState::instance().jwt_secret);
                    body["user"]["id"] = id;
                    body["user"]["name"] = name;
                    body["user"]["role"] = role;
                    cb(drogon::HttpResponse::newHttpJsonResponse(body));
                },
                [cb](const drogon::orm::DrogonDbException& e) {
                    cb(json_error(drogon::k500InternalServerError, "db_error", e.base().what()));
                },
                email
            );
        },
        {drogon::Post}
    );
}

} // namespace sen322
