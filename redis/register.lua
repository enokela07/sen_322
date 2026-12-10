-- Atomic course registration script (write-behind mode)
-- KEYS[1] = seats:{course_id}
-- KEYS[2] = enrolled:{course_id}
-- KEYS[3] = reg:stream
-- ARGV[1] = course_id
-- ARGV[2] = student_id
-- ARGV[3] = request_id

local seats_key    = KEYS[1]
local enrolled_key = KEYS[2]
local stream_key   = KEYS[3]

local course_id  = ARGV[1]
local student_id = ARGV[2]
local request_id = ARGV[3]

local seats = redis.call("GET", seats_key)
if not seats then
    return "course_not_found"
end

if redis.call("SISMEMBER", enrolled_key, student_id) == 1 then
    return "already_enrolled"
end

if tonumber(seats) <= 0 then
    return "course_full"
end

redis.call("DECR", seats_key)
redis.call("SADD", enrolled_key, student_id)
redis.call(
    "XADD", stream_key, "*",
    "course_id", course_id,
    "student_id", student_id,
    "request_id", request_id
)

return "pending"
