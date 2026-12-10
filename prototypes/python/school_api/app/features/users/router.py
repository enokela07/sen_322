"""Authentication routes."""

from fastapi import APIRouter, Depends, HTTPException, status
from pydantic import BaseModel, EmailStr
from sqlalchemy import select
from sqlalchemy.orm import Session

from app.auth.dependencies import create_access_token, verify_password
from app.db.session import get_db
from app.features.users.models import User

router = APIRouter(prefix="/auth", tags=["auth"])


class LoginRequest(BaseModel):
    email: EmailStr
    password: str


@router.post("/register")
def register():
    raise HTTPException(
        status_code=status.HTTP_403_FORBIDDEN,
        detail={
            "error": "account_provisioning_required",
            "message": "Student IDs and staff roles must be provisioned from a trusted source.",
        },
    )


@router.post("/login")
def login(payload: LoginRequest, db: Session = Depends(get_db)):
    user = db.scalar(select(User).where(User.email == str(payload.email).lower()))
    if user is None or not verify_password(payload.password, user.password_hash):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail={
                "error": "invalid_credentials",
                "message": "Email or password is incorrect.",
            },
            headers={"WWW-Authenticate": "Bearer"},
        )

    return {
        "token": create_access_token(user),
        "user": {"id": str(user.id), "name": user.name, "role": user.role},
    }
