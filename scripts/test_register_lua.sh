#!/usr/bin/env bash
set -euo pipefail

SCRIPT_PATH="/home/isaac/sen_322_project/redis/register.lua"
rcli() { docker exec -i sen322-redis redis-cli "$@"; }

# Clean any leftover test keys
rcli DEL seats:course-1 enrolled:course-1 reg:stream >/dev/null

# Load Lua script into Redis once and capture its SHA1 (same as C++ startup)
SHA=$(rcli -x SCRIPT LOAD < "$SCRIPT_PATH" | tr -d '\r')
echo "Loaded register.lua -> SHA: $SHA"

# Seed a 2-seat test course
rcli SET seats:course-1 2 >/dev/null

echo "1) Missing course:      $(rcli EVALSHA "$SHA" 3 seats:nope enrolled:nope reg:stream nope stu-1 req-0)"
echo "2) Student 1 registers: $(rcli EVALSHA "$SHA" 3 seats:course-1 enrolled:course-1 reg:stream course-1 stu-1 req-1)"
echo "3) Student 1 retries:   $(rcli EVALSHA "$SHA" 3 seats:course-1 enrolled:course-1 reg:stream course-1 stu-1 req-2)"
echo "4) Student 2 registers: $(rcli EVALSHA "$SHA" 3 seats:course-1 enrolled:course-1 reg:stream course-1 stu-2 req-3)"
echo "5) Student 3 (full):    $(rcli EVALSHA "$SHA" 3 seats:course-1 enrolled:course-1 reg:stream course-1 stu-3 req-4)"

echo ""
echo "Remaining seats: $(rcli GET seats:course-1)"
echo "Enrolled set:"
rcli SMEMBERS enrolled:course-1
echo "Stream entries (reg:stream):"
rcli XRANGE reg:stream - +

# Cleanup test keys
rcli DEL seats:course-1 enrolled:course-1 reg:stream >/dev/null
