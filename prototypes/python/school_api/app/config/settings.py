import os
from pydantic_settings import BaseSettings, SettingsConfigDict


class Settings(BaseSettings):
    DATABASE_URL: str = "postgresql+psycopg://sen322:sen322pass@127.0.0.1:5432/sen322"
    REDIS_URL: str = "redis://127.0.0.1:6379/0"
    REG_MODE: str = os.environ.get("REG_MODE", "write-behind")
    JWT_SECRET: str = "sen322-dev-secret-change-me"
    LUA_SCRIPT_PATH: str = "/home/isaac/sen_322_project/redis/register.lua"
    STREAM_KEY: str = "reg:stream"
    GROUP_NAME: str = "reg_workers"

    model_config = SettingsConfigDict(env_file=".env", extra="ignore")


settings = Settings()
