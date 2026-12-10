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
    // Accounts must be provisioned from a trusted source.
    app.registerHandler(
        "/api/v1/auth/register",
        [](const drogon::HttpRequestPtr&,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            cb(json_error(drogon::k403Forbidden, "account_provisioning_required",
                          "Accounts must be provisioned from a trusted source"));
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
