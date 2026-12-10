#include "state/startup.hpp"
#include "workers/flush_worker.hpp"

#include <hiredis/async.h>
#include <hiredis/hiredis.h>
#include <libpq-fe.h>
#include <sw/redis++/redis++.h>
#include <sys/epoll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct PgConnDeleter { void operator()(PGconn* c) const { if (c) PQfinish(c); } };
struct PgResDeleter { void operator()(PGresult* r) const { if (r) PQclear(r); } };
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

struct EpollConn {
    int epfd = -1;
    redisAsyncContext* ac = nullptr;
    uint32_t mask = 0;
    bool added = false;
    bool disconnected = false;
    int in_flight = 0;
    int max_in_flight = 32;
    std::size_t next_idx = 0;
    std::size_t end_idx = 0;
    std::mt19937_64 rng;

    const std::string* lua_sha = nullptr;
    const std::vector<std::string>* students = nullptr;
    const std::vector<std::string>* courses = nullptr;
    bool single_hot_course = false;
    std::vector<double>* latencies_us = nullptr;

    std::atomic<std::size_t>* pending = nullptr;
    std::atomic<std::size_t>* course_full = nullptr;
    std::atomic<std::size_t>* already = nullptr;
    std::atomic<std::size_t>* errors = nullptr;
    std::atomic<std::size_t>* completed = nullptr;
};

struct ReqCtx {
    EpollConn* ec;
    std::size_t idx;
    std::chrono::steady_clock::time_point t0;
};

void epoll_update(EpollConn* ec) {
    if (!ec->ac || ec->ac->c.fd < 0) return;
    epoll_event ev{};
    ev.events = ec->mask;
    ev.data.ptr = ec;
    if (!ec->added) {
        if (epoll_ctl(ec->epfd, EPOLL_CTL_ADD, ec->ac->c.fd, &ev) == 0) {
            ec->added = true;
        }
    } else if (ec->mask == 0) {
        epoll_ctl(ec->epfd, EPOLL_CTL_DEL, ec->ac->c.fd, nullptr);
        ec->added = false;
    } else {
        epoll_ctl(ec->epfd, EPOLL_CTL_MOD, ec->ac->c.fd, &ev);
    }
}

void ev_add_read(void* priv) { auto* ec = static_cast<EpollConn*>(priv); ec->mask |= EPOLLIN; epoll_update(ec); }
void ev_del_read(void* priv) { auto* ec = static_cast<EpollConn*>(priv); ec->mask &= ~EPOLLIN; epoll_update(ec); }
void ev_add_write(void* priv) { auto* ec = static_cast<EpollConn*>(priv); ec->mask |= EPOLLOUT; epoll_update(ec); }
void ev_del_write(void* priv) { auto* ec = static_cast<EpollConn*>(priv); ec->mask &= ~EPOLLOUT; epoll_update(ec); }
void ev_cleanup(void* priv) {
    auto* ec = static_cast<EpollConn*>(priv);
    if (ec->added && ec->ac && ec->ac->c.fd >= 0) {
        epoll_ctl(ec->epfd, EPOLL_CTL_DEL, ec->ac->c.fd, nullptr);
    }
    ec->added = false;
    ec->mask = 0;
}

void pump_commands(EpollConn* ec);

void on_reply(redisAsyncContext* /*ac*/, void* r, void* privdata) {
    auto* rctx = static_cast<ReqCtx*>(privdata);
    EpollConn* ec = rctx->ec;
    auto t1 = std::chrono::steady_clock::now();
    (*ec->latencies_us)[rctx->idx] = std::chrono::duration<double, std::micro>(t1 - rctx->t0).count();
    delete rctx;

    ec->in_flight--;
    auto* reply = static_cast<redisReply*>(r);
    if (!reply || reply->type != REDIS_REPLY_STRING) {
        ec->errors->fetch_add(1, std::memory_order_relaxed);
    } else if (std::strcmp(reply->str, "pending") == 0) {
        ec->pending->fetch_add(1, std::memory_order_relaxed);
    } else if (std::strcmp(reply->str, "course_full") == 0) {
        ec->course_full->fetch_add(1, std::memory_order_relaxed);
    } else if (std::strcmp(reply->str, "already_enrolled") == 0) {
        ec->already->fetch_add(1, std::memory_order_relaxed);
    } else {
        ec->errors->fetch_add(1, std::memory_order_relaxed);
    }
    ec->completed->fetch_add(1, std::memory_order_relaxed);

    pump_commands(ec);
}

