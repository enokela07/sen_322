# SEN 322 — Shared API Endpoint Contract

Every backend implementation (C++ Drogon core and teammate prototypes) must implement these exact routes, JSON payloads, and status codes so the same `k6` scripts and frontend work across all prototypes without changes.

- **Base path:** `/api/v1`
- **Content-Type:** `application/json`
- **Auth header:** `Authorization: Bearer <jwt>` (contains `sub` = `user.id`, `role` = `student | lecturer | admin`)
- **Error shape:** `{"error": "<machine_code>", "message": "<human_text>"}`

---

## 1. Auth
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `POST` | `/api/v1/auth/register` | Disabled | — | `403` `{"error": "account_provisioning_required"}` |
| `POST` | `/api/v1/auth/login` | Public | `{"email", "password"}` | `200` `{"token", "user": {"id", "name", "role"}}` |

Student and staff accounts must be provisioned from a trusted source. Student ID numbers are unique and stored as text to preserve leading zeroes; public self-registration is disabled so users cannot claim another student's ID.

## 2. Courses & Registration (Primary Benchmark Path)
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `GET` | `/api/v1/courses` | Any | — | `200` `[{"id", "code", "title", "units", "capacity", "seats_taken"}]` (cached) |
| `POST` | `/api/v1/courses/{course_id}/register` | Student | `{"request_id": "<uuid>"}` | **Write-behind:** `202` `{"status": "pending", "request_id", "course_id"}`<br>**Direct:** `201` `{"status": "enrolled", "enrollment_id", "course_id"}`<br>**Already enrolled:** `409` `{"error": "already_enrolled"}`<br>**Full:** `409` `{"error": "course_full"}` |
| `GET` | `/api/v1/enrollments/me` | Student | — | `200` `[{"enrollment_id", "course_id", "code", "title", "created_at"}]` |

## 3. Timetable Generation & Reads
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `POST` | `/api/v1/timetable/generate` | Admin | `{}` | `202` `{"job_id", "status": "running"}` (off-thread solver) |
| `GET` | `/api/v1/timetable/status/{job_id}` | Admin | — | `200` `{"job_id", "status": "running|done|failed", "generation_ms", "slot_count"}` |
| `GET` | `/api/v1/timetable` | Any | Query `?course_id=` or `?mine=true` | `200` `[{"id", "course_id", "code", "room", "day", "start_time", "end_time"}]` (cached) |

## 4. Dynamic QR Attendance
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `GET` | `/api/v1/attendance/courses` | Lecturer | — | `200` `[{"id", "code", "title"}]` (courses assigned to lecturer) |
| `POST` | `/api/v1/attendance/sessions` | Lecturer assigned to course | `{"course_id"}` | `201` `{"session_id", "course_id", "opened_at"}` |
| `GET` | `/api/v1/attendance/sessions/{session_id}/qr` | Lecturer assigned to course | — | `200` `{"token", "expires_in": 20}` (random QR token stored in Redis for 20s) |
| `POST` | `/api/v1/attendance/challenges` | Public with current QR | `{"session_id", "qr_token"}` | `201` `{"challenge_token", "expires_in": 300}` (one-time form challenge) |
| `POST` | `/api/v1/attendance/scan` | Public with check-in challenge | `{"challenge_token", "id_number", "full_name"}` | `201` `{"status": "recorded", "scanned_at"}`<br>`401` invalid/expired QR, challenge, or student identity<br>`409` session closed or already scanned |
| `POST` | `/api/v1/attendance/sessions/{session_id}/close` | Lecturer assigned to course | — | `200` `{"session_id", "closed_at"}` |

The QR token lifetime is 15–20 seconds (default 20). Once the QR is validated on page load, Redis issues a separate, single-use challenge valid for up to 5 minutes (default 300 seconds) so students can complete the form without rescanning. Attendance is stored in the existing `attendance` table and references a student `users` row; the entered name must match that row.

## 5. Grades
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `POST` | `/api/v1/grades` | Lecturer | `{"enrollment_id", "assessment", "score", "max_score"}` | `201` `{"id", "enrollment_id", "assessment", "score", "max_score"}` |
| `GET` | `/api/v1/grades/me` | Student | — | `200` `[{"course_code", "assessment", "score", "max_score"}]` |

## 6. Files (Pre-Signed S3 / MinIO)
| Method | Path | Auth | Request Body | Response |
| :--- | :--- | :--- | :--- | :--- |
| `POST` | `/api/v1/files/presign` | Any | `{"filename", "content_type"}` | `200` `{"upload_url", "object_key", "expires_in"}` |

## 7. Health & Benchmark Diagnostics
| Method | Path | Auth | Response |
| :--- | :--- | :--- | :--- |
| `GET` | `/health` | Public | `200` `{"status": "ok", "reg_mode": "write-behind|direct"}` |
| `GET` | `/metrics/stream-lag` | Public | `200` `{"stream_len": <int>, "pending": <int>}` |
