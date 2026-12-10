-- REVIEW ONLY: tested only against a disposable local PostgreSQL cluster,
-- which has since been stopped and removed. Not applied to the project database.
-- Synthetic attendance demo data. Requires the student ID migration first.
--
-- Test-only credentials:
--   attn-lecturer@example.com / MockLecturer#2026
--   other-lecturer@example.com / MockLecturer#2026
--   student.one@example.com / MockStudent#2026
--   student.two@example.com / MockStudent#2026
--
-- The first lecturer is assigned to DEMO101; the second is intentionally not.
-- Sessions and attendance rows should be created through the API during testing.

BEGIN;

INSERT INTO users (
    id,
    id_number,
    role,
    name,
    email,
    password_hash
) VALUES
    (
        '00000000-0000-4000-8000-000000000001',
        NULL,
        'lecturer',
        'Morgan Demo',
        'attn-lecturer@example.com',
        '$argon2id$v=19$m=65536,t=3,p=4$j5slRx2ozPUQ1hkm/qiJLQ$lGhEEgWJ324SyZb5Kyaa7qew4hexTAKd2EzsRmEc894'
    ),
    (
        '00000000-0000-4000-8000-000000000002',
        NULL,
        'lecturer',
        'Riley Sample',
        'other-lecturer@example.com',
        '$argon2id$v=19$m=65536,t=3,p=4$j5slRx2ozPUQ1hkm/qiJLQ$lGhEEgWJ324SyZb5Kyaa7qew4hexTAKd2EzsRmEc894'
    ),
    (
        '00000000-0000-4000-8000-000000000003',
        '00012345',
        'student',
        'Avery Example',
        'student.one@example.com',
        '$argon2id$v=19$m=65536,t=3,p=4$1ZsffSEtYA9rPubrEUQJgw$K2GiQsbIvkzghwenE48RgV8YfZzwLXFDdg/BtqNVU8I'
    ),
    (
        '00000000-0000-4000-8000-000000000004',
        '00067890',
        'student',
        'Sam Test',
        'student.two@example.com',
        '$argon2id$v=19$m=65536,t=3,p=4$1ZsffSEtYA9rPubrEUQJgw$K2GiQsbIvkzghwenE48RgV8YfZzwLXFDdg/BtqNVU8I'
    );

INSERT INTO courses (id, code, title, capacity, seats_taken)
VALUES (
    '00000000-0000-4000-8000-000000000100',
    'DEMO101',
    'Attendance Demo Course',
    40,
    0
);

INSERT INTO course_lecturers (course_id, user_id)
VALUES (
    '00000000-0000-4000-8000-000000000100',
    '00000000-0000-4000-8000-000000000001'
);

COMMIT;
