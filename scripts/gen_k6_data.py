#!/usr/bin/env python3
"""Export 50k seeded students (with pre-minted HS256 JWTs) and 50 courses for k6."""

import base64
import hashlib
import hmac
import json
import os
import subprocess
import time

OUT_DIR = "/home/isaac/sen_322_project/k6/data"
SECRET_VALUE = os.environ.get("JWT_SECRET")
if not SECRET_VALUE or len(SECRET_VALUE) < 32:
    raise SystemExit("Set JWT_SECRET to a secret containing at least 32 characters.")
SECRET = SECRET_VALUE.encode()


def b64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


HEADER_B64 = b64url(b'{"alg":"HS256","typ":"JWT"}')


def sign_jwt(sub: str, role: str, exp: int) -> str:
    payload = json.dumps({"sub": sub, "role": role, "exp": exp}, separators=(",", ":")).encode()
    signing_input = f"{HEADER_B64}.{b64url(payload)}"
    sig = hmac.new(SECRET, signing_input.encode(), hashlib.sha256).digest()
    return f"{signing_input}.{b64url(sig)}"


def psql_query(sql: str) -> list[str]:
    env = os.environ.copy()
    env["PGPASSWORD"] = "sen322pass"
    res = subprocess.run(
        ["psql", "-h", "127.0.0.1", "-U", "sen322", "-d", "sen322", "-tAc", sql],
        env=env,
        capture_output=True,
        text=True,
        check=True,
    )
    return [line for line in res.stdout.splitlines() if line.strip()]


def main() -> None:
    os.makedirs(OUT_DIR, exist_ok=True)
    exp = int(time.time()) + 86400 * 7

    students = psql_query("SELECT id::text FROM users WHERE role = 'student'")
    courses = psql_query(
        "SELECT id::text FROM courses ORDER BY (code = 'SEN322') DESC, code ASC"
    )

    tokens_path = os.path.join(OUT_DIR, "tokens.txt")
    with open(tokens_path, "w") as f:
        for sid in students:
            f.write(sign_jwt(sid, "student", exp) + "\n")

    courses_path = os.path.join(OUT_DIR, "courses.json")
    with open(courses_path, "w") as f:
        json.dump(courses, f)

    print(f"Generated {len(students)} JWTs -> {tokens_path}")
    print(f"Generated {len(courses)} courses -> {courses_path}")


if __name__ == "__main__":
    main()
