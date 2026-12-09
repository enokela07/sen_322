"""Course and lecturer-assignment ORM models."""

import uuid
from typing import TYPE_CHECKING

from sqlalchemy import (
    CheckConstraint,
    ForeignKey,
    Index,
    Integer,
    SmallInteger,
    String,
    text,
)
from sqlalchemy.dialects.postgresql import UUID
from sqlalchemy.orm import Mapped, mapped_column, relationship

from app.db.base import Base

if TYPE_CHECKING:
    from app.features.attendance.models import AttendanceSession
    from app.features.enrollments.models import Enrollment
    from app.features.timetable.models import TimetableSlot
    from app.features.users.models import User


class Course(Base):
    __tablename__ = "courses"
    __table_args__ = (
        CheckConstraint("units BETWEEN 1 AND 5", name="ck_courses_units"),
        CheckConstraint("capacity > 0", name="ck_courses_capacity"),
        CheckConstraint(
            "seats_taken >= 0 AND seats_taken <= capacity",
            name="ck_courses_seats_taken",
        ),
    )

    id: Mapped[uuid.UUID] = mapped_column(
        UUID(as_uuid=True),
        primary_key=True,
        server_default=text("gen_random_uuid()"),
    )
    code: Mapped[str] = mapped_column(String(20), nullable=False, unique=True)
    title: Mapped[str] = mapped_column(String(200), nullable=False)
    units: Mapped[int] = mapped_column(
        SmallInteger,
        nullable=False,
        server_default=text("3"),
    )
    capacity: Mapped[int] = mapped_column(Integer, nullable=False)
    seats_taken: Mapped[int] = mapped_column(
        Integer,
        nullable=False,
        server_default=text("0"),
    )

    lecturer_links: Mapped[list["CourseLecturer"]] = relationship(
        back_populates="course",
        cascade="all, delete-orphan",
        passive_deletes=True,
    )
    enrollments: Mapped[list["Enrollment"]] = relationship(
        back_populates="course",
        cascade="all, delete-orphan",
        passive_deletes=True,
    )
    attendance_sessions: Mapped[list["AttendanceSession"]] = relationship(
        back_populates="course",
        cascade="all, delete-orphan",
        passive_deletes=True,
    )
    timetable_slots: Mapped[list["TimetableSlot"]] = relationship(
        back_populates="course",
        cascade="all, delete-orphan",
        passive_deletes=True,
    )


class CourseLecturer(Base):
    __tablename__ = "course_lecturers"
    __table_args__ = (
        Index("idx_course_lecturers_user_id", "user_id"),
    )

    course_id: Mapped[uuid.UUID] = mapped_column(
        ForeignKey("courses.id", ondelete="CASCADE"),
        primary_key=True,
    )
    user_id: Mapped[uuid.UUID] = mapped_column(
        ForeignKey("users.id", ondelete="CASCADE"),
        primary_key=True,
    )

    course: Mapped["Course"] = relationship(back_populates="lecturer_links")
    user: Mapped["User"] = relationship(back_populates="course_links")
