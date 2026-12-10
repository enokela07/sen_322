# SEN 322 — School MVP Architecture

Single-node C++ (Drogon) architecture built to sustain 50,000 concurrent users during course registration bursts, while also handling timetable generation, dynamic QR attendance, grades, and direct-to-S3 file uploads. Includes a `REG_MODE` flag (`write-behind` vs `direct`) for side-by-side benchmarking.

## Architecture Diagram

```mermaid
flowchart TD
    Clients["Clients & Load Generator (k6)"]
    Nginx["Nginx (Keep-Alive & Future Scale Boundary)"]

    subgraph CppServer["C++ Server (Drogon, Single Instance, Threads = CPU Cores)"]
        API["API Layer (JWT, Rate Limit, Routes)"]
        Worker["Write-Behind Worker (Redis Stream -> PG Batch 200)"]
        Timetable["Timetable Job (Background CPU Thread)"]
    end

    Redis["Redis (AOF everysec: seats:{course}, enrolled:{course}, reg:stream, attendance:qr / challenge tokens)"]
    PG["PostgreSQL (Source of Truth, Pool 20-50)"]
    S3["S3 / MinIO Local (Pre-Signed Direct Uploads)"]

    Clients -->|"HTTP Keep-Alive"| Nginx
    Nginx --> API
    Clients -->|"Pre-Signed URLs (No Server Bytes)"| S3
    API -->|"REG_MODE=write-behind (Lua Atomic) / QR Token"| Redis
    API -->|"REG_MODE=direct / Grades / Auth"| PG
    Worker -->|"XREADGROUP / XACK"| Redis
    Worker -->|"Batch INSERT + seats_taken Bump"| PG
    Timetable -->|"Read Courses / Persist Slots"| PG
```

## Registration Modes (Benchmark Comparison)

### 1. Write-Behind Mode (`REG_MODE=write-behind`, default)
- **Redis Keys:**
  - `seats:{course}` — remaining seat counter
  - `enrolled:{course}` — set of enrolled student IDs
  - `reg:stream` — Redis Stream queue of pending enrollments
  - `attendance:qr:{session}` — current QR token with `20s` TTL
  - `attendance:challenge:{token}` — single-use check-in challenge with `300s` TTL
- **Atomic Lua Script:** Checks if the student is already in `enrolled:{course}` or `seats:{course} <= 0`. If neither, decrements `seats:{course}`, adds student to `enrolled:{course}`, and `XADD`s to `reg:stream`, returning `"pending"` in microseconds.
- **Batch Worker:** Reads `reg:stream` in batches (e.g. `200`), executes a multi-row `INSERT INTO enrollments ... ON CONFLICT DO NOTHING`, updates `courses.seats_taken`, then calls `XACK`.
- **Startup & Durability:** Rebuilds `seats:{course}` and `enrolled:{course}` from Postgres on startup and enables Redis AOF with `everysec`.

### 2. Direct Mode (`REG_MODE=direct`, baseline)
- Skips Redis for registration and runs inside a single Postgres transaction:
  ```sql
  UPDATE courses
  SET seats_taken = seats_taken + 1
  WHERE id = $1 AND seats_taken < capacity;
  ```
  followed by `INSERT INTO enrollments ...` in the same transaction.
- Uses the exact same endpoint and `k6` script so both modes compare cleanly.

## Other Modules

- **Grades:** Direct Postgres reads and writes, backed by a cached course list.
- **QR Attendance (Drogon C++ + React):** A cryptographically random QR token is stored in Redis for 20 seconds. The lecturer UI refreshes the QR every 15 seconds. On page load, a valid QR exchanges for a one-time check-in challenge with a 5-minute TTL, giving students time to enter their details. The submitted student ID and full name are checked against a trusted, pre-provisioned student user record, and attendance is stored in the existing PostgreSQL `attendance` table. Double scans are blocked by its composite primary key `(session_id, student_id)`. Lecturer session management and course selection are restricted to courses assigned to the lecturer. Redis 6.2 or newer is required for atomic `GETDEL` challenge consumption. Existing databases must first apply `sql/migrations/001_add_student_id_number.sql`; new installs get the column from `sql/schema.sql`. Set `JWT_SECRET` to at least 32 characters before starting the C++ server, generating k6 tokens, or running the benchmark scripts. See `ATTENDANCE_DEMO.md` for the local Compose setup and demo accounts.
- **Files:** Server issues pre-signed S3 (MinIO local) URLs; file bytes never pass through Drogon.
- **Timetable Generation:** Runs on a dedicated background thread so CPU-heavy scheduling never blocks API threads.

## 50k Concurrency Tuning & Benchmark Plan

- **Host & Server Tuning:** Raise `ulimit -n`, set Drogon worker threads to CPU core count, keep Postgres pool small (`20`–`50` connections), put Nginx in front for keep-alive management, and scale load generation (multi-machine / ramped `k6`) so the load generator isn't the first bottleneck.
- **Metrics to Capture (Both Modes):**
  1. Throughput (req/s), `p95` and `p99` latency, and error rate.
  2. Write-behind stream lag (time for Postgres to catch up after burst).
  3. Final `seats_taken` vs `capacity` (must prove **zero oversells** in both modes).
  4. Fault test: kill Redis mid-burst and count lost registrations (the honest durability cost of write-behind).
