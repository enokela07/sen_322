# SEN 322 — Trimmed-Down Entity Relationship Diagram

PostgreSQL schema matching the MVP design: focused on course registration under peak load, conflict-free timetable slots, dynamic QR attendance, and grades.

## Entity Relationship Diagram

```mermaid
erDiagram
    USERS ||--o{ COURSE_LECTURERS : teaches
    COURSES ||--o{ COURSE_LECTURERS : taught_by
    COURSES ||--o{ ENROLLMENTS : has
    USERS ||--o{ ENROLLMENTS : takes
    ENROLLMENTS ||--o{ GRADES : earns
    COURSES ||--o{ ATTENDANCE_SESSIONS : holds
    ATTENDANCE_SESSIONS ||--o{ ATTENDANCE : records
    USERS ||--o{ ATTENDANCE : scans
    COURSES ||--o{ TIMETABLE_SLOTS : scheduled

    USERS {
        uuid id PK
        string role
        string name
        string email UK
        string password_hash
    }

    COURSES {
        uuid id PK
        string code UK
        string title
        smallint units
        int capacity
        int seats_taken
    }

    COURSE_LECTURERS {
        uuid course_id PK,FK
        uuid user_id PK,FK
    }

    ENROLLMENTS {
        uuid id PK
        uuid course_id FK
        uuid student_id FK
        uuid request_id UK
        timestamp created_at
    }

    GRADES {
        uuid id PK
        uuid enrollment_id FK
        string assessment
        float score
        float max_score
    }

    ATTENDANCE_SESSIONS {
        uuid id PK
        uuid course_id FK
        timestamp opened_at
        timestamp closed_at
    }

    ATTENDANCE {
        uuid session_id PK,FK
        uuid student_id PK,FK
        timestamp scanned_at
    }

    TIMETABLE_SLOTS {
        uuid id PK
        uuid course_id FK
        string room
        int day
        time start_time
        time end_time
    }
```

## Table Notes & Integrity Guarantees

- **`USERS`**: Single auth table with `role` (`student`, `lecturer`, `admin`) and unique `email`.
- **`COURSES`**: Holds `capacity` and `seats_taken` for fast direct-mode atomic `UPDATE ... WHERE seats_taken < capacity` and startup Redis hydration.
- **`COURSE_LECTURERS`**: M:N link between `COURSES` and lecturer `USERS`, used by the timetable solver to avoid lecturer clashes.
- **`ENROLLMENTS`**: `UNIQUE(course_id, student_id)` prevents duplicate student registration; `request_id UK` ensures idempotent retries and safe `ON CONFLICT DO NOTHING` batch inserts from `reg:stream`.
- **`GRADES`**: Linked to `ENROLLMENTS`, plain Postgres reads/writes with cached course metadata.
- **`ATTENDANCE_SESSIONS` & `ATTENDANCE`**: Dynamic QR token (`qr:{session}`, `20s` TTL) validates in Redis; composite primary key `(session_id, student_id)` prevents double scans in Postgres.
- **`TIMETABLE_SLOTS`**: Generated off-thread by the timetable solver (`room`, `day`, `start_time`, `end_time`) and checked against lecturer and room overlaps.
