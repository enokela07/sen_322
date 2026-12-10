"""Course and registration routes."""

import asyncio
import time
import uuid
from typing import Any

from fastapi import APIRouter, Depends, HTTPException
from fastapi.responses import JSONResponse
from pydantic import BaseModel
from sqlalchemy import text
from sqlalchemy.orm import Session

from app.config.settings import settings
from app.core.jwt_auth import get_current_user
from app.core.write_behind import wb_state
from app.db.session import SessionLocal, get_db

router = APIRouter(prefix="/courses", tags=["courses"])

_courses_cache: tuple[float, list[dict[str, Any]]] | None = None

DIRECT_REGISTER_SQL = text("""
WITH course_check AS (
    SELECT id, capacity, seats_taken
    FROM courses
    WHERE id = CAST(:course_id AS uuid)
),
already AS (
    SELECT 1 AS exists_flag
    FROM enrollments
    WHERE course_id = CAST(:course_id AS uuid)
      AND student_id = CAST(:student_id AS uuid)
),
seat AS (
    UPDATE courses
    SET seats_taken = seats_taken + 1
    WHERE id = CAST(:course_id AS uuid)
      AND seats_taken < capacity
      AND NOT EXISTS (SELECT 1 FROM already)
    RETURNING id
),
ins AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT id, CAST(:student_id AS uuid), CAST(:request_id AS uuid) FROM seat
    ON CONFLICT DO NOTHING
    RETURNING id::text
)
SELECT
    EXISTS (SELECT 1 FROM course_check) AS course_exists,
    EXISTS (SELECT 1 FROM already) AS already_enrolled,
    (SELECT id FROM ins LIMIT 1) AS enrollment_id
""")


class RegisterCourseBody(BaseModel):
    request_id: str | None = None


@router.get("")
def list_courses(
    _user: dict[str, Any] = Depends(get_current_user),
    db: Session = Depends(get_db),
):
    global _courses_cache
    now = time.monotonic()
    if _courses_cache and now < _courses_cache[0]:
        return _courses_cache[1]

    rows = db.execute(
        text(
            "SELECT id::text, code, title, units, capacity, seats_taken "
            "FROM courses ORDER BY code"
        )
    ).mappings().all()
    data = [dict(r) for r in rows]
    _courses_cache = (now + 5.0, data)
    return data


def _direct_register_sync(course_id: str, student_id: str, request_id: str) -> dict[str, Any]:
    with SessionLocal() as db:
        row = db.execute(
            DIRECT_REGISTER_SQL,
            {"course_id": course_id, "student_id": student_id, "request_id": request_id},
        ).mappings().first()
        db.commit()
        return dict(row)


@router.post("/{course_id}/register")
async def register_course(
    course_id: str,
    body: RegisterCourseBody | None = None,
    user: dict[str, Any] = Depends(get_current_user),
):
    if user["role"] != "student":
        raise HTTPException(
            status_code=403,
            detail={"error": "forbidden", "message": "Only students can register"},
        )

    request_id = (body.request_id if body and body.request_id else str(uuid.uuid4()))
    student_id = user["sub"]

    if settings.REG_MODE == "write-behind":
        assert wb_state.redis is not None
        status_str = await wb_state.redis.evalsha(
            wb_state.lua_sha,
            3,
            f"seats:{course_id}",
            f"enrolled:{course_id}",
            settings.STREAM_KEY,
            course_id,
            student_id,
            request_id,
        )
        if status_str == "pending":
            return JSONResponse(
                status_code=202,
                content={"status": "pending", "request_id": request_id, "course_id": course_id},
            )
        if status_str == "already_enrolled":
            return JSONResponse(
                status_code=409,
                content={"error": "already_enrolled", "message": "Student already enrolled"},
            )
        if status_str == "course_full":
            return JSONResponse(
                status_code=409,
                content={"error": "course_full", "message": "Course has no remaining seats"},
            )
        if status_str == "course_not_found":
            return JSONResponse(
                status_code=404,
                content={"error": "course_not_found", "message": "Course not found"},
            )
        return JSONResponse(
            status_code=500,
            content={"error": "redis_unexpected", "message": str(status_str)},
        )

    # REG_MODE=direct
    row = await asyncio.to_thread(_direct_register_sync, course_id, student_id, request_id)
    if not row["course_exists"]:
        return JSONResponse(
            status_code=404,
            content={"error": "course_not_found", "message": "Course not found"},
        )
    if row["already_enrolled"]:
        return JSONResponse(
            status_code=409,
            content={"error": "already_enrolled", "message": "Student already enrolled"},
        )
    if row["enrollment_id"] is None:
        return JSONResponse(
            status_code=409,
            content={"error": "course_full", "message": "Course has no remaining seats"},
        )
    return JSONResponse(
        status_code=201,
        content={
            "status": "enrolled",
            "enrollment_id": row["enrollment_id"],
            "course_id": course_id,
        },
    )
