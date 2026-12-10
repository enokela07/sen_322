import os
import time
import uuid

os.environ.setdefault("DATABASE_URL", "sqlite+pysqlite:///:memory:")
os.environ.setdefault(
    "JWT_SECRET_KEY",
    "test-only-secret-key-with-at-least-thirty-two-characters",
)

import pytest
from fastapi.testclient import TestClient
from sqlalchemy import create_engine, event, select
from sqlalchemy.orm import sessionmaker
from sqlalchemy.pool import StaticPool

from app.auth.dependencies import hash_password
from app.db.base import Base
from app.db.session import get_db
from app.features.attendance.models import Attendance, AttendanceSession
from app.features.courses.models import Course, CourseLecturer
from app.features.users.models import User
from app.infra.redis import get_redis
from app.main import app


class FakeRedis:
    def __init__(self):
        self.values: dict[str, tuple[str, float]] = {}

    def set(self, key: str, value: str, ex: int, nx: bool = False):
        if nx and key in self.values and self.values[key][1] > time.monotonic():
            return None
        self.values[key] = (value, time.monotonic() + ex)
        return True

    def exists(self, key: str) -> bool:
        return self.get(key) is not None

    def get(self, key: str) -> str | None:
        item = self.values.get(key)
        if item is None:
            return None
        value, expires_at = item
        if expires_at <= time.monotonic():
            self.values.pop(key, None)
            return None
        return value

    def getdel(self, key: str) -> str | None:
        value = self.get(key)
        self.values.pop(key, None)
        return value


@pytest.fixture
def attendance_client():
    engine = create_engine(
        "sqlite+pysqlite:///:memory:",
        connect_args={"check_same_thread": False},
        poolclass=StaticPool,
    )
    Base.metadata.create_all(engine)
    test_session = sessionmaker(bind=engine, autoflush=False, expire_on_commit=False)
    redis = FakeRedis()

    def assign_sqlite_session_id(session, flush_context, instances):
        for item in session.new:
            if isinstance(item, AttendanceSession) and item.id is None:
                item.id = uuid.uuid4()

    event.listen(test_session, "before_flush", assign_sqlite_session_id)

    def override_get_db():
        db = test_session()
        try:
            yield db
        finally:
            db.close()

    app.dependency_overrides[get_db] = override_get_db
    app.dependency_overrides[get_redis] = lambda: redis

    student = User(
        id=uuid.uuid4(),
        id_number="000123",
        role="student",
        name="Ada Student",
        email="ada@example.com",
        password_hash=hash_password("student-password-123"),
    )
    lecturer = User(
        id=uuid.uuid4(),
        role="lecturer",
        name="Lee Lecturer",
        email="lee@example.com",
        password_hash=hash_password("lecturer-password-123"),
    )
    course = Course(
        id=uuid.uuid4(),
        code="SEN322",
        title="Software Engineering",
        capacity=100,
    )
    with test_session.begin() as db:
        db.add_all([student, lecturer, course])
        db.flush()
        db.add(CourseLecturer(course_id=course.id, user_id=lecturer.id))

    with TestClient(app) as client:
        yield client, test_session, redis, student, lecturer, course

    app.dependency_overrides.clear()
    Base.metadata.drop_all(engine)
    engine.dispose()


def access_token(client: TestClient, email: str, password: str) -> str:
    response = client.post(
        "/api/v1/auth/login",
        json={"email": email, "password": password},
    )
    assert response.status_code == 200, response.text
    return response.json()["token"]


