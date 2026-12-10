-- SEN 322 — PostgreSQL Schema
-- Supports both REG_MODE=write-behind (Redis Stream batch flush) and REG_MODE=direct.

CREATE TABLE users (
    id            UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    id_number     VARCHAR(32),
    role          VARCHAR(16) NOT NULL CHECK (role IN ('student', 'lecturer', 'admin')),
    name          VARCHAR(120) NOT NULL,
    email         VARCHAR(255) NOT NULL UNIQUE,
    password_hash TEXT NOT NULL,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    CONSTRAINT uq_users_id_number UNIQUE (id_number)
);

CREATE TABLE courses (
    id          UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    code        VARCHAR(20) NOT NULL UNIQUE,
    title       VARCHAR(200) NOT NULL,
    units       SMALLINT NOT NULL DEFAULT 3 CHECK (units BETWEEN 1 AND 5),
    capacity    INT NOT NULL CHECK (capacity > 0),
    seats_taken INT NOT NULL DEFAULT 0 CHECK (seats_taken >= 0 AND seats_taken <= capacity)
);

CREATE TABLE course_lecturers (
    course_id UUID NOT NULL REFERENCES courses(id) ON DELETE CASCADE,
    user_id   UUID NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    PRIMARY KEY (course_id, user_id)
);

CREATE INDEX idx_course_lecturers_user_id ON course_lecturers(user_id);

CREATE TABLE enrollments (
    id         UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    course_id  UUID NOT NULL REFERENCES courses(id) ON DELETE CASCADE,
    student_id UUID NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    request_id UUID NOT NULL UNIQUE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    CONSTRAINT uq_enrollments_course_student UNIQUE (course_id, student_id)
);

-- Startup Redis hydration scans (course_id, student_id) using the unique index above.
CREATE INDEX idx_enrollments_student_id ON enrollments(student_id);

CREATE TABLE grades (
    id            UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    enrollment_id UUID NOT NULL REFERENCES enrollments(id) ON DELETE CASCADE,
    assessment    VARCHAR(80) NOT NULL,
    score         REAL NOT NULL CHECK (score >= 0),
    max_score     REAL NOT NULL CHECK (max_score > 0),
    CHECK (score <= max_score)
);

CREATE INDEX idx_grades_enrollment_id ON grades(enrollment_id);

CREATE TABLE attendance_sessions (
    id        UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    course_id UUID NOT NULL REFERENCES courses(id) ON DELETE CASCADE,
    opened_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    closed_at TIMESTAMPTZ
);

CREATE INDEX idx_attendance_sessions_course_open
    ON attendance_sessions(course_id)
    WHERE closed_at IS NULL;

CREATE TABLE attendance (
    session_id UUID NOT NULL REFERENCES attendance_sessions(id) ON DELETE CASCADE,
    student_id UUID NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    scanned_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (session_id, student_id)
);

CREATE TABLE timetable_slots (
    id         UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    course_id  UUID NOT NULL REFERENCES courses(id) ON DELETE CASCADE,
    room       VARCHAR(40) NOT NULL,
    day        SMALLINT NOT NULL CHECK (day BETWEEN 1 AND 7),
    start_time TIME NOT NULL,
    end_time   TIME NOT NULL CHECK (end_time > start_time),
    CONSTRAINT uq_timetable_room_day_start UNIQUE (room, day, start_time)
);

CREATE INDEX idx_timetable_slots_course_id ON timetable_slots(course_id);

-- Write-behind worker batch flush pattern (idempotent on stream redelivery):
-- WITH inserted AS (
--     INSERT INTO enrollments (id, course_id, student_id, request_id, created_at)
--     VALUES ...
--     ON CONFLICT DO NOTHING
--     RETURNING course_id
-- ),
-- counts AS (
--     SELECT course_id, COUNT(*)::int AS delta
--     FROM inserted
--     GROUP BY course_id
-- )
-- UPDATE courses c
-- SET seats_taken = c.seats_taken + counts.delta
-- FROM counts
-- WHERE c.id = counts.course_id;
