#!/usr/bin/env bash
set -euo pipefail

BASE="http://127.0.0.1:8080"
SERVER_BIN="/home/isaac/sen_322_project/core-cpp/build/sen322_server"

assert_eq() {
    local actual="$1" expected="$2" label="$3"
    if [[ "$actual" != "$expected" ]]; then
        echo "FAIL [$label]: expected '$expected', got '$actual'" >&2
        exit 1
    fi
    echo "  PASS: $label ($actual)"
}

reset_db_and_redis() {
    PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -q -c "
        TRUNCATE enrollments CASCADE;
        TRUNCATE attendance, attendance_sessions CASCADE;
        UPDATE courses SET seats_taken = 0;
        DELETE FROM users WHERE email = 'integration_test@sen322.edu';
        DELETE FROM courses WHERE code = 'TEST02';
        INSERT INTO courses (code, title, units, capacity, seats_taken)
        VALUES ('TEST02', '2-Seat Capacity Test', 2, 2, 0);
        INSERT INTO course_lecturers (course_id, user_id)
        SELECT c.id, u.id
        FROM courses c, users u
        WHERE c.code = 'TEST02' AND u.email = 'lecturer_001@sen322.edu';
    "
    docker exec sen322-redis redis-cli DEL reg:stream >/dev/null
}