void pump_commands(EpollConn* ec) {
    while (!ec->disconnected && ec->in_flight < ec->max_in_flight && ec->next_idx < ec->end_idx) {
        const std::size_t i = ec->next_idx++;
        const std::string& student_id = (*ec->students)[i];
        const std::string& course_id = ec->single_hot_course
            ? (*ec->courses)[0]
            : (*ec->courses)[i % ec->courses->size()];
        const std::string req_id = fast_uuid_v4(ec->rng);
        const std::string seats_key = "seats:" + course_id;
        const std::string enrolled_key = "enrolled:" + course_id;

        const char* argv[9] = {
            "EVALSHA",
            ec->lua_sha->c_str(),
            "3",
            seats_key.c_str(),
            enrolled_key.c_str(),
            "reg:stream",
            course_id.c_str(),
            student_id.c_str(),
            req_id.c_str(),
        };
        const size_t argvlen[9] = {
            7,
            ec->lua_sha->size(),
            1,
            seats_key.size(),
            enrolled_key.size(),
            10,
            course_id.size(),
            student_id.size(),
            req_id.size(),
        };

        auto* rctx = new ReqCtx{ec, i, std::chrono::steady_clock::now()};
        if (redisAsyncCommandArgv(ec->ac, on_reply, rctx, 9, argv, argvlen) == REDIS_OK) {
            ec->in_flight++;
        } else {
            delete rctx;
            ec->errors->fetch_add(1, std::memory_order_relaxed);
            ec->completed->fetch_add(1, std::memory_order_relaxed);
            ec->disconnected = true;
            break;
        }
    }
}

void on_disconnect(const redisAsyncContext* ac, int /*status*/) {
    auto* ec = static_cast<EpollConn*>(ac->ev.data);
    ec->disconnected = true;
    // Account for any remaining unsent items as errors.
    while (ec->next_idx < ec->end_idx) {
        ec->next_idx++;
        ec->errors->fetch_add(1, std::memory_order_relaxed);
        ec->completed->fetch_add(1, std::memory_order_relaxed);
    }
}

