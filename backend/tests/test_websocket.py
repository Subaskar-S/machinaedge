"""WebSocket feed (task 10.5, requirements 8.1 to 8.3)."""

import asyncio
from collections.abc import Callable

from backend_fixtures import feed, runtime_of
from backend_support import GatewayDb, anomaly_doc, status_doc, telemetry_doc
from fastapi.testclient import TestClient

ClientFactory = Callable[..., TestClient]
TELEMETRY = "machinaedge/machine-01/telemetry"


def _wait_for_clients(client: TestClient, count: int) -> None:
    runtime = runtime_of(client)

    async def wait() -> None:
        for _ in range(200):
            if runtime.broadcaster.client_count == count:
                return
            await asyncio.sleep(0.01)
        raise AssertionError(f"expected {count} clients, have {runtime.broadcaster.client_count}")

    assert client.portal is not None
    client.portal.call(wait)


def test_a_new_client_gets_the_latest_sample_of_each_machine_before_anything_live(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    for sequence in range(3):
        gateway_db.add_telemetry(telemetry_doc(sequence=sequence, offset_ms=sequence * 1000))
    gateway_db.add_telemetry(telemetry_doc(machine_id="legacy-press-02", sequence=5))
    client = make_client()
    feed(client, "machinaedge/gateway-01/status", status_doc())
    with client.websocket_connect("/ws/telemetry") as socket:
        frames = [socket.receive_json() for _ in range(3)]
    assert [f["type"] for f in frames] == ["telemetry", "telemetry", "status"]
    assert [(f["data"]["machine_id"], f["data"]["sequence"]) for f in frames[:2]] == [
        ("legacy-press-02", 5),
        ("machine-01", 2),
    ]
    assert all(f["schema_version"] == "1.0" for f in frames)


def test_live_telemetry_anomalies_and_status_are_pushed_in_arrival_order(
    make_client: ClientFactory,
) -> None:
    client = make_client()
    with client.websocket_connect("/ws/telemetry") as socket:
        _wait_for_clients(client, 1)
        first = telemetry_doc(sequence=1, offset_ms=1000)
        event = anomaly_doc(offset_ms=1500, diagnosis=True)
        second = telemetry_doc(sequence=2, offset_ms=2000)
        feed(client, TELEMETRY, first)
        feed(client, "machinaedge/machine-01/anomaly", event)
        feed(client, TELEMETRY, second)
        feed(client, "machinaedge/gateway-01/status", status_doc(offset_ms=2500))
        received = [socket.receive_json() for _ in range(4)]
    assert [f["type"] for f in received] == ["telemetry", "anomaly", "telemetry", "status"]
    assert received[0]["data"]["message_id"] == first["message_id"]
    assert received[1]["data"]["event_id"] == event["event_id"]
    assert received[1]["data"]["diagnosis"]["rule_id"] == "overheating"
    assert received[2]["data"]["sequence"] == 2


def test_a_duplicate_delivery_is_not_pushed_twice(make_client: ClientFactory) -> None:
    client = make_client()
    document = telemetry_doc(sequence=1)
    with client.websocket_connect("/ws/telemetry") as socket:
        _wait_for_clients(client, 1)
        feed(client, TELEMETRY, document)
        feed(client, TELEMETRY, document)  # QoS 1 redelivery
        feed(client, TELEMETRY, telemetry_doc(sequence=2, offset_ms=1000))
        frames = [socket.receive_json(), socket.receive_json()]
    assert [f["data"]["sequence"] for f in frames] == [1, 2]


def test_a_disconnect_releases_the_client_and_leaves_the_others_untouched(
    make_client: ClientFactory,
) -> None:
    client = make_client()
    with client.websocket_connect("/ws/telemetry") as staying:
        _wait_for_clients(client, 1)
        with client.websocket_connect("/ws/telemetry") as leaving:
            _wait_for_clients(client, 2)
            leaving.close()
        _wait_for_clients(client, 1)  # requirement 8.2: resources released
        feed(client, TELEMETRY, telemetry_doc(sequence=1))
        assert staying.receive_json()["data"]["sequence"] == 1
    _wait_for_clients(client, 0)


def test_an_invalid_message_is_never_pushed(make_client: ClientFactory) -> None:
    client = make_client()
    broken = telemetry_doc(sequence=1)
    broken["metrics"]["temperature"]["unit"] = "kelvin"
    with client.websocket_connect("/ws/telemetry") as socket:
        _wait_for_clients(client, 1)
        feed(client, TELEMETRY, broken)
        feed(client, TELEMETRY, telemetry_doc(sequence=2, offset_ms=1000))
        assert socket.receive_json()["data"]["sequence"] == 2
