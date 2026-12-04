"""Backend settings. Everything comes from environment variables (never from source code)."""

import os
from collections.abc import Mapping
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_DATABASE = "/data/gateway.db"
DEFAULT_MQTT_PORT = 1883
DEFAULT_SIMULATOR_URL = "http://simulator:5021"
DEFAULT_CORS_ORIGINS = "http://localhost:3000"
DEFAULT_HTTP_PORT = 8000
DEFAULT_FAULT_RATE = 30
DEFAULT_AI_RATE = 10
DEFAULT_LLM_TIMEOUT_SECONDS = 20
MAX_PORT = 65535


class ConfigError(ValueError):
    """An environment variable has an invalid value."""


def _port(environ: Mapping[str, str], name: str, default: int) -> int:
    raw = environ.get(name, "").strip()
    if not raw:
        return default
    try:
        value = int(raw)
    except ValueError as error:
        raise ConfigError(f"{name} must be an integer") from error
    if not 1 <= value <= MAX_PORT:
        raise ConfigError(f"{name} must be 1-{MAX_PORT}")
    return value


def _non_negative(environ: Mapping[str, str], name: str, default: int) -> int:
    raw = environ.get(name, "").strip()
    if not raw:
        return default
    try:
        value = int(raw)
    except ValueError as error:
        raise ConfigError(f"{name} must be an integer") from error
    if value < 0:
        raise ConfigError(f"{name} must not be negative")
    return value


@dataclass(frozen=True)
class Settings:
    database_path: Path
    mqtt_host: str | None
    mqtt_port: int
    mqtt_username: str | None
    mqtt_password: str | None
    simulator_url: str
    cors_origins: tuple[str, ...]
    http_host: str
    http_port: int
    #: Fault injections allowed per minute for everyone together; 0 turns the limit off.
    fault_rate_per_minute: int = DEFAULT_FAULT_RATE
    #: Optional AI explanation. Without a model and a key the backend answers rule-based only.
    llm_provider: str = "gemini"
    llm_model: str | None = None
    llm_api_key: str | None = field(default=None, repr=False)
    llm_timeout_seconds: int = DEFAULT_LLM_TIMEOUT_SECONDS
    #: LLM calls per minute for everyone together; over the limit the answer is rule-based.
    ai_rate_per_minute: int = DEFAULT_AI_RATE

    @property
    def llm_configured(self) -> bool:
        return self.llm_provider == "gemini" and bool(self.llm_model) and bool(self.llm_api_key)

    @classmethod
    def from_env(cls, environ: Mapping[str, str] | None = None) -> "Settings":
        env = os.environ if environ is None else environ
        origins = env.get("MACHINAEDGE_CORS_ORIGINS", DEFAULT_CORS_ORIGINS)
        return cls(
            database_path=Path(env.get("MACHINAEDGE_DB_PATH", DEFAULT_DATABASE)),
            mqtt_host=env.get("MACHINAEDGE_MQTT_HOST") or None,
            mqtt_port=_port(env, "MACHINAEDGE_MQTT_PORT", DEFAULT_MQTT_PORT),
            mqtt_username=env.get("MACHINAEDGE_MQTT_USERNAME") or None,
            mqtt_password=env.get("MACHINAEDGE_MQTT_PASSWORD") or None,
            simulator_url=env.get("MACHINAEDGE_SIMULATOR_CONTROL_URL", DEFAULT_SIMULATOR_URL),
            cors_origins=tuple(o.strip() for o in origins.split(",") if o.strip()),
            # Localhost by default; the Compose file sets 0.0.0.0 inside the container.
            http_host=env.get("MACHINAEDGE_BACKEND_HOST", "127.0.0.1"),
            http_port=_port(env, "MACHINAEDGE_BACKEND_PORT", DEFAULT_HTTP_PORT),
            fault_rate_per_minute=_non_negative(
                env, "MACHINAEDGE_FAULT_RATE_PER_MINUTE", DEFAULT_FAULT_RATE
            ),
            llm_provider=env.get("MACHINAEDGE_LLM_PROVIDER", "gemini").strip().lower() or "gemini",
            llm_model=env.get("MACHINAEDGE_LLM_MODEL", "").strip() or None,
            llm_api_key=env.get("MACHINAEDGE_LLM_API_KEY", "").strip() or None,
            llm_timeout_seconds=_non_negative(
                env, "MACHINAEDGE_LLM_TIMEOUT_SECONDS", DEFAULT_LLM_TIMEOUT_SECONDS
            )
            or DEFAULT_LLM_TIMEOUT_SECONDS,
            ai_rate_per_minute=_non_negative(
                env, "MACHINAEDGE_AI_RATE_PER_MINUTE", DEFAULT_AI_RATE
            ),
        )