void run_async_scenario(
    const std::string& name,
    PGconn* pg,
    const std::vector<std::string>& students,
    const std::vector<std::string>& courses,
    bool single_hot_course,
    int num_threads,
    int conns_per_thread,
    int max_in_flight,
    bool kill_redis_mid_burst
) {
    {
        PgResPtr r1(PQexec(pg, "TRUNCATE TABLE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"));
        if (!r1 || PQresultStatus(r1.get()) != PGRES_COMMAND_OK) {
            throw std::runtime_error(std::string("Reset SQL failed: ") + PQerrorMessage(pg));
        }
        sw::redis::Redis admin("tcp://127.0.0.1:6379");
        admin.del("reg:stream");
    }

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
    std::atomic<std::size_t> already{0};
    std::atomic<std::size_t> errors{0};
    std::atomic<std::size_t> completed{0};

    std::thread killer;
    if (kill_redis_mid_burst) {
        killer = std::thread([&]() {
            while (pending.load(std::memory_order_relaxed) < 15000 &&
                   completed.load(std::memory_order_relaxed) < total) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (completed.load(std::memory_order_relaxed) < total) {
                std::cout << "  [CHAOS] Killing Redis mid-burst at pending=" << pending.load() << "...\n";
                std::ignore = std::system("docker kill sen322-redis >/dev/null 2>&1");
            }
        });
    }

    auto t_start = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    const int total_conns = num_threads * conns_per_thread;

    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&, t]() {
            int epfd = epoll_create1(0);
            std::vector<std::unique_ptr<EpollConn>> conns;
            conns.reserve(conns_per_thread);

            for (int c = 0; c < conns_per_thread; ++c) {
                int global_c = t * conns_per_thread + c;
                auto ec = std::make_unique<EpollConn>();
                ec->epfd = epfd;
                ec->max_in_flight = max_in_flight;
                ec->next_idx = (total * global_c) / total_conns;
                ec->end_idx = (total * (global_c + 1)) / total_conns;
                ec->rng.seed(0x9E3779B97F4A7C15ULL ^ static_cast<uint64_t>(global_c + 1));
                ec->lua_sha = &hydrated.lua_sha;
                ec->students = &students;
                ec->courses = &courses;
                ec->single_hot_course = single_hot_course;
                ec->latencies_us = &latencies_us;
                ec->pending = &pending;
                ec->course_full = &course_full;
                ec->already = &already;
                ec->errors = &errors;
                ec->completed = &completed;

                ec->ac = redisAsyncConnect("127.0.0.1", 6379);
                if (!ec->ac || ec->ac->err) {
                    ec->disconnected = true;
                    continue;
                }
                ec->ac->ev.data = ec.get();
                ec->ac->ev.addRead = ev_add_read;
                ec->ac->ev.delRead = ev_del_read;
                ec->ac->ev.addWrite = ev_add_write;
                ec->ac->ev.delWrite = ev_del_write;
                ec->ac->ev.cleanup = ev_cleanup;
                redisAsyncSetDisconnectCallback(ec->ac, on_disconnect);

                pump_commands(ec.get());
                conns.push_back(std::move(ec));
            }

            epoll_event events[64];
            while (true) {
                bool any_active = false;
                for (auto& ec : conns) {
                    if (!ec->disconnected && (ec->next_idx < ec->end_idx || ec->in_flight > 0)) {
                        any_active = true;
                        break;
                    }
                }
                if (!any_active) break;

                int n = epoll_wait(epfd, events, 64, 50);
                for (int i = 0; i < n; ++i) {
                    auto* ec = static_cast<EpollConn*>(events[i].data.ptr);
                    if (events[i].events & (EPOLLERR | EPOLLHUP)) {
                        if (!ec->disconnected) redisAsyncHandleRead(ec->ac);
                        continue;
                    }
                    if ((events[i].events & EPOLLIN) && !ec->disconnected) {
                        redisAsyncHandleRead(ec->ac);
                    }
                    if ((events[i].events & EPOLLOUT) && !ec->disconnected) {
                        redisAsyncHandleWrite(ec->ac);
                    }
                }
            }

            for (auto& ec : conns) {
                if (!ec->disconnected && ec->ac) {
                    redisAsyncDisconnect(ec->ac);
                }
            }
            close(epfd);
        });
    }

    for (auto& th : threads) th.join();
    if (killer.joinable()) killer.join();
    auto t_burst_end = std::chrono::steady_clock::now();

    if (kill_redis_mid_burst) {
        worker.stop();
        std::cout << "  [CHAOS] Restarting Redis from AOF (everysec)...\n";
        std::ignore = std::system("docker start sen322-redis >/dev/null 2>&1");
        for (int tries = 0; tries < 50; ++tries) {
            try {
                sw::redis::Redis r("tcp://127.0.0.1:6379");
                if (r.ping() == "PONG") break;
            } catch (...) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        // Drain everything left in reg:stream (including previously delivered pending entries via XAUTOCLAIM/XPENDING or a fresh consumer).
        {
            sw::redis::Redis r("tcp://127.0.0.1:6379");
            try { r.xgroup_create("reg:stream", "recovery_group", "0", true); } catch (...) {}
        }
        sen322::FlushWorkerConfig rcfg;
        rcfg.group_name = "recovery_group";
        rcfg.consumer_name = "recovery-1";
        rcfg.batch_size = 200;
        rcfg.block_ms = std::chrono::milliseconds(50);
        sen322::FlushWorker recovery(rcfg);
        recovery.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        recovery.stop();

        PgResPtr q(PQexec(pg, "SELECT count(*) FROM enrollments"));
        long long persisted = std::stoll(PQgetvalue(q.get(), 0, 0));
        long long accepted = static_cast<long long>(pending.load());
        long long lost = accepted - persisted;

        std::cout << "\n=== " << name << " ===\n"
                  << "  Accepted before kill ('pending'): " << accepted << "\n"
                  << "  Failed during outage:             " << errors.load() << "\n"
                  << "  Persisted in Postgres after AOF:  " << persisted << "\n"
                  << "  LOST REGISTRATIONS (AOF window):  " << lost
                  << " (" << std::fixed << std::setprecision(2)
                  << (accepted > 0 ? (100.0 * lost / accepted) : 0.0) << "%)\n";
        return;
    }

    const std::size_t expected_acks = pending.load();
    while (worker.stats().events_acked < expected_acks) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto t_caught_up = std::chrono::steady_clock::now();
    worker.stop();

    std::sort(latencies_us.begin(), latencies_us.end());
    auto pct = [&](double p) {
        return latencies_us[static_cast<std::size_t>(p * static_cast<double>(latencies_us.size() - 1))];
    };

    const double burst_sec = std::chrono::duration<double>(t_burst_end - t_start).count();
    const double rps = static_cast<double>(total) / burst_sec;
    const double catchup_ms = std::chrono::duration<double, std::milli>(t_caught_up - t_burst_end).count();

    PgResPtr q(PQexec(pg, R"SQL(
        SELECT
            (SELECT count(*) FROM enrollments),
            (SELECT coalesce(sum(seats_taken), 0) FROM courses),
            (SELECT count(*) FROM courses WHERE seats_taken > capacity)
    )SQL"));

    std::cout << "\n=== " << name << " ===\n"
              << std::fixed << std::setprecision(2)
              << "  Requests:         " << total << " in " << burst_sec << "s (" << rps << " req/s)\n"
              << "  Latency (ms):     p50=" << pct(0.50) / 1000.0
              << "  p95=" << pct(0.95) / 1000.0
              << "  p99=" << pct(0.99) / 1000.0 << "\n"
              << "  Outcomes:         pending=" << pending.load()
              << "  course_full=" << course_full.load()
              << "  errors=" << errors.load() << "\n"
              << "  PG Catch-up Lag:  " << catchup_ms << " ms\n"
              << "  PG Verification:  enrollments=" << PQgetvalue(q.get(), 0, 0)
              << "  seats_taken=" << PQgetvalue(q.get(), 0, 1)
              << "  oversells=" << PQgetvalue(q.get(), 0, 2) << "\n";
}

} // namespace

int main(int argc, char** argv) {
    bool run_chaos = (argc > 1 && std::string(argv[1]) == "--kill-redis");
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

        if (!run_chaos) {
            run_async_scenario("Async Epoll Test 1: 50,000 Students Across 50 Courses (4 threads, 256 in-flight)", pg.get(), students, courses, false, 4, 2, 32, false);
            run_async_scenario("Async Epoll Test 2: 50,000 Students Slamming 1 Course (SEN322, 4 threads, 256 in-flight)", pg.get(), students, courses, true, 4, 2, 32, false);
        } else {
            run_async_scenario("Chaos Test: Kill Redis Mid-Burst (AOF everysec)", pg.get(), students, courses, false, 4, 2, 32, true);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Async benchmark error: " << e.what() << "\n";
        return 1;
    }
}
