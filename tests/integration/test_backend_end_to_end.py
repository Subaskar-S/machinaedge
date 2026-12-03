"""The whole chain with nothing mocked: simulator -> gateway -> SQLite + MQTT -> backend -> client.

Four real processes plus a real Mosquitto broker. A real WebSocket client and an HTTP client talk
to the backend exactly as the dashboard will, and every payload is validated against the JSON
Schema contracts.
"""

import json
from collections.abc import Iterator
from datetime import UTC, datetime, timedelta
from pathlib import Path
from typing import Any

import httpx
import pytest
from gateway_support import (
    BackendProcess,
    Broker,
    GatewayProcess,
    schema_errors,
    start_backend,
    start_gateway,
    wait_until,
)
from support import SimulatorProcess
from websockets.sync.client import ClientConnection, connect

pytestmark = pytest.mark.integration

MACHINES = {"machine-01", "legacy-press-02"}
SETTLE_SECONDS = 30
FAULT_SECONDS = 60


class Stack:
    def __init__(
        self,
        broker: Broker,
        gateway: GatewayProcess,
        backend: BackendProcess,
        sim: SimulatorProcess,
    ) -> None:
        self.broker, self.gateway, self.backend, self.simulator = broker, gateway, backend, sim

    def get(self, path: str, **params: Any) -> Any:
        response = httpx.get(f"{self.backend.base_url}{path}", params=params, timeout=5)
        assert response.status_code == 200, response.text
        return response.json()


@pytest.fixture
def stack(simulator: SimulatorProcess, config_dir: Path, tmp_path: Path) -> Iterator[Stack]:
    broker_dir = tmp_path / "broker"
    broker_dir.mkdir()
    broker = Broker(broker_dir)
    broker.start()
    gateway = start_gateway(config_dir, tmp_path, "gateway-it", mqtt_port=broker.port)
    backend = start_backend(gateway, tmp_path, broker.port, simulator.control_port)
    try:
        yield Stack(broker, gateway, backend, simulator)
    finally:
        backend.stop()
        gateway.stop()
        broker.stop()


def _online(stack: Stack) -> bool:
    status = stack.get("/api/status")
    return bool(status["mqtt"]["state"] == "connected" and status["gateway"]["state"] == "online")


def _frames(socket: ClientConnection, count: int, timeout: float = 10) -> list[dict[str, Any]]:
    return [json.loads(socket.recv(timeout=timeout)) for _ in range(count)]


