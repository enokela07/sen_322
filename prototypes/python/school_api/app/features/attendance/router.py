"""QR attendance session and student check-in routes."""

import logging
import re
import secrets
import uuid
from typing import NoReturn

from fastapi import APIRouter, Depends, HTTPException, status
from pydantic import BaseModel, ConfigDict, Field
from redis import Redis
from redis.exceptions import RedisError
from sqlalchemy import func, select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from app.auth.dependencies import require_role
from app.config.settings import settings
from app.db.session import get_db
from app.features.attendance.models import Attendance, AttendanceSession
from app.features.courses.models import Course, CourseLecturer
from app.features.users.models import User
from app.infra.redis import get_redis

router = APIRouter(prefix="/attendance", tags=["attendance"])
logger = logging.getLogger(__name__)


class CreateSessionRequest(BaseModel):
    course_id: uuid.UUID


class CreateChallengeRequest(BaseModel):
    session_id: uuid.UUID
    qr_token: str = Field(min_length=32, max_length=128)


class CheckInRequest(BaseModel):
    challenge_token: str = Field(min_length=32, max_length=128)
    id_number: str = Field(min_length=1, max_length=32)
    full_name: str = Field(min_length=1, max_length=120)

    model_config = ConfigDict(str_strip_whitespace=True)


def _session_for_lecturer(
    db: Session,
    session_id: uuid.UUID,
    lecturer_id: uuid.UUID,
) -> AttendanceSession | None:
    return db.scalar(
        select(AttendanceSession)
        .join(
            CourseLecturer,
            AttendanceSession.course_id == CourseLecturer.course_id,
        )
        .where(
            AttendanceSession.id == session_id,
            CourseLecturer.user_id == lecturer_id,
        )
        .with_for_update(of=AttendanceSession)
    )


def _redis_unavailable() -> NoReturn:
    logger.exception("Redis unavailable during attendance request")
    raise HTTPException(
        status_code=status.HTTP_503_SERVICE_UNAVAILABLE,
        detail={
            "error": "attendance_temporarily_unavailable",
            "message": "QR attendance is temporarily unavailable. Please try again.",
        },
    ) from None


def _normalize_name(name: str) -> str:
    return re.sub(r"\s+", " ", name).strip().casefold()


@router.post("/sessions", status_code=status.HTTP_201_CREATED)
def create_session(
    payload: CreateSessionRequest,
    db: Session = Depends(get_db),
    lecturer: User = Depends(require_role("lecturer")),
):
    course = db.get(Course, payload.course_id)
    if course is None:
        raise HTTPException(
            status_code=status.HTTP_404_NOT_FOUND,
            detail={"error": "course_not_found", "message": "Course was not found."},
        )

    assigned = db.scalar(
        select(CourseLecturer).where(
            CourseLecturer.course_id == payload.course_id,
            CourseLecturer.user_id == lecturer.id,
        )
    )
    if assigned is None:
        raise HTTPException(
            status_code=status.HTTP_403_FORBIDDEN,
            detail={
                "error": "course_access_denied",
                "message": "You are not assigned to this course.",
            },
        )

    session = AttendanceSession(course_id=course.id)
    db.add(session)
    db.commit()
    db.refresh(session)
    return {
        "session_id": str(session.id),
        "course_id": str(session.course_id),
        "opened_at": session.opened_at,
    }


@router.get("/sessions/{session_id}/qr")
def issue_qr_token(
    session_id: uuid.UUID,
    db: Session = Depends(get_db),
    redis: Redis = Depends(get_redis),
    lecturer: User = Depends(require_role("lecturer")),
):
    session = _session_for_lecturer(db, session_id, lecturer.id)
    if session is None:
        raise HTTPException(
            status_code=status.HTTP_404_NOT_FOUND,
            detail={
                "error": "attendance_session_not_found",
                "message": "Attendance session was not found.",
            },
        )
    if session.closed_at is not None:
        raise HTTPException(
            status_code=status.HTTP_409_CONFLICT,
            detail={
                "error": "attendance_session_closed",
                "message": "This attendance session is closed.",
            },
        )

    token = secrets.token_urlsafe(32)
    key = f"attendance:qr:{session_id}:{token}"
    try:
        redis.set(key, "1", ex=settings.QR_TOKEN_TTL_SECONDS)
    except RedisError:
        _redis_unavailable()

    return {"token": token, "expires_in": settings.QR_TOKEN_TTL_SECONDS}


