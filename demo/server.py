#!/usr/bin/env python3
"""Minimal SSE demo server for SEN 322 live registration load benchmark."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import subprocess
import threading
import time
import urllib.parse
import urllib.request

ROOT = "/home/isaac/sen_322_project"
BENCH_BIN = f"{ROOT}/core-cpp/build/bench_http_epoll"
CPP_BIN = f"{ROOT}/core-cpp/build/sen322_server"
TIMETABLE_BIN = f"{ROOT}/core-cpp/build/timetable_cli"
FASTAPI_DIR = f"{ROOT}/prototypes/python/school_api"
UVICORN = f"{FASTAPI_DIR}/.venv/bin/uvicorn"
INDEX_HTML = f"{ROOT}/demo/index.html"

RUN_LOCK = threading.Lock()

STACKS = {
    "cpp_wb_direct": {"name": "C++ Drogon (Write-Behind · Direct :8081)", "port": 8081, "mode": "write-behind", "kind": "cpp"},
    "cpp_wb":        {"name": "C++ Drogon (Write-Behind · Nginx :8080)",  "port": 8080, "mode": "write-behind", "kind": "cpp"},
    "cpp_direct":    {"name": "C++ Drogon (Direct Postgres)",             "port": 8080, "mode": "direct",       "kind": "cpp"},
    "fastapi_wb":    {"name": "FastAPI 4w (Write-Behind)",                "port": 8080, "mode": "write-behind", "kind": "fastapi"},
    "php":           {"name": "PHP 8.3 + Apache (Direct Postgres)",       "port": 8080, "mode": "direct",       "kind": "php"},
}


def pg_env() -> dict[str, str]:
    env = os.environ.copy()
    env["PGPASSWORD"] = "sen322pass"
    return env


def psql_query(sql: str) -> str:
    res = subprocess.run(
        ["psql", "-h", "127.0.0.1", "-U", "sen322", "-d", "sen322", "-tAc", sql],
        env=pg_env(),
        capture_output=True,
        text=True,
        check=True,
    )
    return res.stdout.strip()


def stop_all_backends() -> None:
    subprocess.run(["pkill", "-f", "sen322_server"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(["pkill", "-f", "uvicorn app.main:app"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(["docker", "rm", "-f", "sen322-php-apache"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.25)


def reset_state() -> None:
    stop_all_backends()
    psql_query("TRUNCATE enrollments CASCADE; UPDATE courses SET seats_taken = 0;")
    subprocess.run(
        ["docker", "exec", "sen322-redis", "redis-cli", "DEL", "reg:stream", "sen322:hydrate_lock"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def wait_health(port: int, timeout_s: float = 12.0) -> bool:
    deadline = time.monotonic() + timeout_s
    url = f"http://127.0.0.1:{port}/health"
    while time.monotonic() < deadline:
        try:
            with urllib.request.urlopen(url, timeout=1.0) as r:
                if r.status == 200:
                    return True
        except Exception:
            pass
        time.sleep(0.12)
    return False


class DemoHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt: str, *args) -> None:
        return  # Keep terminal clean

    def _send_sse(self, obj: dict) -> None:
        line = f"data: {json.dumps(obj)}\n\n".encode()
        self.wfile.write(line)
        self.wfile.flush()

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path in ("/", "/index.html"):
            with open(INDEX_HTML, "rb") as f:
                data = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if parsed.path == "/api/timetable/defaults":
            qs = urllib.parse.parse_qs(parsed.query)
            sem = qs.get("semester", ["1"])[0]
            if sem not in ("1", "2"):
                self.send_error(400, "Invalid semester")
                return
            out = subprocess.check_output([TIMETABLE_BIN, "--defaults", "--semester", sem], text=True)
            payload = out.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return

        if parsed.path == "/api/timetable/generate":
            qs = urllib.parse.parse_qs(parsed.query)
            sem = qs.get("semester", ["1"])[0]
            rooms = qs.get("rooms", ["11"])[0]
            assign = qs.get("assign", [""])[0]
            if sem not in ("1", "2"):
                self.send_error(400, "Invalid semester")
                return
            try:
                cmd = [TIMETABLE_BIN, "--semester", sem, "--rooms", str(int(rooms))]
                if assign:
                    cmd += ["--assign", assign]
                out = subprocess.check_output(cmd, text=True)
                d = json.loads(out)
                v = d["verify"]
                print(
                    f"[timetable_cli] sem={d['semester']} | rooms={d['num_rooms']} | ok={d['ok']} | "
                    f"{d['course_count']} courses | {d['elapsed_us']:.1f} us | "
                    f"clashes: room={v['room_clashes']} lecturer={v['lecturer_clashes']} level={v['level_clashes']}",
                    flush=True,
                )
                payload = out.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)
            except Exception as e:
                self.send_error(500, str(e))
            return

        if parsed.path == "/api/run":
            qs = urllib.parse.parse_qs(parsed.query)
            stack_key = qs.get("stack", ["cpp_wb_direct"])[0]
            scenario = qs.get("scenario", ["spread"])[0]
            iters = int(qs.get("iters", ["50000"])[0])
            iters = max(1000, min(50000, iters))

            if stack_key not in STACKS or scenario not in ("spread", "hot"):
                self.send_error(400, "Invalid stack or scenario")
                return

            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.end_headers()

            if not RUN_LOCK.acquire(blocking=False):
                self._send_sse({"type": "error", "message": "A benchmark is already running."})
                return

            spec = STACKS[stack_key]
            backend_proc = None
            bench_proc = None
            try:
                self._send_sse({"type": "phase", "text": "Resetting Postgres & Redis..."})
                reset_state()

                print(f"\n==================== LIVE DEMO: {spec['name']} ({iters:,} reqs, {scenario}) ====================", flush=True)
                self._send_sse({"type": "phase", "text": f"Starting {spec['name']}..."})
                env = os.environ.copy()
                env["REG_MODE"] = spec["mode"]

                if spec["kind"] == "cpp":
                    backend_proc = subprocess.Popen([CPP_BIN], env=env)
                elif spec["kind"] == "fastapi":
                    backend_proc = subprocess.Popen(
                        [
                            UVICORN, "app.main:app",
                            "--host", "127.0.0.1", "--port", "8081",
                            "--workers", "4", "--no-access-log", "--log-level", "info",
                        ],
                        cwd=FASTAPI_DIR,
                        env=env,
                    )
                elif spec["kind"] == "php":
                    subprocess.run(
                        ["docker", "run", "-d", "--rm", "--name", "sen322-php-apache", "--network", "host", "sen322-php-apache"],
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        check=True,
                    )

                if not wait_health(spec["port"]):
                    self._send_sse({"type": "error", "message": "Backend failed health check."})
                    return

                self._send_sse({"type": "phase", "text": f"Running {iters:,} authenticated requests..."})
                bench_proc = subprocess.Popen(
                    [
                        BENCH_BIN,
                        "--port", str(spec["port"]),
                        "--conns", "200",
                        "--threads", "2",
                        "--iters", str(iters),
                        "--scenario", scenario,
                        "--json-stream",
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    text=True,
                    bufsize=1,
                )

                assert bench_proc.stdout is not None
                for raw in bench_proc.stdout:
                    raw = raw.strip()
                    if not raw:
                        continue
                    try:
                        evt = json.loads(raw)
                        self._send_sse(evt)
                    except json.JSONDecodeError:
                        pass
                bench_proc.wait()

                lag_ms = 0
                if spec["mode"] == "write-behind":
                    self._send_sse({"type": "phase", "text": "Waiting for Postgres batch flush..."})
                    t0 = time.monotonic()
                    stream_len = int(
                        subprocess.check_output(
                            ["docker", "exec", "sen322-redis", "redis-cli", "XLEN", "reg:stream"],
                            text=True,
                        ).strip()
                    )
                    for _ in range(400):
                        pg_cnt = int(psql_query("SELECT count(*) FROM enrollments;"))
                        if pg_cnt >= stream_len:
                            break
                        time.sleep(0.03)
                    lag_ms = int((time.monotonic() - t0) * 1000)

                ver = psql_query(
                    "SELECT (SELECT count(*) FROM enrollments) || ',' || "
                    "(SELECT coalesce(sum(seats_taken),0) FROM courses) || ',' || "
                    "(SELECT count(*) FROM courses WHERE seats_taken > capacity);"
                )
                enrollments, seats_taken, oversells = [int(x) for x in ver.split(",")]
                print(
                    f"[postgres verify] enrollments={enrollments:,} | seats_taken={seats_taken:,} | "
                    f"oversells={oversells} | flush_lag={lag_ms}ms",
                    flush=True,
                )
                self._send_sse({
                    "type": "verify",
                    "stack": spec["name"],
                    "stack_key": stack_key,
                    "scenario": scenario,
                    "lag_ms": lag_ms,
                    "enrollments": enrollments,
                    "seats_taken": seats_taken,
                    "oversells": oversells,
                })
            except BrokenPipeError:
                pass
            except Exception as e:
                try:
                    self._send_sse({"type": "error", "message": str(e)})
                except Exception:
                    pass
            finally:
                if bench_proc and bench_proc.poll() is None:
                    bench_proc.terminate()
                if backend_proc and backend_proc.poll() is None:
                    backend_proc.terminate()
                stop_all_backends()
                RUN_LOCK.release()
            return

        self.send_error(404)


if __name__ == "__main__":
    port = int(os.environ.get("DEMO_PORT", "9000"))
    server = ThreadingHTTPServer(("127.0.0.1", port), DemoHandler)
    print(f"SEN 322 Live Demo running at http://127.0.0.1:{port}")
    server.serve_forever()
