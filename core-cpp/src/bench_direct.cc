#include <libpq-fe.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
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

// Single-statement atomic direct-mode registration (same semantics as REG_MODE=direct):
// Updates seats_taken only if seats_taken < capacity AND inserts enrollment in one round-trip.
constexpr const char* kDirectRegSql = R"SQL(
WITH seat AS (
    UPDATE courses
    SET seats_taken = seats_taken + 1
    WHERE id = $1::uuid AND seats_taken < capacity
    RETURNING id
),
ins AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT id, $2::uuid, $3::uuid FROM seat
    ON CONFLICT DO NOTHING
    RETURNING id
)
SELECT (SELECT count(*) FROM seat) AS got_seat, (SELECT count(*) FROM ins) AS inserted
)SQL";

void run_direct_scenario(
    const std::string& name,
    PGconn* admin_pg,
    const std::vector<std::string>& students,
    const std::vector<std::string>& courses,
    bool single_hot_course,
    int num_conns
) {
    PgResPtr r1(PQexec(admin_pg, "TRUNCATE TABLE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"));
    if (!r1 || PQresultStatus(r1.get()) != PGRES_COMMAND_OK) {
        throw std::runtime_error(std::string("Reset failed: ") + PQerrorMessage(admin_pg));
    }

    const std::size_t total = students.size();
    std::vector<double> latencies_us(total, 0.0);
    std::atomic<std::size_t> enrolled{0};
    std::atomic<std::size_t> course_full{0};
    std::atomic<std::size_t> errors{0};

    auto t_start = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(num_conns);
    for (int t = 0; t < num_conns; ++t) {
        threads.emplace_back([&, t]() {
            PgConnPtr conn(PQconnectdb("host=127.0.0.1 port=5432 dbname=sen322 user=sen322 password=sen322pass"));
            if (!conn || PQstatus(conn.get()) != CONNECTION_OK) {
                errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            PgResPtr prep(PQprepare(conn.get(), "direct_reg", kDirectRegSql, 3, nullptr));
            if (!prep || PQresultStatus(prep.get()) != PGRES_COMMAND_OK) {
                errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            std::mt19937_64 rng(0xD1B54A32D192ED03ULL ^ static_cast<uint64_t>(t + 1));
            const std::size_t begin = (total * t) / num_conns;
            const std::size_t end = (total * (t + 1)) / num_conns;

            for (std::size_t i = begin; i < end; ++i) {
                const std::string& student_id = students[i];
                const std::string& course_id = single_hot_course ? courses[0] : courses[i % courses.size()];
                const std::string req_id = fast_uuid_v4(rng);
                const char* params[3] = {course_id.c_str(), student_id.c_str(), req_id.c_str()};

                auto r0 = std::chrono::steady_clock::now();
                PgResPtr res(PQexecPrepared(conn.get(), "direct_reg", 3, params, nullptr, nullptr, 0));
                auto r1 = std::chrono::steady_clock::now();
                latencies_us[i] = std::chrono::duration<double, std::micro>(r1 - r0).count();

                if (!res || PQresultStatus(res.get()) != PGRES_TUPLES_OK) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                } else {
                    int got_seat = std::stoi(PQgetvalue(res.get(), 0, 0));
                    int ins = std::stoi(PQgetvalue(res.get(), 0, 1));
                    if (got_seat == 1 && ins == 1) enrolled.fetch_add(1, std::memory_order_relaxed);
                    else course_full.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    for (auto& th : threads) th.join();
    auto t_end = std::chrono::steady_clock::now();

    std::sort(latencies_us.begin(), latencies_us.end());
    auto pct = [&](double p) {
        return latencies_us[static_cast<std::size_t>(p * static_cast<double>(latencies_us.size() - 1))];
    };

    const double elapsed = std::chrono::duration<double>(t_end - t_start).count();
    const double rps = static_cast<double>(total) / elapsed;

    PgResPtr q(PQexec(admin_pg, R"SQL(
        SELECT
            (SELECT count(*) FROM enrollments),
            (SELECT coalesce(sum(seats_taken), 0) FROM courses),
            (SELECT count(*) FROM courses WHERE seats_taken > capacity)
    )SQL"));

    std::cout << "\n=== " << name << " ===\n"
              << std::fixed << std::setprecision(2)
              << "  Requests:         " << total << " in " << elapsed << "s (" << rps << " req/s)\n"
              << "  Latency (ms):     p50=" << pct(0.50) / 1000.0
              << "  p95=" << pct(0.95) / 1000.0
              << "  p99=" << pct(0.99) / 1000.0 << "\n"
              << "  Outcomes:         enrolled=" << enrolled.load()
              << "  course_full=" << course_full.load()
              << "  errors=" << errors.load() << "\n"
              << "  PG Verification:  enrollments=" << PQgetvalue(q.get(), 0, 0)
              << "  seats_taken=" << PQgetvalue(q.get(), 0, 1)
              << "  oversells=" << PQgetvalue(q.get(), 0, 2) << "\n";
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
            PgResPtr r(PQexec(pg.get(), "SELECT id::text FROM courses ORDER BY (code = 'SEN322') DESC, code ASC"));
            const int n = PQntuples(r.get());
            courses.reserve(n);
            for (int i = 0; i < n; ++i) courses.emplace_back(PQgetvalue(r.get(), i, 0));
        }

        run_direct_scenario("Direct PG Test 1: 50,000 Students Across 50 Courses (20 PG conns)", pg.get(), students, courses, false, 20);
        run_direct_scenario("Direct PG Test 2: 50,000 Students Slamming 1 Course (SEN322, 500 seats, 20 PG conns)", pg.get(), students, courses, true, 20);

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Direct benchmark error: " << e.what() << "\n";
        return 1;
    }
}
