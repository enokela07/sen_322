#!/usr/bin/env bash
set -euo pipefail

BASE="http://127.0.0.1:8080"
SERVER_BIN="/home/isaac/sen_322_project/core-cpp/build/sen322_server"
K6_SCRIPT="/home/isaac/sen_322_project/k6/register_burst.js"
SCENARIO="${SCENARIO:-spread}"
VUS="${VUS:-200}"
ITERS="${ITERS:-50000}"

if [[ -z "${JWT_SECRET:-}" || "${#JWT_SECRET}" -lt 32 ]]; then
    echo "Set JWT_SECRET to a secret containing at least 32 characters before running k6." >&2
    exit 1
fi

run_one() {
    local mode="$1"
    echo ""
    echo "=========================================================="
    echo "k6 HTTP Load Test: REG_MODE=$mode | SCENARIO=$SCENARIO | VUS=$VUS | ITERS=$ITERS"
    echo "=========================================================="

    PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -q -c \
        "TRUNCATE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"
    docker exec sen322-redis redis-cli DEL reg:stream >/dev/null

    JWT_SECRET="$JWT_SECRET" REG_MODE="$mode" "$SERVER_BIN" > "/tmp/sen322_k6_${mode}.log" 2>&1 &
    local pid=$!
    trap "kill $pid 2>/dev/null || true; wait $pid 2>/dev/null || true" RETURN

    for _ in $(seq 1 40); do
        if curl -sf "$BASE/health" >/dev/null 2>&1; then break; fi
        sleep 0.1
    done

    local t_k6_done
    BASE_URL="$BASE" SCENARIO="$SCENARIO" VUS="$VUS" ITERS="$ITERS" \
        k6 run --summary-trend-stats="med,p(95),p(99),max" "$K6_SCRIPT"
    t_k6_done=$(date +%s%3N)

    if [[ "$mode" == "write-behind" ]]; then
        local stream_len
        stream_len=$(docker exec sen322-redis redis-cli XLEN reg:stream | tr -d '\r')
        while true; do
            local acked
            acked=$(curl -sS "$BASE/metrics/stream-lag" | python3 -c "import sys,json; print(json.load(sys.stdin).get('events_acked',0))")
            if [[ "$acked" -ge "$stream_len" ]]; then break; fi
            sleep 0.05
        done
        local t_caught_up
        t_caught_up=$(date +%s%3N)
        echo "  PG Catch-up Lag after k6 burst: $((t_caught_up - t_k6_done)) ms (acked $stream_len events)"
    fi

    echo "  Postgres Verification:"
    PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -c "
        SELECT
            (SELECT count(*) FROM enrollments) AS enrollments,
            (SELECT coalesce(sum(seats_taken), 0) FROM courses) AS seats_taken,
            (SELECT count(*) FROM courses WHERE seats_taken > capacity) AS oversells;
    "

    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    trap - RETURN
}

run_one "write-behind"
run_one "direct"
