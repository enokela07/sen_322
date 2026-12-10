"""The QR attendance API is implemented in the Drogon C++ backend."""

from fastapi import APIRouter

router = APIRouter(prefix="/attendance", tags=["attendance"])
