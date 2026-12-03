"""Fault injection proxy (task 10.6, requirement 9.6) with a fake simulator transport."""

import json
from collections.abc import Callable
from typing import Any

import httpx
import pytest
from backend_support import schema_errors
from fastapi.testclient import TestClient

ClientFactory = Callable[..., TestClient]


def _machine(mode: str = "normal") -> dict[str, Any]:
    return {
        "machine_id": "machine-01",
        "name": "Simulated Compressor 01",
        "unit_id": 1,
        "mode": mode,
        "available_faults": ["bearing_wear", "overheating", "pressure_loss"],
        "values": {"temperature": 65.0},
    }


class FakeSimulator:
    """Records the requests it receives and answers like the real control interface."""

    def __init__(self) -> None:
        self.requests: list[httpx.Request] = []
        self.mode = "normal"

    def handler(self, request: httpx.Request) -> httpx.Response:
        self.requests.append(request)
        path = request.url.path
        if path == "/machines":
            return httpx.Response(200, json={"machines": [_machine(self.mode)]})
        if path == "/machines/machine-01/fault" and request.method == "POST":
            body = json.loads(request.content)
            if body["fault"] == "gremlins":
                return httpx.Response(
                    422,
                    json={
                        "schema_version": "1.0",
                        "error": {"code": "unknown_fault", "message": "unknown fault 'gremlins'"},
                    },
                )
            self.mode = body["fault"]
            return httpx.Response(200, json=_machine(self.mode))
        if path == "/machines/machine-01/fault" and request.method == "DELETE":
            self.mode = "normal"
            return httpx.Response(200, json=_machine())
        return httpx.Response(
            404,
            json={
                "schema_version": "1.0",
                "error": {"code": "unknown_machine", "message": "no such machine"},
            },
        )


@pytest.fixture
def simulator() -> FakeSimulator:
    return FakeSimulator()


def _client(make_client: ClientFactory, simulator: FakeSimulator) -> TestClient:
    return make_client(simulator=httpx.MockTransport(simulator.handler))


def test_a_fault_is_injected_with_its_ramp_and_the_new_mode_is_returned(
    make_client: ClientFactory, simulator: FakeSimulator
) -> None:
    client = _client(make_client, simulator)
    response = client.post(
        "/api/simulator/fault",
        json={"machine_id": "machine-01", "fault": "bearing_wear", "ramp_seconds": 8},
    )
    assert response.status_code == 200, response.text
    assert response.json()["mode"] == "bearing_wear"
    assert json.loads(simulator.requests[-1].content) == {
        "fault": "bearing_wear",
        "ramp_seconds": 8,
    }
    assert simulator.requests[-1].url.path == "/machines/machine-01/fault"


def test_the_ramp_is_left_out_when_the_client_gave_none(
    make_client: ClientFactory, simulator: FakeSimulator
) -> None:
    client = _client(make_client, simulator)
    client.post("/api/simulator/fault", json={"machine_id": "machine-01", "fault": "overheating"})
    assert json.loads(simulator.requests[-1].content) == {"fault": "overheating"}


def test_a_fault_is_cleared(make_client: ClientFactory, simulator: FakeSimulator) -> None:
    client = _client(make_client, simulator)
    client.post("/api/simulator/fault", json={"machine_id": "machine-01", "fault": "overheating"})
    response = client.delete("/api/simulator/fault", params={"machine_id": "machine-01"})
    assert response.status_code == 200
    assert response.json()["mode"] == "normal"
    assert simulator.mode == "normal"


def test_machines_and_their_available_faults_are_listed(
    make_client: ClientFactory, simulator: FakeSimulator
) -> None:
    body = _client(make_client, simulator).get("/api/simulator/machines").json()
    assert body["items"][0]["available_faults"] == ["bearing_wear", "overheating", "pressure_loss"]
    assert "values" not in body["items"][0]  # only what the dashboard needs


def test_the_simulators_refusals_become_error_responses(
    make_client: ClientFactory, simulator: FakeSimulator
) -> None:
    client = _client(make_client, simulator)
    unknown_fault = client.post(
        "/api/simulator/fault", json={"machine_id": "machine-01", "fault": "gremlins"}
    )
    assert unknown_fault.status_code == 422
    assert unknown_fault.json()["error"]["code"] == "unknown_fault"
    assert schema_errors("error-response", unknown_fault.json()) == []
    unknown_machine = client.post(
        "/api/simulator/fault", json={"machine_id": "machine-99", "fault": "overheating"}
    )
    assert unknown_machine.status_code == 404
    assert unknown_machine.json()["error"]["code"] == "unknown_machine"
    missing = client.delete("/api/simulator/fault", params={"machine_id": "machine-99"})
    assert missing.status_code == 404


def test_an_unreachable_simulator_is_a_502_with_a_stable_code(make_client: ClientFactory) -> None:
    def refuse(request: httpx.Request) -> httpx.Response:
        raise httpx.ConnectError("connection refused", request=request)

    client = make_client(simulator=httpx.MockTransport(refuse))
    for response in (
        client.post(
            "/api/simulator/fault", json={"machine_id": "machine-01", "fault": "overheating"}
        ),
        client.delete("/api/simulator/fault", params={"machine_id": "machine-01"}),
        client.get("/api/simulator/machines"),
    ):
        assert response.status_code == 502
        assert response.json()["error"]["code"] == "simulator_unavailable"
        assert schema_errors("error-response", response.json()) == []


def test_a_simulator_crash_does_not_leak_its_text(make_client: ClientFactory) -> None:
    def crash(_request: httpx.Request) -> httpx.Response:
        return httpx.Response(500, text="Traceback (most recent call last): secret path /srv/x")

    client = make_client(simulator=httpx.MockTransport(crash))
    response = client.delete("/api/simulator/fault", params={"machine_id": "machine-01"})
    assert response.status_code == 502
    assert "Traceback" not in response.text


@pytest.mark.parametrize(
    "body",
    [
        {"machine_id": "../../etc/passwd", "fault": "overheating"},
        {"machine_id": "machine-01/../x", "fault": "overheating"},
        {"machine_id": "machine-01", "fault": "Over Heating"},
        {"machine_id": "machine-01", "fault": "a" * 80},
        {"machine_id": "machine-01", "fault": "overheating", "ramp_seconds": -1},
        {"machine_id": "machine-01", "fault": "overheating", "ramp_seconds": 100000},
        {"machine_id": "machine-01", "fault": "overheating", "ramp_seconds": "soon"},
        {"machine_id": "machine-01", "fault": "overheating", "extra": 1},
        {"fault": "overheating"},
        {},
    ],
)
def test_bad_input_is_refused_before_anything_is_sent_to_the_simulator(
    make_client: ClientFactory, simulator: FakeSimulator, body: dict[str, Any]
) -> None:
    response = _client(make_client, simulator).post("/api/simulator/fault", json=body)
    assert response.status_code == 422
    assert response.json()["error"]["code"] == "invalid_request"
    assert simulator.requests == []


def test_a_hostile_machine_id_in_the_delete_query_never_reaches_the_simulator(
    make_client: ClientFactory, simulator: FakeSimulator
) -> None:
    response = _client(make_client, simulator).delete(
        "/api/simulator/fault", params={"machine_id": "../machines"}
    )
    assert response.status_code == 422
    assert simulator.requests == []