run_mode_suite() {
    local mode="$1"
    local expect_reg_code="$2"
    echo ""
    echo "=========================================="
    echo "Integration Suite: REG_MODE=$mode"
    echo "=========================================="

    reset_db_and_redis

    JWT_SECRET="${JWT_SECRET:-sen322-integration-test-secret-change-me}" \
        REG_MODE="$mode" "$SERVER_BIN" > "/tmp/sen322_${mode}.log" 2>&1 &
    local pid=$!
    trap "kill $pid 2>/dev/null || true; wait $pid 2>/dev/null || true" RETURN

    for _ in $(seq 1 30); do
        if curl -sf "$BASE/health" >/dev/null 2>&1; then break; fi
        sleep 0.1
    done

    local health_mode
    health_mode=$(curl -sS "$BASE/health" | python3 -c "import sys,json; print(json.load(sys.stdin)['reg_mode'])")
    assert_eq "$health_mode" "$mode" "GET /health reg_mode"

    # 1. Public registration is disabled; trusted users are loaded from seed data.
    local reg_code
    reg_code=$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/auth/register" \
        -H "Content-Type: application/json" \
        -d '{"name":"Impersonator","email":"integration_test@sen322.edu","password":"secret123","role":"lecturer"}')
    assert_eq "$reg_code" "403" "POST /auth/register disabled"

    # 2. Bad password -> 401
    local bad_pw
    bad_pw=$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/auth/login" \
        -H "Content-Type: application/json" \
        -d '{"email":"student_00001@sen322.edu","password":"wrong"}')
    assert_eq "$bad_pw" "401" "POST /auth/login wrong password"

    # 3. Valid logins (stu1, stu2, stu3, lecturer)
    login_token() {
        curl -sS -X POST "$BASE/api/v1/auth/login" \
            -H "Content-Type: application/json" \
            -d "{\"email\":\"$1\",\"password\":\"$2\"}" \
        | python3 -c "import sys,json; print(json.load(sys.stdin)['token'])"
    }
    local tok1 tok2 tok3 tok_lec
    tok1=$(login_token "student_00001@sen322.edu" "benchpass123")
    tok2=$(login_token "student_00002@sen322.edu" "benchpass123")
    tok3=$(login_token "student_00003@sen322.edu" "benchpass123")
    tok_lec=$(login_token "lecturer_001@sen322.edu" "benchpass123")
    tok_other_lec=$(login_token "lecturer_002@sen322.edu" "benchpass123")

    # 4. Unauthenticated & tampered JWT -> 401
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" "$BASE/api/v1/courses")" "401" "GET /courses no token"
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" "$BASE/api/v1/courses" -H "Authorization: Bearer ${tok1}tampered")" "401" "GET /courses tampered JWT"

    # 5. Fetch TEST02 (2-seat course) ID
    local course_id
    course_id=$(curl -sS "$BASE/api/v1/courses" -H "Authorization: Bearer $tok1" \
        | python3 -c "import sys,json; cs=json.load(sys.stdin); print([c['id'] for c in cs if c['code']=='TEST02'][0])")

    # 6. Open an attendance session, issue a short-lived QR, exchange it for a challenge,
    # and verify identity and single-use attendance writes.
    local session_id qr_token challenge_token attendance_code
    session_id=$(curl -sS -X POST "$BASE/api/v1/attendance/sessions" \
        -H "Authorization: Bearer $tok_lec" -H "Content-Type: application/json" \
        -d "{\"course_id\":\"$course_id\"}" \
        | python3 -c "import sys,json; print(json.load(sys.stdin)['session_id'])")
    qr_token=$(curl -sS "$BASE/api/v1/attendance/sessions/$session_id/qr" \
        -H "Authorization: Bearer $tok_lec" \
        | python3 -c "import sys,json; print(json.load(sys.stdin)['token'])")
    challenge_token=$(curl -sS -X POST "$BASE/api/v1/attendance/challenges" \
        -H "Content-Type: application/json" \
        -d "{\"session_id\":\"$session_id\",\"qr_token\":\"$qr_token\"}" \
        | python3 -c "import sys,json; print(json.load(sys.stdin)['challenge_token'])")

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" \
        "$BASE/api/v1/attendance/sessions/$session_id/qr" \
        -H "Authorization: Bearer $tok_other_lec")" \
        "404" "Unassigned lecturer cannot issue attendance QR"

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" \
        -X POST "$BASE/api/v1/attendance/scan" \
        -H "Content-Type: application/json" \
        -d "{\"challenge_token\":\"$challenge_token\",\"id_number\":\"00000001\",\"full_name\":\"Wrong Name\"}")" \
        "401" "Attendance rejects mismatched student name"

    attendance_code=$(curl -sS -o /dev/null -w "%{http_code}" \
        -X POST "$BASE/api/v1/attendance/scan" \
        -H "Content-Type: application/json" \
        -d "{\"challenge_token\":\"$challenge_token\",\"id_number\":\"00000001\",\"full_name\":\"Student 1\"}")
    assert_eq "$attendance_code" "201" "Attendance check-in recorded"

    local duplicate_challenge
    duplicate_challenge=$(curl -sS -X POST "$BASE/api/v1/attendance/challenges" \
        -H "Content-Type: application/json" \
        -d "{\"session_id\":\"$session_id\",\"qr_token\":\"$qr_token\"}" \
        | python3 -c "import sys,json; print(json.load(sys.stdin)['challenge_token'])")
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" \
        -X POST "$BASE/api/v1/attendance/scan" \
        -H "Content-Type: application/json" \
        -d "{\"challenge_token\":\"$duplicate_challenge\",\"id_number\":\"00000001\",\"full_name\":\"Student 1\"}")" \
        "409" "Duplicate attendance check-in rejected"

    assert_eq "$(PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -tAc \
        "SELECT count(*) FROM attendance WHERE session_id = '$session_id'::uuid;")" \
        "1" "Exactly one attendance row persisted"

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" \
        -X POST "$BASE/api/v1/attendance/sessions/$session_id/close" \
        -H "Authorization: Bearer $tok_lec")" \
        "200" "Lecturer closes attendance session"

    # 7. Lecturer forbidden from registering -> 403
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/$course_id/register" -H "Authorization: Bearer $tok_lec" -H "Content-Type: application/json" -d '{}')" \
        "403" "POST /register lecturer forbidden"

    # 7. Non-existent course UUID -> 404
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/00000000-0000-0000-0000-000000000000/register" -H "Authorization: Bearer $tok1" -H "Content-Type: application/json" -d '{}')" \
        "404" "POST /register missing course"

    # 8. Student 1 registers (seat 1/2), retries (409), Student 2 registers (seat 2/2), Student 3 blocked (409 full)
    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/$course_id/register" -H "Authorization: Bearer $tok1" -H "Content-Type: application/json" -d '{}')" \
        "$expect_reg_code" "POST /register student 1 (seat 1/2)"

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/$course_id/register" -H "Authorization: Bearer $tok1" -H "Content-Type: application/json" -d '{}')" \
        "409" "POST /register student 1 duplicate"

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/$course_id/register" -H "Authorization: Bearer $tok2" -H "Content-Type: application/json" -d '{}')" \
        "$expect_reg_code" "POST /register student 2 (seat 2/2)"

    assert_eq "$(curl -sS -o /dev/null -w "%{http_code}" -X POST "$BASE/api/v1/courses/$course_id/register" -H "Authorization: Bearer $tok3" -H "Content-Type: application/json" -d '{}')" \
        "409" "POST /register student 3 course full"

    # 9. Wait briefly for FlushWorker in write-behind mode, then verify Postgres + /enrollments/me
    sleep 0.3
    local my_count
    my_count=$(curl -sS "$BASE/api/v1/enrollments/me" -H "Authorization: Bearer $tok1" \
        | python3 -c "import sys,json; print(len(json.load(sys.stdin)))")
    assert_eq "$my_count" "1" "GET /enrollments/me persisted for student 1"

    local seats_taken
    seats_taken=$(PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -tAc "SELECT seats_taken FROM courses WHERE code = 'TEST02';")
    assert_eq "$seats_taken" "2" "Postgres TEST02 seats_taken == 2 (0 oversells)"

    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    trap - RETURN
}

run_mode_suite "write-behind" "202"
run_mode_suite "direct" "201"

# Clean up temporary TEST02 course & test user
PGPASSWORD=sen322pass psql -h 127.0.0.1 -U sen322 -d sen322 -q -c "
    TRUNCATE enrollments CASCADE;
    UPDATE courses SET seats_taken = 0;
    DELETE FROM users WHERE email = 'integration_test@sen322.edu';
    DELETE FROM courses WHERE code = 'TEST02';
"
docker exec sen322-redis redis-cli DEL reg:stream >/dev/null

echo ""
echo "ALL INTEGRATION TESTS PASSED IN BOTH MODES!"
