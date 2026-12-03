"""Helpers that run the real gateway binary, a real Mosquitto broker and a real MQTT subscriber."""

import json
import os
import shutil
import signal
import sqlite3
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import pytest
from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012
from support import ROOT, free_port

SCHEMA_DIR = ROOT / "contracts" / "schemas"
DEFAULT_GATEWAY = ROOT / "build" / "dev" / "edge" / "machinaedge_gateway"
BROKER_START_TIMEOUT_SECONDS = 10.0
WAIT_POLL_SECONDS = 0.1


def gateway_binary() -> Path:
    path = Path(os.environ.get("MACHINAEDGE_GATEWAY_BIN", str(DEFAULT_GATEWAY)))
    if not path.is_file():
        pytest.fail(
            f"gateway binary not found at {path}; run 'make cpp-build' first", pytrace=False
        )
    return path


SBIN_CANDIDATES = (
    "/opt/homebrew/sbin/mosquitto",
    "/usr/local/sbin/mosquitto",
    "/usr/sbin/mosquitto",
)


def broker_binary() -> str:
    found = shutil.which("mosquitto") or next(
        (path for path in SBIN_CANDIDATES if Path(path).exists()), None
    )
    if found is None or shutil.which("mosquitto_sub") is None:
        pytest.skip("mosquitto and mosquitto_sub are not installed")
    return found


def _registry() -> Registry:
    registry: Registry = Registry()
    for path in sorted(SCHEMA_DIR.glob("*.schema.json")):
        contents = json.loads(path.read_text(encoding="utf-8"))
        registry = registry.with_resource(
            contents["$id"], Resource.from_contents(contents, default_specification=DRAFT202012)
        )
    return registry


def schema_errors(schema_name: str, document: Any) -> list[str]:
    schema = json.loads((SCHEMA_DIR / f"{schema_name}.v1.schema.json").read_text(encoding="utf-8"))
    validator = Draft202012Validator(schema, registry=_registry(), format_checker=FormatChecker())
    return [error.message for error in validator.iter_errors(document)]


def wait_until(condition: Any, timeout: float, what: str) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return
        time.sleep(WAIT_POLL_SECONDS)
    pytest.fail(f"timed out after {timeout:.0f} s waiting for {what}", pytrace=False)


