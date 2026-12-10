#!/usr/bin/env bash
set -euo pipefail

BASE="${1:-http://127.0.0.1:8080}"

echo "1) Health:"
curl -sS "$BASE/health"; echo

echo "2) Login as seeded student_00001@sen322.edu:"
LOGIN=$(curl -sS -X POST "$BASE/api/v1/auth/login" \
  -H "Content-Type: application/json" \
  -d '{"email":"student_00001@sen322.edu","password":"benchpass123"}')
TOKEN=$(echo "$LOGIN" | python3 -c "import sys,json; print(json.load(sys.stdin)['token'])")
echo "   Got JWT (${#TOKEN} chars)"

echo "3) GET /api/v1/courses (L1 cached):"
COURSES=$(curl -sS "$BASE/api/v1/courses" -H "Authorization: Bearer $TOKEN")
COURSE_ID=$(echo "$COURSES" | python3 -c "import sys,json; cs=json.load(sys.stdin); print([c['id'] for c in cs if c['code']=='SEN322'][0])")
echo "   Found SEN322 -> $COURSE_ID"

echo "4) First register (expect 202 pending or 201 enrolled):"
curl -sS -w " [HTTP %{http_code}]\n" -X POST "$BASE/api/v1/courses/$COURSE_ID/register" \
  -H "Authorization: Bearer $TOKEN" \
  -H "Content-Type: application/json" \
  -d '{}'

echo "5) Duplicate register (expect 409 already_enrolled):"
curl -sS -w " [HTTP %{http_code}]\n" -X POST "$BASE/api/v1/courses/$COURSE_ID/register" \
  -H "Authorization: Bearer $TOKEN" \
  -H "Content-Type: application/json" \
  -d '{}'

sleep 0.3

echo "6) Stream lag metrics:"
curl -sS "$BASE/metrics/stream-lag"; echo

echo "7) GET /api/v1/enrollments/me (persisted in Postgres):"
curl -sS "$BASE/api/v1/enrollments/me" -H "Authorization: Bearer $TOKEN"; echo
