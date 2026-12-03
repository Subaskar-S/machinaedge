"""Helpers that run the real simulator process and the real C++ probe binary."""

import http.client
import json
import os
import socket
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import pytest

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PROBE = ROOT / "build" / "dev" / "edge" / "machinaedge_probe"
STARTUP_TIMEOUT_SECONDS = 20.0


def probe_binary() -> Path:
    path = Path(os.environ.get("MACHINAEDGE_PROBE_BIN", str(DEFAULT_PROBE)))
    if not path.is_file():
        pytest.fail(f"probe binary not found at {path}; run 'make cpp-build' first", pytrace=False)
    return path


def free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


@dataclass
class SimulatorProcess:
    process: subprocess.Popen[bytes]
    modbus_port: int
    control_port: int

    def control(self, method: str, path: str, body: dict[str, Any] | None = None) -> dict[str, Any]:
        connection = http.client.HTTPConnection("127.0.0.1", self.control_port, timeout=5)
        try:
            payload = None if body is None else json.dumps(body)
            connection.request(
                method, path, body=payload, headers={"Content-Type": "application/json"}
            )
            response = connection.getresponse()
            data: dict[str, Any] = json.loads(response.read())
            assert response.status == 200, data
            return data
        finally:
            connection.close()

    def stop(self) -> None:
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)


def _wait_until_healthy(simulator: SimulatorProcess) -> None:
    deadline = time.monotonic() + STARTUP_TIMEOUT_SECONDS
    while time.monotonic() < deadline:
        if simulator.process.poll() is not None:
            pytest.fail("simulator exited during start-up", pytrace=False)
        try:
            simulator.control("GET", "/health")
            return
        except (OSError, AssertionError, ValueError):
            time.sleep(0.1)
    pytest.fail("simulator did not become healthy in time", pytrace=False)


@dataclass
class ProbeRun:
    exit_code: int
    records: list[dict[str, Any]]
    stderr: str


def run_probe(config_dir: Path, count: int = 1, interval_ms: int = 100) -> ProbeRun:
    completed = subprocess.run(  # noqa: S603 - fixed argument list, no shell
        [
            str(probe_binary()),
            "--config-dir",
            str(config_dir),
            "--count",
            str(count),
            "--interval-ms",
            str(interval_ms),
        ],
        capture_output=True,
        text=True,
        timeout=60,
        check=False,
    )
    records = [json.loads(line) for line in completed.stdout.splitlines() if line.strip()]
    return ProbeRun(completed.returncode, records, completed.stderr)


def start_simulator() -> SimulatorProcess:
    modbus_port, control_port = free_port(), free_port()
    env = {
        **os.environ,
        "PYTHONPATH": str(ROOT / "simulator"),
        "MACHINAEDGE_SIM_BIND_HOST": "127.0.0.1",
        "MACHINAEDGE_SIM_PORT": str(modbus_port),
        "MACHINAEDGE_SIM_CONTROL_PORT": str(control_port),
        "MACHINAEDGE_SIM_SEED": "42",
    }
    process = subprocess.Popen(
        [sys.executable, "-m", "machinaedge_sim"],
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    running = SimulatorProcess(process, modbus_port, control_port)
    try:
        _wait_until_healthy(running)
    except BaseException:
        running.stop()
        raise
    return running


def write_machine_configs(directory: Path, simulator: SimulatorProcess) -> Path:
    """Copy the shipped machine configs, pointed at the simulator started for this test."""
    directory.mkdir(exist_ok=True)
    for source in sorted((ROOT / "config" / "machines").glob("*.json")):
        document = json.loads(source.read_text(encoding="utf-8"))
        document["connection"]["host"] = "127.0.0.1"
        document["connection"]["port"] = simulator.modbus_port
        document["connection"]["timeout_ms"] = 500
        (directory / source.name).write_text(json.dumps(document), encoding="utf-8")
    return directory
