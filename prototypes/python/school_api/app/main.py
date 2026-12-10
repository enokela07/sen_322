from contextlib import asynccontextmanager

from fastapi import FastAPI
from fastapi.exceptions import HTTPException
from fastapi.requests import Request
from fastapi.responses import JSONResponse
from redis import Redis

import app.db.models  # noqa: F401  # Register all ORM models.
from app.config.settings import settings
from app.features.attendance.router import router as attendance_router
from app.features.courses.router import router as courses_router
from app.features.enrollments.router import router as enrollments_router
from app.features.grades.router import router as grades_router
from app.features.timetable.router import router as timetable_router
from app.features.users.router import router as users_router

API_PREFIX = "/api/v1"


@asynccontextmanager
async def lifespan(app: FastAPI):
    app.state.redis = Redis.from_url(settings.REDIS_URL, decode_responses=True)
    try:
        yield
    finally:
        app.state.redis.close()


app = FastAPI(title="School API", version="0.1.0", lifespan=lifespan)


@app.exception_handler(HTTPException)
async def http_exception_handler(request: Request, exc: HTTPException):
    if isinstance(exc.detail, dict):
        content = exc.detail
    else:
        content = {"error": "http_error", "message": str(exc.detail)}
    return JSONResponse(
        status_code=exc.status_code,
        content=content,
        headers=exc.headers,
    )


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
