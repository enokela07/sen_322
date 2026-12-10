#!/usr/bin/env bash
set -euo pipefail

BASE="http://127.0.0.1:8080"
K6_SCRIPT="/home/isaac/sen_322_project/k6/register_burst.js"
SCENARIO="${SCENARIO:-spread}"
VUS="${VUS:-200}"
ITERS="${ITERS:-50000}"

echo "=========================================================="
echo "PHP-Apache k6 Test: REG_MODE=direct | SCENARIO=$SCENARIO | VUS=$VUS | ITERS=$ITERS"
echo "=========================================================="

PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -q -c \
    "TRUNCATE enrollments CASCADE; UPDATE courses SET seats_taken = 0;"

docker rm -f sen322-php-apache >/dev/null 2>&1 || true
docker run -d --rm --name sen322-php-apache --network host sen322-php-apache >/dev/null
trap "docker rm -f sen322-php-apache >/dev/null 2>&1 || true" EXIT

for _ in $(seq 1 40); do
    if curl -sf "$BASE/health" >/dev/null 2>&1; then break; fi
    sleep 0.2
done

BASE_URL="$BASE" SCENARIO="$SCENARIO" VUS="$VUS" ITERS="$ITERS" \
    k6 run --summary-trend-stats="med,p(95),p(99),max" "$K6_SCRIPT" || true

echo "  Postgres Verification:"
PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -c "
    SELECT
        (SELECT count(*) FROM enrollments) AS enrollments,
        (SELECT coalesce(sum(seats_taken), 0) FROM courses) AS seats_taken,
        (SELECT count(*) FROM courses WHERE seats_taken > capacity) AS oversells;
"
