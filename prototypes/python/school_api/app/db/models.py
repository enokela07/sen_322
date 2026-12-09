"""Import every feature model so SQLAlchemy knows the full metadata graph."""

from app.db.base import Base
from app.features.attendance.models import Attendance, AttendanceSession
from app.features.courses.models import Course, CourseLecturer
from app.features.enrollments.models import Enrollment
from app.features.grades.models import Grade
from app.features.timetable.models import TimetableSlot
from app.features.users.models import User

__all__ = [
    "Attendance",
    "AttendanceSession",
    "Base",
    "Course",
    "CourseLecturer",
    "Enrollment",
    "Grade",
    "TimetableSlot",
    "User",
]
