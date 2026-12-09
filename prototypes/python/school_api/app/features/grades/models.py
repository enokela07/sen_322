"""Grade ORM models."""

import uuid
from typing import TYPE_CHECKING

from sqlalchemy import (
    REAL,
    CheckConstraint,
    ForeignKey,
    Index,
    String,
    text,
)
from sqlalchemy.dialects.postgresql import UUID
from sqlalchemy.orm import Mapped, mapped_column, relationship

from app.db.base import Base

if TYPE_CHECKING:
    from app.features.enrollments.models import Enrollment


class Grade(Base):
    __tablename__ = "grades"
    __table_args__ = (
        CheckConstraint("score >= 0", name="ck_grades_score_non_negative"),
        CheckConstraint("max_score > 0", name="ck_grades_max_score_positive"),
        CheckConstraint("score <= max_score", name="ck_grades_score_lte_max"),
        Index("idx_grades_enrollment_id", "enrollment_id"),
    )

    id: Mapped[uuid.UUID] = mapped_column(
        UUID(as_uuid=True),
        primary_key=True,
        server_default=text("gen_random_uuid()"),
    )
    enrollment_id: Mapped[uuid.UUID] = mapped_column(
        ForeignKey("enrollments.id", ondelete="CASCADE"),
        nullable=False,
    )
    assessment: Mapped[str] = mapped_column(String(80), nullable=False)
    score: Mapped[float] = mapped_column(REAL, nullable=False)
    max_score: Mapped[float] = mapped_column(REAL, nullable=False)

    enrollment: Mapped["Enrollment"] = relationship(back_populates="grades")
