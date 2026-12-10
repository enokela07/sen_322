"""Auth and user routes."""

from fastapi import APIRouter, Depends, HTTPException, status
from pydantic import BaseModel
from sqlalchemy import text
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from app.core.jwt_auth import hash_password, sign_jwt, verify_password
from app.db.session import get_db

router = APIRouter(prefix="/auth", tags=["auth"])


class RegisterBody(BaseModel):
    name: str
    email: str
    password: str
    role: str


class LoginBody(BaseModel):
    email: str
    password: str


@router.post("/register", status_code=status.HTTP_201_CREATED)
def register(body: RegisterBody, db: Session = Depends(get_db)):
    if body.role not in ("student", "lecturer", "admin"):
        raise HTTPException(
            status_code=400,
            detail={"error": "invalid_role", "message": "role must be student, lecturer, or admin"},
        )
    pw_hash = hash_password(body.password)
    try:
        row = db.execute(
            text(
                "INSERT INTO users (role, name, email, password_hash) "
                "VALUES (:role, :name, :email, :pw) RETURNING id::text, name, email, role"
            ),
            {"role": body.role, "name": body.name, "email": body.email, "pw": pw_hash},
        ).mappings().first()
        db.commit()
    except IntegrityError:
        db.rollback()
        raise HTTPException(
            status_code=409,
            detail={"error": "email_exists", "message": "Email already registered"},
        )
    return dict(row)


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
