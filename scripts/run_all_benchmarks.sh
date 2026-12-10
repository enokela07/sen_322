#!/usr/bin/env bash
set -euo pipefail

BASE_PORT="${BASE_PORT:-8080}"
BENCH_BIN="/home/isaac/sen_322_project/core-cpp/build/bench_http_epoll"
CPP_BIN="/home/isaac/sen_322_project/core-cpp/build/sen322_server"
FASTAPI_DIR="/home/isaac/sen_322_project/prototypes/python/school_api"
UVICORN="$FASTAPI_DIR/.venv/bin/uvicorn"

if [[ -z "${JWT_SECRET:-}" || "${#JWT_SECRET}" -lt 32 ]]; then
    echo "Set JWT_SECRET to a secret containing at least 32 characters before running benchmarks." >&2
    exit 1
fi

reset_state() {
    pkill -f "uvicorn app.main:app" >/dev/null 2>&1 || true
    pkill -f "sen322_server" >/dev/null 2>&1 || true
    docker rm -f sen322-php-apache >/dev/null 2>&1 || true
    sleep 0.3
    PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -q -c \
        "TRUNCATE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"
    docker exec sen322-redis redis-cli DEL reg:stream sen322:hydrate_lock >/dev/null
}

verify_pg() {
    PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -tAc "
        SELECT '  PG Verify -> enrollments=' || (SELECT count(*) FROM enrollments)
            || '  seats_taken=' || (SELECT coalesce(sum(seats_taken),0) FROM courses)
            || '  oversells=' || (SELECT count(*) FROM courses WHERE seats_taken > capacity);
    "
}

wait_health() {
    local port="$1"
    for _ in $(seq 1 60); do
        if curl -sf "http://127.0.0.1:${port}/health" >/dev/null 2>&1; then return 0; fi
        sleep 0.15
    done
    echo "Health check failed on port $port" >&2
    return 1
}

wait_writebehind_catchup() {
    local port="$1" t0="$2"
    local stream_len
    stream_len=$(docker exec sen322-redis redis-cli XLEN reg:stream | tr -d '\r')
    for _ in $(seq 1 300); do
        local pg_cnt
        pg_cnt=$(PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -tAc "SELECT count(*) FROM enrollments;")
        if [[ "$pg_cnt" -ge "$stream_len" ]]; then break; fi
        sleep 0.03
    done
    local t1
    t1=$(date +%s%3N)
    echo "  PG Catch-up Lag: $((t1 - t0)) ms (stream_len=$stream_len)"
}

run_cpp() {
    local mode="$1" scenario="$2" port="$3" label="$4"
    reset_state
    JWT_SECRET="$JWT_SECRET" REG_MODE="$mode" "$CPP_BIN" > "/tmp/bench_cpp_${mode}.log" 2>&1 &
    local pid=$!
    wait_health "$port"
    "$BENCH_BIN" --port "$port" --conns 200 --threads 2 --iters 50000 --scenario "$scenario" --label "$label"
    local t0
    t0=$(date +%s%3N)
    if [[ "$mode" == "write-behind" ]]; then
        wait_writebehind_catchup "$port" "$t0"
    fi
    verify_pg
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}

run_fastapi() {
    local mode="$1" label="$2"
    reset_state
    (
        cd "$FASTAPI_DIR"
        REG_MODE="$mode" "$UVICORN" app.main:app \
            --host 127.0.0.1 --port 8081 --workers 4 --no-access-log --log-level warning \
            > "/tmp/bench_fastapi_${mode}.log" 2>&1
    ) &
    local pid=$!
    wait_health "$BASE_PORT"
    "$BENCH_BIN" --port "$BASE_PORT" --conns 200 --threads 2 --iters 50000 --scenario spread --label "$label"
    local t0
    t0=$(date +%s%3N)
    if [[ "$mode" == "write-behind" ]]; then
        wait_writebehind_catchup "$BASE_PORT" "$t0"
    fi
    verify_pg
    pkill -f "uvicorn app.main:app" 2>/dev/null || true
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}

run_php() {
    local iters="$1" label="$2"
    reset_state
    docker rm -f sen322-php-apache >/dev/null 2>&1 || true
    docker run -d --rm --name sen322-php-apache --network host sen322-php-apache >/dev/null
    wait_health "$BASE_PORT"
    "$BENCH_BIN" --port "$BASE_PORT" --conns 200 --threads 2 --iters "$iters" --scenario spread --label "$label"
    verify_pg
    docker rm -f sen322-php-apache >/dev/null 2>&1 || true
}

if [[ "${ONLY_FASTAPI:-0}" != "1" ]]; then
    # 1. C++ Drogon (Nginx :8080 and Direct :8081)
    run_cpp "write-behind" "spread" 8080 "C++ Drogon [write-behind] via Nginx :8080 (50 courses)"
    run_cpp "write-behind" "hot"    8080 "C++ Drogon [write-behind] via Nginx :8080 (1 hot course)"
    run_cpp "write-behind" "spread" 8081 "C++ Drogon [write-behind] direct :8081 (no Nginx hop)"
    run_cpp "direct"       "spread" 8080 "C++ Drogon [direct PG] via Nginx :8080 (50 courses)"
fi

# 2. FastAPI (fixed 4x6=24 PG pool)
run_fastapi "write-behind" "FastAPI 4w [write-behind] via Nginx :8080 (50 courses)"
run_fastapi "direct"       "FastAPI 4w [direct PG, fixed 24-pool] via Nginx :8080"

if [[ "${ONLY_FASTAPI:-0}" != "1" ]]; then
    # 3. PHP 8.3 + Apache (15k requests)
    run_php 15000 "PHP 8.3 + Apache [direct PG] via Nginx :8080 (15k reqs)"
fi
