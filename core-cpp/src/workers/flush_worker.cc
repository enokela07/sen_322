#include "workers/flush_worker.hpp"

#include <libpq-fe.h>
#include <sw/redis++/redis++.h>

#include <chrono>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sen322 {
namespace {

struct PgConnDeleter {
    void operator()(PGconn* conn) const {
        if (conn) PQfinish(conn);
    }
};

struct PgResultDeleter {
    void operator()(PGresult* res) const {
        if (res) PQclear(res);
    }
};

using PgConnPtr = std::unique_ptr<PGconn, PgConnDeleter>;
using PgResultPtr = std::unique_ptr<PGresult, PgResultDeleter>;

using FieldMap = std::unordered_map<std::string, std::string>;
using EntryItem = std::pair<std::string, sw::redis::Optional<FieldMap>>;
using StreamItem = std::pair<std::string, std::vector<EntryItem>>;

template <typename Getter>
std::string build_uuid_array(const std::vector<FlushEvent>& batch, Getter&& getter) {
    std::string out;
    out.reserve(batch.size() * 37 + 2);
    out.push_back('{');
    for (std::size_t i = 0; i < batch.size(); ++i) {
        if (i > 0) out.push_back(',');
        out.append(getter(batch[i]));
    }
    out.push_back('}');
    return out;
}

constexpr const char* kBatchFlushSql = R"SQL(
WITH inserted AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT * FROM unnest($1::uuid[], $2::uuid[], $3::uuid[])
    ON CONFLICT DO NOTHING
    RETURNING course_id
),
counts AS (
    SELECT course_id, COUNT(*)::int AS delta
    FROM inserted
    GROUP BY course_id
)
UPDATE courses c
SET seats_taken = c.seats_taken + counts.delta
FROM counts
WHERE c.id = counts.course_id
)SQL";

} // namespace

FlushWorker::FlushWorker(FlushWorkerConfig cfg) : cfg_(std::move(cfg)) {}

FlushWorker::~FlushWorker() {
    stop();
}

void FlushWorker::start() {
    if (thread_.joinable()) return;
    thread_ = std::jthread([this](std::stop_token st) { run(st); });
}

void FlushWorker::stop() {
    if (thread_.joinable()) {
        thread_.request_stop();
        thread_.join();
    }
}

FlushStats FlushWorker::stats() const noexcept {
    return {
        batches_flushed_.load(std::memory_order_relaxed),
        events_acked_.load(std::memory_order_relaxed),
        errors_.load(std::memory_order_relaxed),
    };
}

void FlushWorker::run(std::stop_token st) {
    PgConnPtr pg(PQconnectdb(cfg_.pg_conninfo.c_str()));
    if (!pg || PQstatus(pg.get()) != CONNECTION_OK) {
        std::cerr << "[FlushWorker] Postgres connection failed: "
                  << (pg ? PQerrorMessage(pg.get()) : "null conn") << "\n";
        errors_.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    sw::redis::ConnectionOptions opts;
    opts.host = "127.0.0.1";
    opts.port = 6379;
    opts.socket_timeout = cfg_.block_ms + std::chrono::milliseconds(2000);
    sw::redis::Redis redis(opts);

    std::vector<StreamItem> streams;
    std::vector<FlushEvent> batch;
    std::vector<std::string> ack_ids;
    batch.reserve(cfg_.batch_size);
    ack_ids.reserve(cfg_.batch_size);

    while (!st.stop_requested()) {
        streams.clear();
        batch.clear();
        ack_ids.clear();

        try {
            redis.xreadgroup(
                cfg_.group_name,
                cfg_.consumer_name,
                cfg_.stream_key,
                ">",
                cfg_.block_ms,
                static_cast<long long>(cfg_.batch_size),
                false,
                std::back_inserter(streams)
            );
        } catch (const sw::redis::Error& e) {
            errors_.fetch_add(1, std::memory_order_relaxed);
            std::cerr << "[FlushWorker] Redis xreadgroup error: " << e.what() << "\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        for (auto& [stream_name, entries] : streams) {
            (void)stream_name;
            for (auto& [entry_id, opt_fields] : entries) {
                if (!opt_fields) continue;
                auto& f = *opt_fields;
                batch.push_back(FlushEvent{
                    entry_id,
                    f["course_id"],
                    f["student_id"],
                    f["request_id"],
                });
                ack_ids.push_back(entry_id);
            }
        }

        if (batch.empty()) continue;

        if (flush_batch(pg.get(), batch)) {
            try {
                redis.xack(cfg_.stream_key, cfg_.group_name, ack_ids.begin(), ack_ids.end());
                batches_flushed_.fetch_add(1, std::memory_order_relaxed);
                events_acked_.fetch_add(ack_ids.size(), std::memory_order_relaxed);
            } catch (const sw::redis::Error& e) {
                errors_.fetch_add(1, std::memory_order_relaxed);
                std::cerr << "[FlushWorker] Redis xack error: " << e.what() << "\n";
            }
        } else {
            errors_.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}

bool FlushWorker::flush_batch(void* pg_conn, const std::vector<FlushEvent>& batch) {
    auto* conn = static_cast<PGconn*>(pg_conn);
    const std::string course_arr = build_uuid_array(batch, [](const FlushEvent& e) -> const std::string& { return e.course_id; });
    const std::string student_arr = build_uuid_array(batch, [](const FlushEvent& e) -> const std::string& { return e.student_id; });
    const std::string req_arr = build_uuid_array(batch, [](const FlushEvent& e) -> const std::string& { return e.request_id; });

    const char* params[3] = {course_arr.c_str(), student_arr.c_str(), req_arr.c_str()};
    PgResultPtr res(PQexecParams(conn, kBatchFlushSql, 3, nullptr, params, nullptr, nullptr, 0));

    if (!res || PQresultStatus(res.get()) != PGRES_COMMAND_OK) {
        std::cerr << "[FlushWorker] Postgres flush_batch error: "
                  << PQerrorMessage(conn) << "\n";
        return false;
    }
    return true;
}

} // namespace sen322
