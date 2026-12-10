-- Local-only QR attendance demo accounts. Use only in a disposable development DB.
-- Login password for these demo accounts: attendance-demo-2026

INSERT INTO users (id, role, name, email, password_hash)
VALUES (
    '00000000-0000-4000-8000-000000000001',
    'lecturer',
    'Demo Lecturer',
    'lecturer@attendance.local',
    'pbkdf2$e03346f8b5fd62799f18242a4f257209$6cc17ddd8d2ffb2b906df87debc7a39b82cc6fba740657db3ef9587d2a8ba62e'
)
ON CONFLICT (id) DO NOTHING;

INSERT INTO users (id, id_number, role, name, email, password_hash)
VALUES (
    '00000000-0000-4000-8000-000000000002',
    'DEMO0001',
    'student',
    'Demo Student',
    'student@attendance.local',
    'pbkdf2$e03346f8b5fd62799f18242a4f257209$6cc17ddd8d2ffb2b906df87debc7a39b82cc6fba740657db3ef9587d2a8ba62e'
)
ON CONFLICT (id) DO NOTHING;

INSERT INTO courses (id, code, title, units, capacity)
VALUES (
    '00000000-0000-4000-8000-000000000003',
    'QRDEMO',
    'QR Attendance Demo',
    1,
    60
)
ON CONFLICT (id) DO NOTHING;

INSERT INTO course_lecturers (course_id, user_id)
VALUES (
    '00000000-0000-4000-8000-000000000003',
    '00000000-0000-4000-8000-000000000001'
)
ON CONFLICT DO NOTHING;

