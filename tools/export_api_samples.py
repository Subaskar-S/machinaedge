"""Export real backend responses as fixtures for the dashboard's Zod tests.

The dashboard parses every payload with Zod, the backend produces them with Pydantic. This script
runs the real FastAPI application against a gateway-shaped database and writes what it answers to
``dashboard/tests/fixtures/api``. The dashboard tests then parse every file, so a change to a
backend response that the dashboard cannot read fails a test instead of the demo.

    uv run python tools/export_api_samples.py            # rewrite the fixtures
    uv run python tools/export_api_samples.py --check    # fail if they are out of date

``backend/tests/test_api_samples_fresh.py`` runs the check in the normal test suite.
"""

import argparse
import asyncio
import json
import sys
import tempfile
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

import httpx

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "backend"), str(ROOT / "backend" / "tests")]

from backend_support import (  # noqa: E402
    GatewayDb,
    anomaly_doc,
    status_doc,
    telemetry_doc,
)
from fastapi.testclient import TestClient  # noqa: E402

from machinaedge_backend.app import Runtime, create_app  # noqa: E402
from machinaedge_backend.config import Settings  # noqa: E402

OUTPUT = ROOT / "dashboard" / "tests" / "fixtures" / "api"
MACHINES = ("machine-01", "legacy-press-02")
REQUEST_ID = "sample-request"
FROZEN = "2026-12-04T10:00:10.000Z"


def _uuid(prefix: int, number: int) -> str:
    return f"{prefix:08x}-0000-4000-8000-{number:012x}"


def _simulator(request: httpx.Request) -> httpx.Response:
    machine = {
        "machine_id": "machine-01",
        "name": "Simulated Compressor 01",
        "unit_id": 1,
        "mode": "bearing_wear" if request.method == "POST" else "normal",
        "available_faults": ["bearing_wear", "overheating", "pressure_loss"],
        "values": {"temperature": 65.0},
    }
    if request.url.path == "/machines":
        other = {
            **machine,
            "machine_id": "legacy-press-02",
            "name": "Legacy Press 02",
            "mode": "normal",
            "available_faults": ["bearing_wear", "overheating"],
        }
        return httpx.Response(200, json={"machines": [machine, other]})
    return httpx.Response(200, json=machine)


def _normalise(name: str, document: Any) -> Any:
    """Replace the few values that depend on the clock so the files are stable."""
    if name.startswith("status") and isinstance(document, dict):
        document["timestamp"] = FROZEN
        gateway = document.get("gateway", {})
        if "age_seconds" in gateway:
            gateway["age_seconds"] = 1.0
        if "last_message_at" in document.get("mqtt", {}):
            document["mqtt"]["last_message_at"] = FROZEN
    return document


def build() -> dict[str, Any]:
    samples: dict[str, Any] = {}
    with tempfile.TemporaryDirectory() as directory:
        database = GatewayDb(Path(directory) / "gateway.db")
        number = 0
        for machine in MACHINES:
            for sequence in range(6 if machine == MACHINES[0] else 3):
                number += 1
                database.add_telemetry(
                    telemetry_doc(
                        machine,
                        sequence,
                        offset_ms=sequence * 1000,
                        temperature=60.0 + sequence,
                        message_id=_uuid(1, number),
                        with_extras=machine == MACHINES[0],
                    )
                )
        database.add_anomaly(anomaly_doc(offset_ms=2000, severity="warning", event_id=_uuid(2, 1)))
        database.add_anomaly(
            anomaly_doc(offset_ms=4000, severity="critical", event_id=_uuid(2, 2), diagnosis=True)
        )
        settings = Settings.from_env(
            {
                "MACHINAEDGE_DB_PATH": str(database.path),
                "MACHINAEDGE_SIMULATOR_CONTROL_URL": "http://simulator.test:5021",
            }
        )
        app = create_app(settings, httpx.MockTransport(_simulator))
        headers = {"X-Request-ID": REQUEST_ID}
        with TestClient(app) as client:
            runtime: Runtime = app.state.runtime

            def get(path: str) -> Any:
                return client.get(path, headers=headers).json()

            async def deliver(topic: str, document: dict[str, Any]) -> None:
                runtime.ingestor.handle(topic, json.dumps(document).encode(), datetime.now(UTC))

            if client.portal is None:
                raise RuntimeError("the test client has no portal into the application")
            samples["status-unknown"] = get("/api/status")
            client.portal.call(deliver, "machinaedge/gateway-01/status", status_doc())
            samples["status-online"] = get("/api/status")
            samples["machines"] = get("/api/machines")
            samples["latest"] = get("/api/telemetry/latest")
            samples["anomalies"] = get("/api/anomalies")
            samples["history-page"] = get(
                "/api/telemetry/history?machine_id=machine-01"
                "&from=2026-12-04T10:00:00Z&to=2026-12-04T11:00:00Z&limit=4"
            )
            samples["history-last-page"] = get(
                "/api/telemetry/history?machine_id=machine-01"
                "&from=2026-12-04T10:00:00Z&to=2026-12-04T11:00:00Z&limit=1000"
            )
            samples["simulator-machines"] = get("/api/simulator/machines")
            samples["simulator-fault"] = client.post(
                "/api/simulator/fault",
                json={"machine_id": "machine-01", "fault": "bearing_wear", "ramp_seconds": 8},
                headers=headers,
            ).json()
            samples["error-invalid-request"] = get("/api/telemetry/history?machine_id=x")
            samples["error-invalid-timestamp"] = get(
                "/api/telemetry/history?machine_id=machine-01&from=nope&to=2026-12-04T11:00:00Z"
            )
            samples["error-unknown-machine"] = get("/api/telemetry/latest?machine_id=machine-99")

            frames: list[dict[str, Any]] = []
            with client.websocket_connect("/ws/telemetry") as socket:
                frames += [socket.receive_json() for _ in range(3)]  # two machines + status
                client.portal.call(
                    deliver,
                    "machinaedge/machine-01/anomaly",
                    anomaly_doc(offset_ms=9000, event_id=_uuid(3, 1), diagnosis=True),
                )
                frames.append(socket.receive_json())
            samples["ws-frames"] = frames
        database.close()
    return {name: _normalise(name, document) for name, document in samples.items()}


def render(document: Any) -> str:
    return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="fail if the fixtures are stale")
    arguments = parser.parse_args()
    samples = build()
    stale: list[str] = []
    OUTPUT.mkdir(parents=True, exist_ok=True)
    for name, document in samples.items():
        path = OUTPUT / f"{name}.json"
        text = render(document)
        if arguments.check:
            if not path.exists() or path.read_text(encoding="utf-8") != text:
                stale.append(path.name)
        else:
            path.write_text(text, encoding="utf-8")
    if stale:
        print(f"stale fixtures: {', '.join(stale)}; run: uv run python tools/export_api_samples.py")
        return 1
    print(f"{'checked' if arguments.check else 'wrote'} {len(samples)} fixtures in {OUTPUT}")
    return 0


if __name__ == "__main__":
    asyncio.set_event_loop(asyncio.new_event_loop())
    raise SystemExit(main())
