import asyncio
import os
from dataclasses import dataclass

import psycopg
import redis.asyncio as aioredis
from redis.exceptions import ResponseError

from app.config.settings import settings

BATCH_FLUSH_SQL = """
WITH inserted AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT * FROM unnest(%s::uuid[], %s::uuid[], %s::uuid[])
    ON CONFLICT DO NOTHING
    RETURNING course_id
),
counts AS (
    SELECT course_id, COUNT(*)::int AS delta
    FROM inserted
    GROUP BY course_id
)
UPDATE courses c
SET seats_taken = c.seats_taken + counts.delta
FROM counts
WHERE c.id = counts.course_id
"""


@dataclass
class WriteBehindState:
    redis: aioredis.Redis | None = None
    lua_sha: str = ""
    worker_task: asyncio.Task | None = None
    batches_flushed: int = 0
    events_acked: int = 0
    worker_errors: int = 0


wb_state = WriteBehindState()


def _pg_dsn() -> str:
    return settings.DATABASE_URL.replace("postgresql+psycopg://", "postgresql://")


async def init_write_behind() -> None:
    wb_state.redis = aioredis.from_url(
        settings.REDIS_URL,
        decode_responses=True,
        max_connections=64,
    )
    with open(settings.LUA_SCRIPT_PATH, "r", encoding="utf-8") as f:
        lua_src = f.read()
    wb_state.lua_sha = await wb_state.redis.script_load(lua_src)

    try:
        await wb_state.redis.xgroup_create(
            settings.STREAM_KEY, settings.GROUP_NAME, id="0", mkstream=True
        )
    except ResponseError as exc:
        if "BUSYGROUP" not in str(exc):
            raise

    # Guard hydration across multi-worker uvicorn startup so late workers don't reset seats mid-traffic
    got_lock = await wb_state.redis.set("sen322:hydrate_lock", os.getpid(), nx=True, ex=5)
    if got_lock:
        with psycopg.connect(_pg_dsn()) as conn:
            with conn.cursor() as cur:
                cur.execute("SELECT id::text, (capacity - seats_taken) FROM courses")
                courses = cur.fetchall()
                pipe = wb_state.redis.pipeline(transaction=False)
                for cid, remaining in courses:
                    pipe.set(f"seats:{cid}", str(remaining))
                    pipe.delete(f"enrolled:{cid}")
                if courses:
                    await pipe.execute()

                cur.execute("SELECT course_id::text, student_id::text FROM enrollments")
                enrollments = cur.fetchall()
                if enrollments:
                    pipe = wb_state.redis.pipeline(transaction=False)
                    for i, (cid, sid) in enumerate(enrollments, 1):
                        pipe.sadd(f"enrolled:{cid}", sid)
                        if i % 5000 == 0:
                            await pipe.execute()
                            pipe = wb_state.redis.pipeline(transaction=False)
                    await pipe.execute()

    wb_state.worker_task = asyncio.create_task(_flush_loop())


async def stop_write_behind() -> None:
    if wb_state.worker_task:
        wb_state.worker_task.cancel()
        try:
            await wb_state.worker_task
        except asyncio.CancelledError:
            pass
    if wb_state.redis:
        await wb_state.redis.aclose()


def _flush_batch_sync(conn: psycopg.Connection, cids: list[str], sids: list[str], rids: list[str]) -> None:
    with conn.cursor() as cur:
        cur.execute(BATCH_FLUSH_SQL, (cids, sids, rids))
    conn.commit()


async def _flush_loop() -> None:
    consumer = f"py-worker-{os.getpid()}"
    conn = psycopg.connect(_pg_dsn())
    try:
        while True:
            assert wb_state.redis is not None
            res = await wb_state.redis.xreadgroup(
                groupname=settings.GROUP_NAME,
                consumername=consumer,
                streams={settings.STREAM_KEY: ">"},
                count=200,
                block=50,
            )
            if not res:
                continue

            ack_ids: list[str] = []
            cids: list[str] = []
            sids: list[str] = []
            rids: list[str] = []
            for _stream, entries in res:
                for entry_id, fields in entries:
                    ack_ids.append(entry_id)
                    cids.append(fields["course_id"])
                    sids.append(fields["student_id"])
                    rids.append(fields["request_id"])

            if not ack_ids:
                continue

            try:
                await asyncio.to_thread(_flush_batch_sync, conn, cids, sids, rids)
                await wb_state.redis.xack(settings.STREAM_KEY, settings.GROUP_NAME, *ack_ids)
                wb_state.batches_flushed += 1
                wb_state.events_acked += len(ack_ids)
            except Exception:
                wb_state.worker_errors += 1
                conn.rollback()
                await asyncio.sleep(0.05)
    finally:
        conn.close()