def test_qr_checkin_records_existing_student_and_rejects_reuse(attendance_client):
    client, test_session, redis, student, lecturer, course = attendance_client
    lecturer_token = access_token(
        client,
        "lee@example.com",
        "lecturer-password-123",
    )
    session_response = client.post(
        "/api/v1/attendance/sessions",
        json={"course_id": str(course.id)},
        headers={"Authorization": f"Bearer {lecturer_token}"},
    )
    assert session_response.status_code == 201
    session_id = session_response.json()["session_id"]

    qr_response = client.get(
        f"/api/v1/attendance/sessions/{session_id}/qr",
        headers={"Authorization": f"Bearer {lecturer_token}"},
    )
    assert qr_response.status_code == 200
    qr = qr_response.json()
    assert qr["expires_in"] == 20
    assert redis.get(f"attendance:qr:{session_id}:{qr['token']}") == "1"

    challenge_response = client.post(
        "/api/v1/attendance/challenges",
        json={"session_id": session_id, "qr_token": qr["token"]},
    )
    assert challenge_response.status_code == 201
    assert challenge_response.json()["expires_in"] == 300
    challenge = challenge_response.json()["challenge_token"]

    mismatch = client.post(
        "/api/v1/attendance/scan",
        json={
            "challenge_token": challenge,
            "id_number": "000123",
            "full_name": "Someone Else",
        },
    )
    assert mismatch.status_code == 401

    recorded = client.post(
        "/api/v1/attendance/scan",
        json={
            "challenge_token": challenge,
            "id_number": "000123",
            "full_name": "  ADA   STUDENT ",
        },
    )
    assert recorded.status_code == 201
    assert recorded.json()["status"] == "recorded"

    reuse = client.post(
        "/api/v1/attendance/scan",
        json={
            "challenge_token": challenge,
            "id_number": "000123",
            "full_name": "Ada Student",
        },
    )
    assert reuse.status_code == 401

    duplicate_challenge = client.post(
        "/api/v1/attendance/challenges",
        json={"session_id": session_id, "qr_token": qr["token"]},
    )
    assert duplicate_challenge.status_code == 201
    duplicate = client.post(
        "/api/v1/attendance/scan",
        json={
            "challenge_token": duplicate_challenge.json()["challenge_token"],
            "id_number": "000123",
            "full_name": "Ada Student",
        },
    )
    assert duplicate.status_code == 409

    with test_session() as db:
        records = db.scalars(select(Attendance)).all()
        assert len(records) == 1
        assert records[0].student_id == student.id
        assert records[0].session_id == uuid.UUID(session_id)

    qr_key = f"attendance:qr:{session_id}:{qr['token']}"
    redis.values[qr_key] = ("1", time.monotonic() - 1)
    expired_qr = client.post(
        "/api/v1/attendance/challenges",
        json={"session_id": session_id, "qr_token": qr["token"]},
    )
    assert expired_qr.status_code == 401
    assert expired_qr.json()["error"] == "invalid_or_expired_qr"


def test_lecturer_routes_require_auth_and_course_assignment(attendance_client):
    client, test_session, redis, student, lecturer, course = attendance_client

    unauthenticated = client.post(
        "/api/v1/attendance/sessions",
        json={"course_id": str(course.id)},
    )
    assert unauthenticated.status_code == 401

    student_token = access_token(
        client,
        "ada@example.com",
        "student-password-123",
    )
    lecturer_token = access_token(
        client,
        "lee@example.com",
        "lecturer-password-123",
    )
    forbidden = client.post(
        "/api/v1/attendance/sessions",
        json={"course_id": str(course.id)},
        headers={"Authorization": f"Bearer {student_token}"},
    )
    assert forbidden.status_code == 403

    unassigned_course = Course(
        id=uuid.uuid4(),
        code="SEN999",
        title="Unassigned Course",
        capacity=20,
    )
    with test_session.begin() as db:
        db.add(unassigned_course)

    unassigned = client.post(
        "/api/v1/attendance/sessions",
        json={"course_id": str(unassigned_course.id)},
        headers={"Authorization": f"Bearer {lecturer_token}"},
    )
    assert unassigned.status_code == 403


def test_closed_session_rejects_new_challenges_and_checkins(attendance_client):
    client, test_session, redis, student, lecturer, course = attendance_client
    lecturer_token = access_token(
        client,
        "lee@example.com",
        "lecturer-password-123",
    )
    session_response = client.post(
        "/api/v1/attendance/sessions",
        json={"course_id": str(course.id)},
        headers={"Authorization": f"Bearer {lecturer_token}"},
    )
    session_id = session_response.json()["session_id"]
    qr = client.get(
        f"/api/v1/attendance/sessions/{session_id}/qr",
        headers={"Authorization": f"Bearer {lecturer_token}"},
    ).json()
    challenge = client.post(
        "/api/v1/attendance/challenges",
        json={"session_id": session_id, "qr_token": qr["token"]},
    ).json()["challenge_token"]

    closed = client.post(
        f"/api/v1/attendance/sessions/{session_id}/close",
        headers={"Authorization": f"Bearer {lecturer_token}"},
    )
    assert closed.status_code == 200
    assert closed.json()["closed_at"] is not None

    new_challenge = client.post(
        "/api/v1/attendance/challenges",
        json={"session_id": session_id, "qr_token": qr["token"]},
    )
    assert new_challenge.status_code == 409

    check_in = client.post(
        "/api/v1/attendance/scan",
        json={
            "challenge_token": challenge,
            "id_number": "000123",
            "full_name": "Ada Student",
        },
    )
    assert check_in.status_code == 409


def test_public_registration_is_disabled_for_trusted_student_ids(attendance_client):
    client, *_ = attendance_client

    response = client.post(
        "/api/v1/auth/register",
        json={
            "name": "Imposter Student",
            "email": "imposter@example.com",
            "password": "student-password-123",
            "role": "student",
            "id_number": "000123",
        },
    )
    assert response.status_code == 403
    assert response.json()["error"] == "account_provisioning_required"
