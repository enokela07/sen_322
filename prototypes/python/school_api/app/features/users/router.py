"""Authentication routes."""

from fastapi import APIRouter, Depends
from fastapi.responses import JSONResponse
from pydantic import BaseModel
from sqlalchemy import text
from sqlalchemy.orm import Session

from app.core.jwt_auth import sign_jwt, verify_password
from app.db.session import get_db

router = APIRouter(prefix="/auth", tags=["auth"])


class LoginBody(BaseModel):
    email: str
    password: str


@router.post("/register")
def register():
    return JSONResponse(
        status_code=403,
        content={
            "error": "account_provisioning_required",
            "message": "Accounts must be provisioned by an administrator",
        },
    )


@router.post("/login")
def login(body: LoginBody, db: Session = Depends(get_db)):
    row = db.execute(
        text("SELECT id::text, name, role, password_hash FROM users WHERE email = :email"),
        {"email": body.email},
    ).mappings().first()
    if not row or not verify_password(body.password, row["password_hash"]):
        raise HTTPException(
            status_code=401,
            detail={"error": "invalid_credentials", "message": "Invalid email or password"},
        )
    token = sign_jwt(row["id"], row["role"])
    return {
        "token": token,
        "user": {"id": row["id"], "name": row["name"], "role": row["role"]},
    }
