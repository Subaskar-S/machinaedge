"""Simulator configuration from environment variables (see .env.example)."""

import os
from collections.abc import Mapping
from dataclasses import dataclass

DEFAULT_BIND_HOST = "0.0.0.0"  # noqa: S104 - inside a container; the port is never published
DEFAULT_MODBUS_PORT = 5020
DEFAULT_CONTROL_PORT = 5021


class ConfigError(ValueError):
    """An environment variable holds an invalid value."""


@dataclass(frozen=True)
class SimulatorConfig:
    bind_host: str
    modbus_port: int
    control_port: int
    seed: int | None
    log_level: str


def _port(env: Mapping[str, str], name: str, default: int) -> int:
    raw = env.get(name)
    if raw is None or raw == "":
        return default
    try:
        value = int(raw)
    except ValueError as exc:
        raise ConfigError(f"{name} must be an integer, got {raw!r}") from exc
    if not 1 <= value <= 65535:
        raise ConfigError(f"{name} must be between 1 and 65535, got {value}")
    return value


def load_config(env: Mapping[str, str] | None = None) -> SimulatorConfig:
    source = os.environ if env is None else env
    modbus_port = _port(source, "MACHINAEDGE_SIM_PORT", DEFAULT_MODBUS_PORT)
    control_port = _port(source, "MACHINAEDGE_SIM_CONTROL_PORT", DEFAULT_CONTROL_PORT)
    if modbus_port == control_port:
        raise ConfigError("MACHINAEDGE_SIM_PORT and MACHINAEDGE_SIM_CONTROL_PORT must differ")
    raw_seed = source.get("MACHINAEDGE_SIM_SEED", "")
    try:
        seed = int(raw_seed) if raw_seed else None
    except ValueError as exc:
        raise ConfigError(f"MACHINAEDGE_SIM_SEED must be an integer, got {raw_seed!r}") from exc
    level = source.get("MACHINAEDGE_LOG_LEVEL", "info").upper()
    if level not in {"DEBUG", "INFO", "WARNING", "ERROR"}:
        raise ConfigError(f"MACHINAEDGE_LOG_LEVEL invalid: {level!r}")
    return SimulatorConfig(
        bind_host=source.get("MACHINAEDGE_SIM_BIND_HOST", DEFAULT_BIND_HOST),
        modbus_port=modbus_port,
        control_port=control_port,
        seed=seed,
        log_level=level,
    )
