from fastapi import FastAPI

import app.db.models  # noqa: F401  # Register all ORM models.
from app.features.attendance.router import router as attendance_router
from app.features.courses.router import router as courses_router
from app.features.enrollments.router import router as enrollments_router
from app.features.grades.router import router as grades_router
from app.features.timetable.router import router as timetable_router
from app.features.users.router import router as users_router

API_PREFIX = "/api/v1"

app = FastAPI(title="School API", version="0.1.0")

for feature_router in (
    users_router,
    courses_router,
    enrollments_router,
    grades_router,
    attendance_router,
    timetable_router,
):
    app.include_router(feature_router, prefix=API_PREFIX)


@app.get("/")
def root():
    return "Hello World"
