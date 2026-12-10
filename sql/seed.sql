-- SEN 322 — Deterministic 50k-user benchmark seed
-- Safe to re-run between benchmark rounds (resets all tables cleanly).

BEGIN;

TRUNCATE TABLE
    grades,
    attendance,
    attendance_sessions,
    timetable_slots,
    enrollments,
    course_lecturers,
    courses,
    users
CASCADE;

-- 1 admin
INSERT INTO users (role, name, email, password_hash)
VALUES ('admin', 'System Admin', 'admin@sen322.edu', '$2b$10$benchmarkplaceholderhashonly');

-- 100 lecturers
INSERT INTO users (role, name, email, password_hash)
SELECT
    'lecturer',
    'Dr. Lecturer ' || i,
    'lecturer_' || lpad(i::text, 3, '0') || '@sen322.edu',
    '$2b$10$benchmarkplaceholderhashonly'
FROM generate_series(1, 100) AS s(i);

-- 50,000 students
INSERT INTO users (id_number, role, name, email, password_hash)
SELECT
    lpad(i::text, 8, '0'),
    'student',
    'Student ' || i,
    'student_' || lpad(i::text, 5, '0') || '@sen322.edu',
    '$2b$10$benchmarkplaceholderhashonly'
FROM generate_series(1, 50000) AS s(i);

-- Hot contention course (500 seats for 50k-user oversell stress test)
INSERT INTO courses (code, title, units, capacity, seats_taken)
VALUES ('SEN322', 'Software Engineering Architecture & Design', 3, 500, 0);

-- 49 additional courses with mixed capacities (500 to 5000) and units (2 to 4)
INSERT INTO courses (code, title, units, capacity, seats_taken)
SELECT
    'SEN' || (200 + i),
    'Software Engineering Course ' || i,
    (2 + (i % 3))::smallint,
    CASE
        WHEN i <= 10 THEN 500
        WHEN i <= 30 THEN 1000
        WHEN i <= 45 THEN 2000
        ELSE 5000
    END,
    0
FROM generate_series(1, 49) AS s(i);

-- Assign one lecturer per course
WITH numbered_courses AS (
    SELECT id, row_number() OVER (ORDER BY code) AS rn FROM courses
),
numbered_lecturers AS (
    SELECT id, row_number() OVER (ORDER BY email) AS rn FROM users WHERE role = 'lecturer'
)
INSERT INTO course_lecturers (course_id, user_id)
SELECT c.id, l.id
FROM numbered_courses c
JOIN numbered_lecturers l ON l.rn = ((c.rn - 1) % 100) + 1;

COMMIT;

SELECT role, count(*) FROM users GROUP BY role ORDER BY role;
SELECT count(*) AS total_courses, sum(capacity) AS total_seats FROM courses;