@router.post("/challenges", status_code=status.HTTP_201_CREATED)
def create_check_in_challenge(
    payload: CreateChallengeRequest,
    db: Session = Depends(get_db),
    redis: Redis = Depends(get_redis),
):
    session = db.get(AttendanceSession, payload.session_id)
    if session is None:
        raise HTTPException(
            status_code=status.HTTP_404_NOT_FOUND,
            detail={
                "error": "attendance_session_not_found",
                "message": "Attendance session was not found.",
            },
        )
    if session.closed_at is not None:
        raise HTTPException(
            status_code=status.HTTP_409_CONFLICT,
            detail={
                "error": "attendance_session_closed",
                "message": "This attendance session is closed.",
            },
        )

    qr_key = f"attendance:qr:{payload.session_id}:{payload.qr_token}"
    try:
        valid_qr = redis.exists(qr_key)
    except RedisError:
        _redis_unavailable()

    if not valid_qr:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail={
                "error": "invalid_or_expired_qr",
                "message": "The QR code is invalid or has expired. Scan the current code.",
            },
        )

    challenge = secrets.token_urlsafe(32)
    try:
        created = redis.set(
            f"attendance:challenge:{challenge}",
            str(payload.session_id),
            ex=settings.CHECK_IN_CHALLENGE_TTL_SECONDS,
            nx=True,
        )
    except RedisError:
        _redis_unavailable()

    if not created:
        raise HTTPException(
            status_code=status.HTTP_503_SERVICE_UNAVAILABLE,
            detail={
                "error": "challenge_creation_failed",
                "message": "Could not start check-in. Please scan the QR code again.",
            },
        )

    return {
        "challenge_token": challenge,
        "expires_in": settings.CHECK_IN_CHALLENGE_TTL_SECONDS,
    }


@router.post("/scan", status_code=status.HTTP_201_CREATED)
def record_attendance(
    payload: CheckInRequest,
    db: Session = Depends(get_db),
    redis: Redis = Depends(get_redis),
):
    challenge_key = f"attendance:challenge:{payload.challenge_token}"
    try:
        challenge_session_id = redis.get(challenge_key)
    except RedisError:
        _redis_unavailable()

    if challenge_session_id is None:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail={
                "error": "invalid_or_expired_challenge",
                "message": "The check-in form has expired. Scan the current QR code again.",
            },
        )

    session = db.scalar(
        select(AttendanceSession)
        .where(
            AttendanceSession.id == uuid.UUID(challenge_session_id),
            AttendanceSession.closed_at.is_(None),
        )
        .with_for_update(of=AttendanceSession)
    )
    if session is None:
        raise HTTPException(
            status_code=status.HTTP_409_CONFLICT,
            detail={
                "error": "attendance_session_closed",
                "message": "This attendance session is closed.",
            },
        )

    student = db.scalar(
        select(User).where(
            User.id_number == payload.id_number,
            User.role == "student",
        )
    )
    if student is None or _normalize_name(student.name) != _normalize_name(
        payload.full_name
    ):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail={
                "error": "student_identity_not_verified",
                "message": "The student ID number and full name could not be verified.",
            },
        )

    try:
        consumed_session_id = redis.getdel(challenge_key)
    except RedisError:
        _redis_unavailable()

    if consumed_session_id != str(session.id):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail={
                "error": "invalid_or_expired_challenge",
                "message": "The check-in form has expired. Scan the current QR code again.",
            },
        )

    attendance = Attendance(session_id=session.id, student_id=student.id)
    db.add(attendance)
    try:
        db.commit()
    except IntegrityError:
        db.rollback()
        existing = db.get(Attendance, (session.id, student.id))
        if existing is None:
            raise
        raise HTTPException(
            status_code=status.HTTP_409_CONFLICT,
            detail={
                "error": "already_scanned",
                "message": "Attendance has already been recorded for this session.",
            },
        ) from None

    db.refresh(attendance)
    return {"status": "recorded", "scanned_at": attendance.scanned_at}


@router.post("/sessions/{session_id}/close")
def close_session(
    session_id: uuid.UUID,
    db: Session = Depends(get_db),
    lecturer: User = Depends(require_role("lecturer")),
):
    session = _session_for_lecturer(db, session_id, lecturer.id)
    if session is None:
        raise HTTPException(
            status_code=status.HTTP_404_NOT_FOUND,
            detail={
                "error": "attendance_session_not_found",
                "message": "Attendance session was not found.",
            },
        )
    if session.closed_at is None:
        session.closed_at = db.scalar(select(func.now()))
        db.commit()
        db.refresh(session)

    return {"session_id": str(session.id), "closed_at": session.closed_at}
