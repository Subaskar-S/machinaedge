import random

import pytest
from aiohttp.test_utils import TestClient, TestServer

from machinaedge_sim.clock import ManualClock
from machinaedge_sim.control import build_app
from machinaedge_sim.profiles import SimulatedMachine, compressor_profile, legacy_press_profile


@pytest.fixture
def machines() -> tuple[dict[str, SimulatedMachine], ManualClock]:
    clock = ManualClock()
    return (
        {
            "machine-01": SimulatedMachine(compressor_profile(), random.Random(1), clock),
            "legacy-press-02": SimulatedMachine(legacy_press_profile(), random.Random(2), clock),
        },
        clock,
    )


async def _client(machines: dict[str, SimulatedMachine]) -> TestClient:  # type: ignore[type-arg]
    client = TestClient(TestServer(build_app(machines)))
    await client.start_server()
    return client


async def test_lists_machines_with_mode_and_available_faults(machines) -> None:  # type: ignore[no-untyped-def]
    client = await _client(machines[0])
    try:
        body = await (await client.get("/machines")).json()
        by_id = {m["machine_id"]: m for m in body["machines"]}
        assert by_id["machine-01"]["mode"] == "normal"
        assert "bearing_wear" in by_id["machine-01"]["available_faults"]
        assert by_id["legacy-press-02"]["unit_id"] == 3
    finally:
        await client.close()


async def test_inject_then_clear_fault(machines) -> None:  # type: ignore[no-untyped-def]
    client = await _client(machines[0])
    try:
        response = await client.post(
            "/machines/machine-01/fault", json={"fault": "bearing_wear", "ramp_seconds": 5}
        )
        assert response.status == 200
        assert (await response.json())["mode"] == "bearing_wear"
        machines[1].advance(60.0)
        body = await (await client.get("/machines")).json()
        compressor = next(m for m in body["machines"] if m["machine_id"] == "machine-01")
        assert compressor["values"]["vibration"] > 10.0
        cleared = await client.delete("/machines/machine-01/fault")
        assert (await cleared.json())["mode"] == "normal"
    finally:
        await client.close()


@pytest.mark.parametrize(
    ("path", "body", "status", "code"),
    [
        ("/machines/nope/fault", {"fault": "bearing_wear"}, 404, "unknown_machine"),
        ("/machines/machine-01/fault", {"fault": "meteor"}, 422, "unknown_fault"),
        ("/machines/machine-01/fault", {}, 422, "invalid_request"),
        (
            "/machines/machine-01/fault",
            {"fault": "overheating", "ramp_seconds": "x"},
            422,
            "invalid_request",
        ),
        (
            "/machines/machine-01/fault",
            {"fault": "overheating", "ramp_seconds": 0},
            422,
            "invalid_request",
        ),
        (
            "/machines/machine-01/fault",
            {"fault": "overheating", "ramp_seconds": True},
            422,
            "invalid_request",
        ),
    ],
)
async def test_invalid_requests_use_the_error_contract(machines, path, body, status, code) -> None:  # type: ignore[no-untyped-def]
    client = await _client(machines[0])
    try:
        response = await client.post(path, json=body)
        assert response.status == status
        payload = await response.json()
        assert payload["schema_version"] == "1.0"
        assert payload["error"]["code"] == code
    finally:
        await client.close()


async def test_non_json_body_is_a_400(machines) -> None:  # type: ignore[no-untyped-def]
    client = await _client(machines[0])
    try:
        response = await client.post("/machines/machine-01/fault", data="not json")
        assert response.status == 400
        assert (await response.json())["error"]["code"] == "invalid_json"
    finally:
        await client.close()
