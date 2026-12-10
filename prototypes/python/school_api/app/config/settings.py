from pydantic import Field, SecretStr, field_validator
from pydantic_settings import BaseSettings, SettingsConfigDict


class Settings(BaseSettings):
    DATABASE_URL: str
    JWT_SECRET_KEY: SecretStr
    REDIS_URL: str = "redis://localhost:6379/0"
    QR_TOKEN_TTL_SECONDS: int = Field(default=20, ge=15, le=20)
    CHECK_IN_CHALLENGE_TTL_SECONDS: int = Field(default=300, ge=60, le=300)
    ACCESS_TOKEN_TTL_MINUTES: int = Field(default=30, ge=1, le=1440)

    model_config = SettingsConfigDict(env_file=".env")

    @field_validator("JWT_SECRET_KEY")
    @classmethod
    def require_strong_jwt_secret(cls, value: SecretStr) -> SecretStr:
        if len(value.get_secret_value()) < 32:
            raise ValueError("JWT_SECRET_KEY must contain at least 32 characters.")
        return value


settings = Settings()
