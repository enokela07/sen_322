#include "config.hpp"
#include "handlers/auth_ctrl.hpp"
#include "handlers/attendance_ctrl.hpp"
#include "handlers/course_ctrl.hpp"
#include "state/startup.hpp"
#include "workers/flush_worker.hpp"

#include <drogon/drogon.h>

#include <iostream>
#include <memory>

int main(int argc, char** argv) {
    auto& state = sen322::RuntimeState::instance();
    try {
        state.load_from_env();
    } catch (const std::exception& e) {
        std::cerr << "[config] " << e.what() << "\n";
        return 1;
    }

    std::string config_path = "core-cpp/config.json";
    if (argc > 1) {
        config_path = argv[1];
    }

    std::unique_ptr<sen322::FlushWorker> flush_worker;

    if (state.reg_mode == "write-behind") {
        try {
            sen322::StartupConfig scfg;
            auto hydrated = sen322::hydrate_redis(scfg);
            state.lua_sha = hydrated.lua_sha;
            std::cout << "[startup] mode=write-behind  courses=" << hydrated.courses_hydrated
                      << "  enrollments=" << hydrated.enrollments_hydrated
                      << "  lua_sha=" << state.lua_sha << "\n";

            sen322::FlushWorkerConfig wcfg;
            flush_worker = std::make_unique<sen322::FlushWorker>(wcfg);
            flush_worker->start();
        } catch (const std::exception& e) {
            std::cerr << "[startup] Fatal error: " << e.what() << "\n";
            return 1;
        }
    } else {
        std::cout << "[startup] mode=direct (skipping Redis hydration & flush worker)\n";
    }

    drogon::app().registerHandler(
        "/health",
        [](const drogon::HttpRequestPtr&,
           std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            Json::Value body;
            body["status"] = "ok";
            body["reg_mode"] = sen322::RuntimeState::instance().reg_mode;
            auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
            cb(resp);
        },
        {drogon::Get}
    );

    drogon::app().registerHandler(
        "/metrics/stream-lag",
        [&flush_worker](const drogon::HttpRequestPtr&,
                        std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
            auto redis = drogon::app().getFastRedisClient();
            redis->execCommandAsync(
                [cb, &flush_worker](const drogon::nosql::RedisResult& r) {
                    Json::Value body;
                    body["stream_len"] = r.isNil() ? 0 : static_cast<Json::Int64>(r.asInteger());
                    if (flush_worker) {
                        auto st = flush_worker->stats();
                        body["batches_flushed"] = static_cast<Json::UInt64>(st.batches_flushed);
                        body["events_acked"] = static_cast<Json::UInt64>(st.events_acked);
                        body["worker_errors"] = static_cast<Json::UInt64>(st.errors);
                    }
                    cb(drogon::HttpResponse::newHttpJsonResponse(body));
                },
                [cb](const std::exception& e) {
                    Json::Value err;
                    err["error"] = "redis_error";
                    err["message"] = e.what();
                    auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
                    resp->setStatusCode(drogon::k503ServiceUnavailable);
                    cb(resp);
                },
                "XLEN %s",
                sen322::RuntimeState::instance().stream_key.c_str()
            );
        },
        {drogon::Get}
    );

    sen322::register_auth_routes(drogon::app());
    sen322::register_course_routes(drogon::app());
    sen322::register_attendance_routes(drogon::app());

    std::cout << "[server] Loading Drogon config: " << config_path << "\n";
    drogon::app().loadConfigFile(config_path);
    drogon::app().run();

    if (flush_worker) {
        flush_worker->stop();
    }
    return 0;
}
