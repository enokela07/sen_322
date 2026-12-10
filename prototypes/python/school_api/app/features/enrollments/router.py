"""Enrollment routes."""

from typing import Any

from fastapi import APIRouter, Depends
from sqlalchemy import text
from sqlalchemy.orm import Session

from app.core.jwt_auth import get_current_user
from app.db.session import get_db

router = APIRouter(prefix="/enrollments", tags=["enrollments"])


@router.get("/me")
def my_enrollments(
    user: dict[str, Any] = Depends(get_current_user),
    db: Session = Depends(get_db),
):
    rows = db.execute(
        text(
            "SELECT e.id::text AS enrollment_id, c.id::text AS course_id, "
            "       c.code, c.title, e.created_at::text "
            "FROM enrollments e "
            "JOIN courses c ON c.id = e.course_id "
            "WHERE e.student_id = CAST(:sid AS uuid) "
            "ORDER BY e.created_at DESC"
        ),
        {"sid": user["sub"]},
    ).mappings().all()
    return [dict(r) for r in rows]
