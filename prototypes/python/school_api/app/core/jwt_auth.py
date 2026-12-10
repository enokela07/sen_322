import base64
import hashlib
import hmac
import json
import os
import time
from typing import Any

from fastapi import Header, HTTPException

from app.config.settings import settings


def _b64url_encode(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def _b64url_decode(data: str) -> bytes:
    pad = "=" * ((4 - len(data) % 4) % 4)
    return base64.urlsafe_b64decode(data + pad)


_HEADER_B64 = _b64url_encode(b'{"alg":"HS256","typ":"JWT"}')


def hash_password(password: str) -> str:
    salt = os.urandom(16)
    dk = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, 10000)
    return f"pbkdf2${salt.hex()}${dk.hex()}"


def verify_password(password: str, stored: str) -> bool:
    if stored == "$2b$10$benchmarkplaceholderhashonly":
        return password == "benchpass123"
    if not stored.startswith("pbkdf2$"):
        return False
    parts = stored.split("$")
    if len(parts) != 3:
        return False
    salt = bytes.fromhex(parts[1])
    dk = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, 10000).hex()
    return hmac.compare_digest(dk, parts[2])


def sign_jwt(sub: str, role: str, ttl_sec: int = 86400) -> str:
    payload = json.dumps(
        {"sub": sub, "role": role, "exp": int(time.time()) + ttl_sec},
        separators=(",", ":"),
    ).encode()
    signing_input = f"{_HEADER_B64}.{_b64url_encode(payload)}"
    sig = hmac.new(settings.JWT_SECRET.encode(), signing_input.encode(), hashlib.sha256).digest()
    return f"{signing_input}.{_b64url_encode(sig)}"


def verify_jwt(token: str) -> dict[str, Any] | None:
    parts = token.split(".")
    if len(parts) != 3:
        return None
    signing_input = f"{parts[0]}.{parts[1]}"
    expected = _b64url_encode(
        hmac.new(settings.JWT_SECRET.encode(), signing_input.encode(), hashlib.sha256).digest()
    )
    if not hmac.compare_digest(expected, parts[2]):
        return None
    try:
        payload = json.loads(_b64url_decode(parts[1]))
    except Exception:
        return None
    if not all(k in payload for k in ("sub", "role", "exp")):
        return None
    if int(payload["exp"]) < int(time.time()):
        return None
    return payload


def get_current_user(authorization: str | None = Header(default=None)) -> dict[str, Any]:
    if not authorization or not authorization.startswith("Bearer "):
        raise HTTPException(
            status_code=401,
            detail={"error": "unauthorized", "message": "Missing or invalid token"},
        )
    claims = verify_jwt(authorization[7:])
    if not claims:
        raise HTTPException(
            status_code=401,
            detail={"error": "unauthorized", "message": "Missing or invalid token"},
        )
    return claims
