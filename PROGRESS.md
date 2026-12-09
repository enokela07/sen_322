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
- [ ] Seed script (50k student users, courses, lecturers, rooms)
- [ ] Host tuning (`ulimit -n`, PG pool 20–50, Drogon threads = CPU cores)

### Phase 3 — Core C++ (Drogon) Backend

- [ ] Project scaffold, config (`REG_MODE=write-behind | direct`), DB & Redis pools
- [ ] Auth (JWT) & cached course list
- [ ] Registration endpoint:
    - [ ] Startup hydration (`seats:{course}`, `enrolled:{course}` from Postgres)
    - [ ] `write-behind` Lua script + `reg:stream` batch worker (batch 200, `ON CONFLICT DO NOTHING`, `XACK`)
    - [ ] `direct` Postgres transaction baseline
- [ ] Timetable background job (conflict-free solver off API threads)
- [ ] Dynamic QR attendance (`qr:{session}` 20s TTL + `(session_id, student_id)` PK)
- [ ] Grades CRUD & pre-signed S3/MinIO upload URLs

### Phase 4 — Benchmarking & Demo Prep

- [ ] `k6` registration burst script (ramped load, `write-behind` vs `direct`)
- [ ] Measure throughput, p95/p99, error rate, stream lag, zero-oversell check
- [ ] Fault test: kill Redis mid-burst & measure lost registrations
- [ ] Teammate framework prototype comparison table

---

## Progress Log

- **2026-12-09:** Locked down single-node C++ (Drogon) + Redis write-behind + Postgres architecture (`system_architecture.md`) and 8-table ERD (`erd.md`). Set up planning & log tracker (`PROGRESS.md`). Created project directory structure and shared API contract (`api_contract.md`). Added PostgreSQL schema with `units SMALLINT` and write-behind batch flush pattern (`sql/schema.sql`).
