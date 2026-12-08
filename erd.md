# SEN 322 — Entity Relationship Diagram & Data Model

Simple, normalized PostgreSQL schema built for two goals:
1. **Zero-clash timetable scheduling** enforced by both the solver and database unique constraints.
2. **High-throughput reads & QR attendance** by keeping hot reads in L1/Redis and batch-flushing attendance records.

## Entity Relationship Diagram

```mermaid
erDiagram
    users ||--o| students : "has profile"
    users ||--o| lecturers : "has profile"

    lecturers ||--o{ courses : "teaches"
    students ||--o{ enrollments : "registers"
    courses ||--o{ enrollments : "includes"

    timetable_runs ||--o{ timetable_slots : "contains"
    courses ||--o{ timetable_slots : "scheduled in"
    lecturers ||--o{ timetable_slots : "assigned to"
    rooms ||--o{ timetable_slots : "hosts"
    timeslots ||--o{ timetable_slots : "occupies"

    timetable_slots ||--o{ attendance_sessions : "opens"
    courses ||--o{ attendance_sessions : "tracks"
    lecturers ||--o{ attendance_sessions : "starts"

    attendance_sessions ||--o{ attendance_records : "logs"
    students ||--o{ attendance_records : "submits"

    users {
        bigint id PK
        varchar email UK
        varchar password_hash
        varchar full_name
        varchar role
        timestamp created_at
    }

    students {
        bigint id PK
        bigint user_id FK,UK
        varchar matric_no UK
        varchar department
        smallint level
    }

    lecturers {
        bigint id PK
        bigint user_id FK,UK
        varchar staff_code UK
        varchar department
    }

    courses {
        bigint id PK
        varchar code UK
        varchar title
        varchar department
        smallint level
        smallint credit_units
        bigint lecturer_id FK
    }

    enrollments {
        bigint id PK
        bigint student_id FK
        bigint course_id FK
        varchar semester
    }

    rooms {
        bigint id PK
        varchar code UK
        varchar building
        int capacity
        varchar room_type
    }

    timeslots {
        bigint id PK
        smallint day_of_week
        time start_time
        time end_time
        varchar label
    }

    timetable_runs {
        bigint id PK
        varchar semester
        varchar status
        varchar algorithm
        int generation_ms
        timestamp created_at
        timestamp published_at
    }

    timetable_slots {
        bigint id PK
        bigint run_id FK
        bigint course_id FK
        bigint lecturer_id FK
        bigint room_id FK
        bigint timeslot_id FK
    }

    attendance_sessions {
        bigint id PK
        bigint timetable_slot_id FK
        bigint course_id FK
        bigint lecturer_id FK
        varchar secret_key
        smallint refresh_interval_sec
        timestamp starts_at
        timestamp expires_at
        varchar status
    }

    attendance_records {
        bigint id PK
        bigint session_id FK
        bigint student_id FK
        int token_window
        timestamp scanned_at
    }
```

## Entity Breakdown

| Entity | Purpose | Key Constraints & Indexes |
| :--- | :--- | :--- |
| `users` | Single auth/identity table for students, lecturers, and admins (`role`). | `UNIQUE(email)` |
| `students` | Student academic profile used to resolve enrolled courses and timetable views. | `UNIQUE(user_id)`, `UNIQUE(matric_no)`, `INDEX(department, level)` |
| `lecturers` | Lecturer identity referenced by courses, timetable slots, and QR sessions. | `UNIQUE(user_id)`, `UNIQUE(staff_code)` |
| `courses` | Courses to schedule (`SEN 322`, credit units, target `level`, assigned `lecturer_id`). | `UNIQUE(code)`, `INDEX(department, level)` |
| `enrollments` | M:N link between `students` and `courses` per `semester`. Drives student timetables and room-size checks. | `UNIQUE(student_id, course_id, semester)`, `INDEX(course_id)` |
| `rooms` | Physical venues (`SLT-1`, `ICT-Lab-2`) with seating `capacity` and `room_type` (`lecture`, `lab`). | `UNIQUE(code)` |
| `timeslots` | Fixed weekly time blocks (`day_of_week` 1–5, `start_time`, `end_time`) so clash checks are exact integer comparisons. | `UNIQUE(day_of_week, start_time, end_time)` |
| `timetable_runs` | Versioned timetable generation jobs (`draft`, `published`, `archived`) plus `generation_ms` for benchmarking. | `INDEX(semester, status)` |
| `timetable_slots` | Actual scheduled classes binding a course, lecturer, room, and timeslot within a run. | `UNIQUE(run_id, room_id, timeslot_id)`, `UNIQUE(run_id, lecturer_id, timeslot_id)` |
| `attendance_sessions` | Active or closed class check-in window created by a lecturer with an HMAC `secret_key` for rotating QR tokens. | `INDEX(status, expires_at)` |
| `attendance_records` | Flushed check-in logs written in batches from the Redis queue. | `UNIQUE(session_id, student_id)` |

## Why This Design Performs Under 50k Users

1. **DB-Enforced Zero Clashes:** Even if a teammate's prototype solver has a bug, `UNIQUE(run_id, room_id, timeslot_id)` and `UNIQUE(run_id, lecturer_id, timeslot_id)` make double-booking physically impossible at the database layer.
2. **Student Clash Prevention in Solver:** The solver avoids putting two courses with the same `(department, level)` or overlapping `enrollments` in the same `timeslot_id`, while ensuring `rooms.capacity >= enrolled_count`.
3. **Dynamic QR Without DB Reads:** When a lecturer starts an `attendance_session`, its `secret_key`, `refresh_interval_sec`, and `expires_at` are cached in **L1 + Redis**. Incoming scans validate `HMAC(secret_key, floor(now / refresh_interval_sec))` in RAM (with ±1 window grace for clock/network jitter).
4. **Deduplicated Write-Behind:** Duplicate taps by the same student are rejected immediately in Redis (`SADD attend:dedup:{session_id} {student_id}`), valid scans are pushed to a Redis list/stream, and a background worker flushes batches into `attendance_records` using `ON CONFLICT (session_id, student_id) DO NOTHING`.
5. **Pre-Built Student Timetable Cache:** On `timetable_runs` publish, student/department-level timetable payloads are precomputed or cached by `(department, level)` and `student_id` in Redis + L1 so 50k concurrent page loads never touch Postgres.
