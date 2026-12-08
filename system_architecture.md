# SEN 322 — High-Performance Single-Node Architecture

Designed for a single 4-core/16 GB laptop to sustain peak university traffic (timetable reads, dynamic QR attendance bursts, and timetable generation) while letting teammates swap in different backend frameworks against the exact same contract and data stores for benchmarking.

## Architecture Diagram

```mermaid
flowchart TD
    Client["Clients & Load Generator (k6 / wrk / Web / Mobile)"]
    Server["Swappable Backend API (C++ / Go / Rust / Node / Python)"]

    subgraph BackendInternals["Backend Process"]
        Router["Async HTTP Router & Auth Middleware"]
        L1["L1 In-Process Cache (Published Timetables & Active QR Secrets)"]
        Solver["Timetable Solver (Greedy + Conflict Check / Backtracking)"]
    end

    Redis["Redis (L2 Cache, Dynamic QR Nonces, Dedup Bitmaps, Write Queue)"]
    Worker["Async Batch Flusher (Batched COPY / Multi-Row INSERT)"]
    PG["PostgreSQL (Source of Truth + Connection Pool)"]

    Client -->|"HTTP Keep-Alive / JSON"| Server
    Server --> Router
    Router -->|"Hot Timetable Reads (Zero Network Hop)"| L1
    Router -->|"QR Check-in & Nonce Validation"| Redis
    Router -->|"Admin Trigger"| Solver
    L1 -.->|"Cache Miss / Invalidation"| Redis
    Redis -->|"Buffered Attendance Events"| Worker
    Worker -->|"Batch Flush (Every 500ms-1s)"| PG
    Router -->|"Pooled Reads/Writes (Non-Hot Paths)"| PG
    Solver -->|"Read Constraints / Persist Schedule"| PG
```

## Key Performance Rules for Every Framework Prototype

1. **Zero-DB Hot Reads (L1 + Redis):** Timetable lookups (`GET /timetable/...`) must hit L1 in-process memory first (TTL or pub/sub invalidated on publish), falling back to Redis, never hitting Postgres on every student request.
2. **Write-Behind QR Attendance:** A peak class check-in storm (`POST /attendance/scan`) validates the rotating HMAC/TOTP QR token in memory/Redis, deduplicates `(session_id, student_id)` in a Redis Set/Bitmap, and pushes the event to a Redis Stream/List (`RPUSH` / `XADD`) returning `202 Accepted` / `200 OK` immediately.
3. **Async Batch Flush to Postgres:** A background worker drains the Redis queue in batches (e.g., 500–1,000 rows per transaction) into PostgreSQL. This keeps Postgres connection pools small (e.g., 10–20 connections) and prevents disk `fsync` from stalling HTTP worker threads.
4. **CPU-Bound Solver Isolation:** Timetable generation runs off the main event-loop/I/O threads (dedicated worker thread or job) so a heavy scheduling run never drops incoming HTTP requests.
5. **Single-Node OS & Benchmark Parity:** Pin every framework prototype to the same Postgres and Redis instances, keep HTTP keep-alive on, and isolate core counts or run one prototype at a time during benchmarks.
