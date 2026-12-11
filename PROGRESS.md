# SEN 322 — Build Plan & Progress Log

## Build Plan

### Phase 1 — Design & Contracts

- [x] Architecture & benchmark design (`system_architecture.md`)
- [x] Trimmed-down 8-table ERD (`erd.md`)
- [x] PostgreSQL SQL schema with indexes & constraints (`sql/schema.sql`)
- [x] API endpoint contract (shared across C++ core and teammate prototypes)
- [x] Project directory layout (`sql/`, `redis/`, `nginx/`, `k6/`, `core-cpp/`, `prototypes/`, `scripts/`)

### Phase 2 — Local Infrastructure & Tuning

- [x] Postgres + Redis (`appendonly yes`, `appendfsync everysec`) + Nginx config (`docker-compose.yml`, `nginx/nginx.conf`)
- [x] Seed script (50k student users, 50 courses, 100 lecturers — `sql/seed.sql`)
- [ ] Host tuning (`ulimit -n`, PG pool 20–50, Drogon threads = CPU cores)

### Phase 3 — Core C++ (Drogon) Backend

- [x] Project scaffold, config (`REG_MODE=write-behind | direct`), DB & Redis pools (`core-cpp/config.json`, `core-cpp/src/main.cc`)
- [x] Auth (JWT) & cached course list (`core-cpp/src/auth/jwt.hpp`, `auth_ctrl.hpp`, `course_ctrl.hpp`)
- [x] Registration endpoint:
    - [x] Startup hydration (`seats:{course}`, `enrolled:{course}` from Postgres — `core-cpp/src/state/startup.cc`)
    - [x] `write-behind` Lua script + `reg:stream` batch worker (batch 200, `ON CONFLICT DO NOTHING`, `XACK` — `core-cpp/src/workers/flush_worker.cc`)
    - [x] `direct` Postgres transaction baseline (`course_ctrl.hpp`)
- [x] Timetable background solver & live demo UI (`core-cpp/src/solver/scheduler.hpp`, `timetable_cli.cc`, `demo/index.html`)
- [x] Dynamic QR attendance in Drogon (`attendance:qr:{session}` 20s TTL, one-time challenge 300s, existing attendance PK)
- [x] Lecturer and student QR attendance pages (`web/`, React + TypeScript)
- [x] Isolated Docker Compose demo stack and demo-only roster (`ATTENDANCE_DEMO.md`)
- [ ] Grades CRUD & pre-signed S3/MinIO upload URLs

### Phase 4 — Benchmarking & Demo Prep

- [x] `k6` registration burst script (`k6/register_burst.js`, `scripts/gen_k6_data.py`, `scripts/run_k6_compare.sh`)
- [x] Measure throughput, p95/p99, error rate, stream lag, zero-oversell check
- [x] Fault test: kill Redis mid-burst & measure lost registrations
- [x] Teammate framework prototype comparison table (C++ Drogon vs FastAPI vs PHP-Apache)

---

## Progress Log

- **2026-12-10 (QR Attendance Demo):** Added the React lecturer dashboard and mobile student check-in page, assigned-course listing endpoint, rotating QR display, Lumis frontend branding, and Compose service wiring for isolated PostgreSQL/Redis/API/UI testing. Frontend production build and C++ server build pass. Full container/API end-to-end testing remains pending because Docker Desktop's engine is not running on this machine.
- **2026-12-09 (Setup & Schema):** Locked down single-node C++ (Drogon) + Redis write-behind + Postgres architecture (`system_architecture.md`) and 8-table ERD (`erd.md`). Set up directory layout, API contract (`api_contract.md`), PostgreSQL schema (`sql/schema.sql`), 50k seed (`sql/seed.sql`), Docker Compose + Nginx, and `redis/register.lua`.
- **2026-12-09 (Write-Behind Benchmark — Blocking 8 threads, batch=200):** Built `startup.cc`, `flush_worker.cc`, and `bench_writebehind.cc`.
  - *50k across 50 courses:* 14,225 req/s (3.51s), p95=1.00ms, p99=2.04ms, 0% errors, 3.34s PG catch-up lag, 44,500 enrollments, 0 oversells.
  - *50k slamming 1 course (SEN322, 500 seats):* 25,411 req/s (1.97s), p95=0.43ms, p99=0.99ms, 0% errors, 0.00ms PG lag, 500 enrollments, 0 oversells.
- **2026-12-09 (Direct PG Baseline — 20 conns, single-CTE prepared):** Built `bench_direct.cc`.
  - *50k across 50 courses:* 3,819 req/s (13.09s), p95=8.95ms, p99=10.97ms, 0% errors, 44,500 enrollments, 0 oversells.
  - *50k slamming 1 course (SEN322, 500 seats):* 13,369 req/s (3.74s), p95=1.56ms, p99=10.91ms, 0% errors, 500 enrollments, 0 oversells.
