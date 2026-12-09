"""Timetable ORM models."""

import uuid
from datetime import time
from typing import TYPE_CHECKING

from sqlalchemy import (
    CheckConstraint,
    ForeignKey,
    Index,
    SmallInteger,
    String,
    Time,
    UniqueConstraint,
    text,
)
from sqlalchemy.dialects.postgresql import UUID
from sqlalchemy.orm import Mapped, mapped_column, relationship

from app.db.base import Base

if TYPE_CHECKING:
    from app.features.courses.models import Course


class TimetableSlot(Base):
    __tablename__ = "timetable_slots"
    __table_args__ = (
        CheckConstraint("day BETWEEN 1 AND 7", name="ck_timetable_slots_day"),
        CheckConstraint(
            "end_time > start_time",
            name="ck_timetable_slots_time_order",
        ),
        UniqueConstraint(
            "room",
            "day",
            "start_time",
            name="uq_timetable_room_day_start",
        ),
        Index("idx_timetable_slots_course_id", "course_id"),
    )

    id: Mapped[uuid.UUID] = mapped_column(
        UUID(as_uuid=True),
        primary_key=True,
        server_default=text("gen_random_uuid()"),
    )
    course_id: Mapped[uuid.UUID] = mapped_column(
        ForeignKey("courses.id", ondelete="CASCADE"),
        nullable=False,
    )
    room: Mapped[str] = mapped_column(String(40), nullable=False)
    day: Mapped[int] = mapped_column(SmallInteger, nullable=False)
    start_time: Mapped[time] = mapped_column(Time, nullable=False)
    end_time: Mapped[time] = mapped_column(Time, nullable=False)

    course: Mapped["Course"] = relationship(back_populates="timetable_slots")
