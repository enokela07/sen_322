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
| `POST` | `/api/v1/auth/register` | Public | `{"name", "email", "password", "role"}` | `201` `{"id", "name", "email", "role"}` |
| `POST` | `/api/v1/auth/login` | Public | `{"email", "password"}` | `200` `{"token", "user": {"id", "name", "role"}}` |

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
| `POST` | `/api/v1/attendance/sessions` | Lecturer | `{"course_id"}` | `201` `{"session_id", "course_id", "opened_at"}` |
| `GET` | `/api/v1/attendance/sessions/{session_id}/qr` | Lecturer | — | `200` `{"token", "expires_in": 20}` (sets `qr:{session}` in Redis, 20s TTL) |
| `POST` | `/api/v1/attendance/scan` | Student | `{"session_id", "token"}` | `201` `{"status": "recorded", "scanned_at"}`<br>`401` `{"error": "invalid_or_expired_qr"}`<br>`409` `{"error": "already_scanned"}` |
| `POST` | `/api/v1/attendance/sessions/{session_id}/close` | Lecturer | — | `200` `{"session_id", "closed_at"}` |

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