- **2026-12-10 (Async Epoll Redis + Chaos Test — 4 threads, 256 in-flight):** Built `bench_async_redis.cc` (native Linux `epoll` + `hiredis/async.h`).
  - *50k across 50 courses:* **39,355 req/s (1.27s)** — 10.3x faster than Direct PG, p95=8.97ms, p99=12.46ms, 0% errors, 4.20s PG catch-up lag, 44,500 enrollments, 0 oversells.
  - *50k slamming 1 course (SEN322, 500 seats):* **76,793 req/s (0.65s)** — 5.7x faster than Direct PG, p95=5.59ms, p99=13.91ms, 0% errors, 0.00ms PG lag, 500 enrollments, 0 oversells.
  - *Kill Redis mid-burst (AOF `everysec`):* 16,160 accepted before `docker kill`, 14,800 persisted in Postgres after AOF restart -> **1,360 lost (8.42%)** from the un-fsynced AOF window; 0 duplicates / 0 oversells.
- **2026-12-10 (Drogon HTTP Server — Steps 1–3):** Compiled Drogon (`v1.9.10`, PG 18.6 + hiredis) and built `sen322_server` (`main.cc`, `jwt.hpp`, `auth_ctrl.hpp`, `course_ctrl.hpp`). End-to-end smoke test through Nginx (`:8080 -> :8081`) passed: `/health`, JWT `/auth/login`, L1-cached `/courses`, `POST /courses/{id}/register` (`202 pending` + `409 already_enrolled`), and `/metrics/stream-lag`.
- **2026-12-10 (Integration + `k6` End-to-End HTTP Benchmarks):**
  - *Integration suite (`scripts/test_http_integration.sh`):* 28/28 assertions passed across `write-behind` and `direct`.
  - *`k6` 50k authenticated HTTP POSTs through Nginx -> Drogon (200 VUs, single 4-core laptop):*
    - **`write-behind`:** **6,814 req/s** (`7.3s`), p50=`22.4ms`, p95=`64.8ms`, p99=`103.9ms`, **0.00% errors**, **294ms PG catch-up lag**, `44,500` enrolled, **0 oversells**.
    - **`direct`:** **2,947 req/s** (`17.0s`), p50=`40.9ms`, p95=`223.7ms`, p99=`290.2ms`, **0.00% errors**, `44,500` enrolled, **0 oversells**.
  - *`k6` 50k authenticated HTTP POSTs — FastAPI (`uvicorn`+`uvloop`, 4 workers) through Nginx (200 VUs):*
    - **`write-behind`:** **1,537 req/s** (`32.5s`), p50=`124.3ms`, p95=`165.4ms`, p99=`220.5ms`, **0.00% errors**, **258ms PG lag**, `44,500` enrolled, **0 oversells**.
    - **`direct`:** **987 req/s** (`50.6s`), p50=`251.5ms`, p95=`377.4ms`, p99=`439.7ms`, **36.82% error rate** (18,413 failed due to 4×30 pool exhausting PG `max_connections=100`).
  - *`k6` 15k authenticated HTTP POSTs — PHP 8.3 + Apache prefork (`direct` per-request PDO) through Nginx (200 VUs):*
    - **`direct`:** **270 req/s** (`55.5s` for 15k -> ~185s projected for 50k), p50=`481.6ms`, p95=`688.4ms`, **p99=`11.36s`**, max=`15.01s` (Nginx 504 timeouts), **1.60% error rate** (`241` failed, including 92 ghost enrollments committed after client timeout).
- **2026-12-10 (Audited Custom C++ `epoll` HTTP Benchmark Suite — `bench_http_epoll.cc`, 200 conns, 2 threads, fair 24-conn PG pools):**
  - **C++ Drogon `write-behind` (direct `:8081`, 50 courses):** **15,137 req/s** (`3.30s`), p50=`12.8ms`, p95=`20.7ms`, p99=`25.2ms`, **0.00% errors**, 0 oversells.
  - **C++ Drogon `write-behind` (via Nginx `:8080`, 1 hot course):** **13,359 req/s** (`3.74s`), p50=`14.0ms`, p95=`25.2ms`, p99=`33.5ms`, **0.00% errors**, 162ms PG lag, 0 oversells.
  - **C++ Drogon `write-behind` (via Nginx `:8080`, 50 courses):** **11,310 req/s** (`4.42s` — +66% vs `k6`'s 6,814 req/s), p50=`16.7ms`, p95=`28.7ms`, p99=`36.5ms`, **0.00% errors**, 3.85s PG lag, 0 oversells.
  - **C++ Drogon `direct` (via Nginx `:8080`, 50 courses):** **3,043 req/s** (`16.43s`), p50=`33.5ms`, p95=`220.4ms`, p99=`349.2ms`, **0.00% errors**, 0 oversells.
  - **FastAPI 4w `write-behind` (via Nginx `:8080`, 50 courses):** **1,544 req/s** (`32.38s`), p50=`117.2ms`, p95=`204.3ms`, p99=`305.3ms`, **0.00% errors**, 0 oversells.
  - **FastAPI 4w `direct` (fixed `4×6=24` PG pool, via Nginx `:8080`):** **588 req/s** (`85.03s`), p50=`284.7ms`, p95=`670.6ms`, p99=`870.6ms`, **0.08% errors** (42 Nginx 15s timeouts), 0 oversells.
  - **PHP 8.3 + Apache `direct` (via Nginx `:8080`, 15k reqs):** **274 req/s** (`54.81s` -> ~183s for 50k), p50=`465.6ms`, p95=`698.1ms`, **p99=`9.14s`**, **1.65% errors** (248 Nginx 15s timeouts), 0 oversells.
