"""Run the whole MachinaEdge stack on this machine, without Docker.

    make dev-stack            # simulator, Mosquitto, gateway, backend; Ctrl-C stops everything
    pnpm --filter @machinaedge/dashboard dev      # in a second terminal: http://localhost:3000

Needs the gateway binary (``make cpp-build``) and Mosquitto (``brew install mosquitto``).
Data and logs go to ``data/dev`` (ignored by git).
"""

import argparse
import os
import shutil
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "data" / "dev"
GATEWAY = ROOT / "build" / "dev" / "edge" / "machinaedge_gateway"
SBIN_CANDIDATES = (
    "/opt/homebrew/sbin/mosquitto",
    "/usr/local/sbin/mosquitto",
    "/usr/sbin/mosquitto",
)
STARTUP_SECONDS = 20


def _port_free(port: int) -> bool:
    with socket.socket() as probe:
        return probe.connect_ex(("127.0.0.1", port)) != 0


def _wait_for_port(port: int, name: str) -> None:
    deadline = time.monotonic() + STARTUP_SECONDS
    while time.monotonic() < deadline:
        if not _port_free(port):
            return
        time.sleep(0.2)
    raise SystemExit(f"{name} did not open port {port} in {STARTUP_SECONDS} s; see {WORK / 'logs'}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--mqtt-port", type=int, default=1883)
    parser.add_argument("--backend-port", type=int, default=8000)
    parser.add_argument("--fresh", action="store_true", help="delete the stored data first")
    arguments = parser.parse_args()

    broker = shutil.which("mosquitto") or next(
        (p for p in SBIN_CANDIDATES if Path(p).exists()), None
    )
    if broker is None:
        raise SystemExit("Mosquitto is not installed (brew install mosquitto)")
    if not GATEWAY.is_file():
        raise SystemExit(f"{GATEWAY} not found: run 'make cpp-build' first")
    for port, name in (
        (5020, "simulator"),
        (5021, "simulator control"),
        (arguments.mqtt_port, "MQTT"),
        (arguments.backend_port, "backend"),
    ):
        if not _port_free(port):
            raise SystemExit(f"port {port} ({name}) is already in use")

    if arguments.fresh:
        shutil.rmtree(WORK, ignore_errors=True)
    (WORK / "logs").mkdir(parents=True, exist_ok=True)
    conf = WORK / "mosquitto.conf"
    conf.write_text(
        f"listener {arguments.mqtt_port} 127.0.0.1\nallow_anonymous true\npersistence false\n"
    )

    base = {**os.environ, "PYTHONDONTWRITEBYTECODE": "1"}
    services: list[tuple[str, list[str], dict[str, str]]] = [
        (
            "simulator",
            [sys.executable, "-m", "machinaedge_sim"],
            {"PYTHONPATH": str(ROOT / "simulator"), "MACHINAEDGE_SIM_BIND_HOST": "127.0.0.1"},
        ),
        ("mosquitto", [broker, "-c", str(conf)], {}),
        (
            "gateway",
            [str(GATEWAY)],
            {
                "MACHINAEDGE_MACHINE_CONFIG_DIR": str(ROOT / "config" / "machines"),
                "MACHINAEDGE_MODBUS_HOST": "127.0.0.1",
                "MACHINAEDGE_DB_PATH": str(WORK / "gateway.db"),
                "MACHINAEDGE_MQTT_HOST": "127.0.0.1",
                "MACHINAEDGE_MQTT_PORT": str(arguments.mqtt_port),
            },
        ),
        (
            "backend",
            [sys.executable, "-m", "machinaedge_backend"],
            {
                "PYTHONPATH": str(ROOT / "backend"),
                "MACHINAEDGE_DB_PATH": str(WORK / "gateway.db"),
                "MACHINAEDGE_MQTT_HOST": "127.0.0.1",
                "MACHINAEDGE_MQTT_PORT": str(arguments.mqtt_port),
                "MACHINAEDGE_SIMULATOR_CONTROL_URL": "http://127.0.0.1:5021",
                "MACHINAEDGE_BACKEND_PORT": str(arguments.backend_port),
            },
        ),
    ]
    processes: list[tuple[str, subprocess.Popen[bytes]]] = []

    def stop_all(*_args: object) -> None:
        for _name, process in reversed(processes):
            if process.poll() is None:
                process.terminate()
        for name, process in processes:
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                print(f"killed {name}")
        print("stopped")

    signal.signal(signal.SIGINT, lambda *_: (stop_all(), sys.exit(0)))
    signal.signal(signal.SIGTERM, lambda *_: (stop_all(), sys.exit(0)))
    try:
        for name, command, extra in services:
            log = (WORK / "logs" / f"{name}.log").open("wb")
            processes.append(
                (
                    name,
                    subprocess.Popen(  # noqa: S603 - fixed argument lists
                        command, env={**base, **extra}, stdout=log, stderr=log, cwd=ROOT
                    ),
                )
            )
            if name == "simulator":
                _wait_for_port(5020, name)
            elif name == "mosquitto":
                _wait_for_port(arguments.mqtt_port, name)
            elif name == "backend":
                _wait_for_port(arguments.backend_port, name)
        print(
            f"MachinaEdge is running. API http://localhost:{arguments.backend_port}/docs"
            f"  | logs {WORK / 'logs'}\n"
            "Start the dashboard: pnpm --filter @machinaedge/dashboard dev"
            "\nCtrl-C stops everything.",
            flush=True,
        )
        while all(process.poll() is None for _, process in processes):
            time.sleep(1)
        dead = next(name for name, process in processes if process.poll() is not None)
        print(f"{dead} exited; stopping the rest (see {WORK / 'logs' / (dead + '.log')})")
        return 1
    finally:
        stop_all()


if __name__ == "__main__":
    raise SystemExit(main())