def test_the_backend_serves_history_and_a_live_feed_of_what_the_gateway_collects(
    stack: Stack,
) -> None:
    wait_until(lambda: _online(stack), SETTLE_SECONDS, "the backend to see the broker and gateway")
    assert schema_errors("connectivity-status", stack.get("/api/status")["gateway"]["status"]) == []

    machines = stack.get("/api/machines")["items"]
    assert {m["machine_id"] for m in machines} == MACHINES
    assert {m["link_state"] for m in machines} == {"connected"}

    with connect(stack.backend.websocket_url, open_timeout=5) as socket:
        # Requirement 8.3: the latest sample of each machine arrives before anything else.
        snapshot = _frames(socket, 3)
        assert [f["type"] for f in snapshot] == ["telemetry", "telemetry", "status"]
        assert {f["data"]["machine_id"] for f in snapshot[:2]} == MACHINES
        for frame in snapshot[:2]:
            assert schema_errors("telemetry", frame["data"]) == []
        seen = {f["data"]["machine_id"]: f["data"]["sequence"] for f in snapshot[:2]}

        # ... then live frames, newer than the snapshot.
        def newer_frame() -> bool:
            frame = json.loads(socket.recv(timeout=10))
            return bool(
                frame["type"] == "telemetry"
                and frame["data"]["sequence"] > seen[frame["data"]["machine_id"]]
            )

        wait_until(newer_frame, 15, "a live telemetry frame newer than the snapshot")

        # Fault injection through the backend proxy ends in a diagnosed anomaly, on both paths.
        reply = httpx.post(
            f"{stack.backend.base_url}/api/simulator/fault",
            json={"machine_id": "machine-01", "fault": "bearing_wear", "ramp_seconds": 3},
            timeout=5,
        )
        assert reply.status_code == 200, reply.text
        assert reply.json()["mode"] == "bearing_wear"

        pushed: list[dict[str, Any]] = []

        def diagnosed_anomaly_pushed() -> bool:
            frame = json.loads(socket.recv(timeout=10))
            if frame["type"] == "anomaly" and "diagnosis" in frame["data"]:
                pushed.append(frame["data"])
            return bool(pushed)

        wait_until(diagnosed_anomaly_pushed, FAULT_SECONDS, "a diagnosed anomaly on the WebSocket")

    assert schema_errors("anomaly-event", pushed[0]) == []
    assert pushed[0]["diagnosis"]["rule_id"] == "bearing_wear"
    stored = stack.get("/api/anomalies", machine_id="machine-01", order="asc")["items"]
    assert pushed[0]["event_id"] in {a["event_id"] for a in stored}

    cleared = httpx.delete(
        f"{stack.backend.base_url}/api/simulator/fault",
        params={"machine_id": "machine-01"},
        timeout=5,
    )
    assert cleared.json()["mode"] == "normal"

    # History: page through everything the gateway stored, a few rows at a time.
    wait_until(
        lambda: (
            stack.gateway.scalar(
                "SELECT COUNT(*) FROM telemetry WHERE machine_id = ?", ("machine-01",)
            )
            >= 12
        ),
        30,
        "enough stored samples to page through",
    )
    start = (datetime.now(UTC) - timedelta(minutes=10)).strftime("%Y-%m-%dT%H:%M:%SZ")
    end = (datetime.now(UTC) + timedelta(minutes=1)).strftime("%Y-%m-%dT%H:%M:%SZ")
    items: list[dict[str, Any]] = []
    cursor: str | None = None
    while True:
        page = stack.get(
            "/api/telemetry/history",
            machine_id="machine-01",
            **{"from": start, "to": end},
            limit=7,
            **({"cursor": cursor} if cursor else {}),
        )
        assert schema_errors("telemetry-history", page) == []
        items += page["items"]
        cursor = page["next_cursor"]
        if cursor is None:
            break
    sequences = [item["sequence"] for item in items]
    assert len(items) >= 10
    assert sequences == sorted(set(sequences))  # ascending, no duplicates
    assert sequences == list(range(sequences[0], sequences[0] + len(sequences)))  # no gaps
    assert [i["timestamp"] for i in items] == sorted(i["timestamp"] for i in items)
    stored_total = stack.gateway.scalar(
        "SELECT COUNT(*) FROM telemetry WHERE machine_id = ?", ("machine-01",)
    )
    assert len(items) <= stored_total  # a subset taken while the gateway keeps writing


def test_the_backend_reconnects_to_a_restarted_broker_and_the_feed_resumes(stack: Stack) -> None:
    wait_until(lambda: _online(stack), SETTLE_SECONDS, "the backend to see the broker and gateway")
    with connect(stack.backend.websocket_url, open_timeout=5) as socket:
        _frames(socket, 3)  # the snapshot
        stack.broker.stop()
        wait_until(
            lambda: stack.get("/api/status")["mqtt"]["state"] != "connected",
            15,
            "the backend to notice the broker is gone",
        )
        # History still works from SQLite while the live path is down.
        assert stack.get("/api/machines")["items"]
        stack.broker.start()
        wait_until(
            lambda: stack.get("/api/status")["mqtt"]["state"] == "connected",
            60,
            "the backend to reconnect",
        )
        resumed: list[dict[str, Any]] = []

        def live_frame_after_reconnect() -> bool:
            frame = json.loads(socket.recv(timeout=15))
            if frame["type"] == "telemetry":
                resumed.append(frame)
            return bool(resumed)

        wait_until(live_frame_after_reconnect, 60, "telemetry to flow again after the reconnect")
    assert schema_errors("telemetry", resumed[0]["data"]) == []
