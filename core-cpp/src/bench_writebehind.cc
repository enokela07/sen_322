#include "state/startup.hpp"
#include "workers/flush_worker.hpp"

#include <libpq-fe.h>
#include <sw/redis++/redis++.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

struct PgConnDeleter {
    void operator()(PGconn* c) const { if (c) PQfinish(c); }
};
struct PgResDeleter {
    void operator()(PGresult* r) const { if (r) PQclear(r); }
};
using PgConnPtr = std::unique_ptr<PGconn, PgConnDeleter>;
using PgResPtr = std::unique_ptr<PGresult, PgResDeleter>;

std::string fast_uuid_v4(std::mt19937_64& rng) {
    uint64_t a = rng();
    uint64_t b = rng();
    a = (a & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    b = (b & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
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

void reset_benchmark_state(PGconn* pg, sw::redis::Redis& redis) {
    PgResPtr r1(PQexec(pg, "TRUNCATE TABLE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"));
    if (!r1 || PQresultStatus(r1.get()) != PGRES_COMMAND_OK) {
        throw std::runtime_error(std::string("Reset SQL failed: ") + PQerrorMessage(pg));
    }
    redis.del("reg:stream");
}

struct BenchSummary {
    std::string name;
    std::size_t total_reqs = 0;
    std::size_t pending = 0;
    std::size_t course_full = 0;
    std::size_t already_enrolled = 0;
    std::size_t errors = 0;
    double burst_sec = 0.0;
    double rps = 0.0;
    double p50_us = 0.0;
    double p95_us = 0.0;
    double p99_us = 0.0;
    double catchup_ms = 0.0;
    long long pg_enrollments = 0;
    long long pg_seats_taken = 0;
    long long pg_oversells = 0;
};

BenchSummary run_scenario(
    const std::string& name,
    PGconn* pg,
    const std::vector<std::string>& students,
    const std::vector<std::string>& courses,
    bool single_hot_course,
    int num_threads
) {
    sw::redis::Redis admin_redis("tcp://127.0.0.1:6379");
    reset_benchmark_state(pg, admin_redis);

    sen322::StartupConfig scfg;
    auto hydrated = sen322::hydrate_redis(scfg);

    sen322::FlushWorkerConfig wcfg;
    wcfg.batch_size = 200;
    wcfg.block_ms = std::chrono::milliseconds(50);
    sen322::FlushWorker worker(wcfg);
    worker.start();

    const std::size_t total = students.size();
    std::vector<double> latencies_us(total, 0.0);

    std::atomic<std::size_t> pending{0};
    std::atomic<std::size_t> course_full{0};
    std::atomic<std::size_t> already_enrolled{0};
    std::atomic<std::size_t> errors{0};

    auto t_start = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&, t]() {
            sw::redis::Redis r("tcp://127.0.0.1:6379");
            std::mt19937_64 rng(0x9E3779B97F4A7C15ULL ^ static_cast<uint64_t>(t + 1));

            const std::size_t begin = (total * t) / num_threads;
            const std::size_t end = (total * (t + 1)) / num_threads;

            for (std::size_t i = begin; i < end; ++i) {
                const std::string& student_id = students[i];
                const std::string& course_id = single_hot_course ? courses[0] : courses[i % courses.size()];
                const std::string req_id = fast_uuid_v4(rng);

                const std::string keys[3] = {
                    "seats:" + course_id,
                    "enrolled:" + course_id,
                    "reg:stream"
                };
                const std::string args[3] = {course_id, student_id, req_id};

                auto r0 = std::chrono::steady_clock::now();
                try {
                    std::string reply = r.evalsha<std::string>(
                        hydrated.lua_sha,
                        std::begin(keys), std::end(keys),
                        std::begin(args), std::end(args)
                    );
                    if (reply == "pending") pending.fetch_add(1, std::memory_order_relaxed);
                    else if (reply == "course_full") course_full.fetch_add(1, std::memory_order_relaxed);
                    else if (reply == "already_enrolled") already_enrolled.fetch_add(1, std::memory_order_relaxed);
                    else errors.fetch_add(1, std::memory_order_relaxed);
                } catch (...) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                }
                auto r1 = std::chrono::steady_clock::now();
                latencies_us[i] = std::chrono::duration<double, std::micro>(r1 - r0).count();
            }
        });
    }

    for (auto& th : threads) th.join();
    auto t_burst_end = std::chrono::steady_clock::now();

    // Wait for FlushWorker to drain all accepted events into Postgres.
    const std::size_t expected_acks = pending.load();
    while (worker.stats().events_acked < expected_acks) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto t_caught_up = std::chrono::steady_clock::now();
    worker.stop();

    std::sort(latencies_us.begin(), latencies_us.end());
    auto pct = [&](double p) {
        std::size_t idx = static_cast<std::size_t>(p * static_cast<double>(latencies_us.size() - 1));
        return latencies_us[idx];
    };

    BenchSummary s;
    s.name = name;
    s.total_reqs = total;
    s.pending = pending.load();
    s.course_full = course_full.load();
    s.already_enrolled = already_enrolled.load();
    s.errors = errors.load() + worker.stats().errors;
    s.burst_sec = std::chrono::duration<double>(t_burst_end - t_start).count();
    s.rps = static_cast<double>(total) / s.burst_sec;
    s.p50_us = pct(0.50);
    s.p95_us = pct(0.95);
    s.p99_us = pct(0.99);
    s.catchup_ms = std::chrono::duration<double, std::milli>(t_caught_up - t_burst_end).count();

    PgResPtr q(PQexec(pg, R"SQL(
        SELECT
            (SELECT count(*) FROM enrollments),
            (SELECT coalesce(sum(seats_taken), 0) FROM courses),
            (SELECT count(*) FROM courses WHERE seats_taken > capacity)
    )SQL"));
    if (q && PQresultStatus(q.get()) == PGRES_TUPLES_OK) {
        s.pg_enrollments = std::stoll(PQgetvalue(q.get(), 0, 0));
        s.pg_seats_taken = std::stoll(PQgetvalue(q.get(), 0, 1));
        s.pg_oversells = std::stoll(PQgetvalue(q.get(), 0, 2));
    }
    return s;
}

