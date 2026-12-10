from contextlib import asynccontextmanager

from fastapi import FastAPI
from fastapi.exceptions import HTTPException
from fastapi.requests import Request
from fastapi.responses import JSONResponse
from redis import Redis

import app.db.models  # noqa: F401  # Register all ORM models.
from app.config.settings import settings
from app.core.write_behind import init_write_behind, stop_write_behind, wb_state
from app.features.courses.router import router as courses_router
from app.features.enrollments.router import router as enrollments_router
from app.features.grades.router import router as grades_router
from app.features.timetable.router import router as timetable_router
from app.features.users.router import router as users_router

API_PREFIX = "/api/v1"


@asynccontextmanager
async def lifespan(_app: FastAPI):
    if settings.REG_MODE == "write-behind":
        await init_write_behind()
    yield
    if settings.REG_MODE == "write-behind":
        await stop_write_behind()


app = FastAPI(title="School API (FastAPI Prototype)", version="0.1.0", lifespan=lifespan)

for feature_router in (
    users_router,
    courses_router,
    enrollments_router,
    grades_router,
    timetable_router,
):
    app.include_router(feature_router, prefix=API_PREFIX)


@app.get("/health")
def health():
    return {"status": "ok", "reg_mode": settings.REG_MODE, "framework": "fastapi"}


@app.get("/metrics/stream-lag")
async def stream_lag():
    stream_len = 0
    if wb_state.redis is not None:
        stream_len = await wb_state.redis.xlen(settings.STREAM_KEY)
    return {
        "stream_len": stream_len,
        "batches_flushed": wb_state.batches_flushed,
        "events_acked": wb_state.events_acked,
        "worker_errors": wb_state.worker_errors,
    }