@dataclass
class Broker:
    """A real Mosquitto process on a free localhost port, with persistence so a restart keeps
    the sessions of subscribers (the way a real outage and restart behaves)."""

    directory: Path
    port: int = field(default_factory=free_port)
    process: subprocess.Popen[bytes] | None = None

    def start(self) -> None:
        config = self.directory / "mosquitto.conf"
        config.write_text(
            f"listener {self.port} 127.0.0.1\nallow_anonymous true\npersistence true\n"
            f"persistence_location {self.directory}/\nautosave_interval 1\n",
            encoding="utf-8",
        )
        self.process = subprocess.Popen(  # noqa: S603 - fixed argument list, no shell
            [broker_binary(), "-c", str(config)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        deadline = time.monotonic() + BROKER_START_TIMEOUT_SECONDS
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                pytest.fail("the MQTT broker exited during start-up", pytrace=False)
            try:
                with socket_connection(self.port):
                    return
            except OSError:
                time.sleep(WAIT_POLL_SECONDS)
        pytest.fail("the MQTT broker did not start in time", pytrace=False)

    def stop(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)  # a clean stop writes the persistence file
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        self.process = None


def socket_connection(port: int) -> Any:
    import socket

    return socket.create_connection(("127.0.0.1", port), timeout=1)


@dataclass
class Subscriber:
    """`mosquitto_sub` with a persistent session, so messages published while it is disconnected
    are queued by the broker and delivered when it reconnects."""

    port: int
    client_id: str
    output: Path
    process: subprocess.Popen[bytes] | None = None

    def start(self) -> None:
        handle = self.output.open("ab")
        self.process = subprocess.Popen(  # noqa: S603 - fixed argument list, no shell
            [
                shutil.which("mosquitto_sub") or "mosquitto_sub",
                "-h",
                "127.0.0.1",
                "-p",
                str(self.port),
                "-t",
                "machinaedge/#",
                "-q",
                "1",
                "-c",
                "-i",
                self.client_id,
                "-v",
            ],
            stdout=handle,
            stderr=subprocess.DEVNULL,
        )
        handle.close()

    def stop(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        self.process = None

    def messages(self) -> list[tuple[str, dict[str, Any]]]:
        found: list[tuple[str, dict[str, Any]]] = []
        for line in self.output.read_text(encoding="utf-8", errors="replace").splitlines():
            topic, _, payload = line.partition(" ")
            if payload.startswith("{") and payload.endswith("}"):
                found.append((topic, json.loads(payload)))
        return found


@dataclass
class GatewayProcess:
    process: subprocess.Popen[bytes]
    database: Path
    log_file: Path

    def log_events(self) -> list[dict[str, Any]]:
        events: list[dict[str, Any]] = []
        for line in self.log_file.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("{"):
                events.append(json.loads(line))
        return events

    def query(self, sql: str, params: tuple[Any, ...] = ()) -> list[tuple[Any, ...]]:
        """Read the database the way the backend will: a separate read-only connection."""
        connection = sqlite3.connect(f"{self.database.resolve().as_uri()}?mode=ro", uri=True)
        try:
            return connection.execute(sql, params).fetchall()
        finally:
            connection.close()

    def scalar(self, sql: str, params: tuple[Any, ...] = ()) -> int:
        rows = self.query(sql, params)
        return int(rows[0][0]) if rows else 0

    def stop(self) -> int:
        """SIGTERM, as Docker does. Returns the exit code."""
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        return int(self.process.returncode)


def start_gateway(
    config_dir: Path, work_dir: Path, gateway_id: str, mqtt_port: int | None = None
) -> GatewayProcess:
    database = work_dir / "data" / "gateway.db"
    log_file = work_dir / "gateway.log"
    env = {
        **os.environ,
        "MACHINAEDGE_GATEWAY_ID": gateway_id,
        "MACHINAEDGE_MACHINE_CONFIG_DIR": str(config_dir),
        "MACHINAEDGE_DB_PATH": str(database),
    }
    env.pop("MACHINAEDGE_MQTT_HOST", None)
    if mqtt_port is not None:
        env["MACHINAEDGE_MQTT_HOST"] = "127.0.0.1"
        env["MACHINAEDGE_MQTT_PORT"] = str(mqtt_port)
    with log_file.open("wb") as log:
        process = subprocess.Popen(  # noqa: S603 - fixed argument list, no shell
            [str(gateway_binary())], env=env, stdout=subprocess.DEVNULL, stderr=log
        )
    running = GatewayProcess(process, database, log_file)

    def database_ready() -> bool:
        if process.poll() is not None:
            pytest.fail(f"the gateway exited early:\n{log_file.read_text()}", pytrace=False)
        return database.exists()

    wait_until(database_ready, 15, "the gateway to create its database")
    return running


@dataclass
class BackendProcess:
    """The real FastAPI backend (`python -m machinaedge_backend`) in its own process."""

    process: subprocess.Popen[bytes]
    port: int
    log_file: Path

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.port}"

    @property
    def websocket_url(self) -> str:
        return f"ws://127.0.0.1:{self.port}/ws/telemetry"

    def stop(self) -> int:
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        return int(self.process.returncode)


def start_backend(
    gateway: GatewayProcess, work_dir: Path, mqtt_port: int, simulator_control_port: int
) -> BackendProcess:
    import sys

    import httpx

    port = free_port()
    log_file = work_dir / "backend.log"
    env = {
        **os.environ,
        "PYTHONPATH": str(ROOT / "backend"),
        "MACHINAEDGE_DB_PATH": str(gateway.database),
        "MACHINAEDGE_MQTT_HOST": "127.0.0.1",
        "MACHINAEDGE_MQTT_PORT": str(mqtt_port),
        "MACHINAEDGE_SIMULATOR_CONTROL_URL": f"http://127.0.0.1:{simulator_control_port}",
        "MACHINAEDGE_BACKEND_PORT": str(port),
    }
    with log_file.open("wb") as log:
        process = subprocess.Popen(
            [sys.executable, "-m", "machinaedge_backend"], env=env, stdout=log, stderr=log
        )
    running = BackendProcess(process, port, log_file)

    def healthy() -> bool:
        if process.poll() is not None:
            pytest.fail(f"the backend exited early:\n{log_file.read_text()}", pytrace=False)
        try:
            return httpx.get(f"{running.base_url}/api/health", timeout=1).status_code == 200
        except httpx.HTTPError:
            return False

    wait_until(healthy, 20, "the backend to answer /api/health")
    return running