void print_summary(const BenchSummary& s) {
    const double fail_pct = (100.0 * static_cast<double>(s.errors)) / static_cast<double>(s.total_reqs);
    std::cout << "\n=== " << s.name << " ===\n"
              << std::fixed << std::setprecision(2)
              << "  Requests:         " << s.total_reqs << " in " << s.burst_sec << "s (" << s.rps << " req/s)\n"
              << "  Latency (us):     p50=" << s.p50_us << "  p95=" << s.p95_us << "  p99=" << s.p99_us << "\n"
              << "  Outcomes:         pending=" << s.pending
              << "  course_full=" << s.course_full
              << "  already=" << s.already_enrolled
              << "  errors=" << s.errors << " (" << fail_pct << "%)\n"
              << "  PG Catch-up Lag:  " << s.catchup_ms << " ms\n"
              << "  PG Verification:  enrollments=" << s.pg_enrollments
              << "  seats_taken=" << s.pg_seats_taken
              << "  oversells=" << s.pg_oversells << "\n";
}

} // namespace

int main() {
    try {
        PgConnPtr pg(PQconnectdb("host=127.0.0.1 port=5432 dbname=sen322 user=sen322 password=sen322pass"));
        if (!pg || PQstatus(pg.get()) != CONNECTION_OK) {
            throw std::runtime_error(std::string("PG connect failed: ") + PQerrorMessage(pg.get()));
        }

        std::vector<std::string> students;
        {
            PgResPtr r(PQexec(pg.get(), "SELECT id::text FROM users WHERE role = 'student'"));
            const int n = PQntuples(r.get());
            students.reserve(n);
            for (int i = 0; i < n; ++i) students.emplace_back(PQgetvalue(r.get(), i, 0));
        }

        std::vector<std::string> courses;
        {
            // Put SEN322 (500 seats) first so single_hot_course targets it.
            PgResPtr r(PQexec(pg.get(), "SELECT id::text FROM courses ORDER BY (code = 'SEN322') DESC, code ASC"));
            const int n = PQntuples(r.get());
            courses.reserve(n);
            for (int i = 0; i < n; ++i) courses.emplace_back(PQgetvalue(r.get(), i, 0));
        }

        std::cout << "Loaded " << students.size() << " students and " << courses.size() << " courses.\n";

        auto s1 = run_scenario("Test 1: 50,000 Students Across 50 Courses (8 threads)", pg.get(), students, courses, false, 8);
        print_summary(s1);

        auto s2 = run_scenario("Test 2: 50,000 Students Slamming 1 Course (SEN322, 500 seats, 8 threads)", pg.get(), students, courses, true, 8);
        print_summary(s2);

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Benchmark error: " << e.what() << "\n";
        return 1;
    }
}
