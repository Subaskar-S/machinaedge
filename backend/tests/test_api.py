"""REST endpoints against a gateway-shaped database (tasks 10.3 and 10.7)."""

import sqlite3
from collections.abc import Callable
from datetime import UTC, datetime, timedelta
from pathlib import Path
from typing import Any

import pytest
from backend_fixtures import feed
from backend_support import (
    GatewayDb,
    anomaly_doc,
    schema_errors,
    stamp,
    status_doc,
    telemetry_doc,
)
from fastapi.testclient import TestClient

from machinaedge_backend.database import DatabaseUnavailableError, GatewayDatabase

ClientFactory = Callable[..., TestClient]
FROM = "2026-12-04T10:00:00Z"
TO = "2026-12-04T11:00:00Z"


def _fill(
    database: GatewayDb, count: int, machine: str = "machine-01", step_ms: int = 1000
) -> None:
    for sequence in range(count):
        database.add_telemetry(
            telemetry_doc(
                machine, sequence, offset_ms=sequence * step_ms, temperature=60 + sequence
            )
        )


def _assert_error(response: Any, status: int, code: str) -> dict[str, Any]:
    assert response.status_code == status, response.text
    body: dict[str, Any] = response.json()
    assert schema_errors("error-response", body) == [], body
    assert body["error"]["code"] == code
    assert body["error"]["request_id"]
    return body


# ------------------------------------------------------------------ health, machines, latest


def test_health_answers_without_a_database(make_client: ClientFactory) -> None:
    client = make_client()
    response = client.get("/api/health")
    assert response.status_code == 200
    assert response.json()["status"] == "ok"
    assert response.json()["schema_version"] == "1.0"


def test_machines_are_listed_with_counts_and_last_seen(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 3)
    _fill(gateway_db, 2, machine="legacy-press-02")
    items = make_client().get("/api/machines").json()["items"]
    assert [item["machine_id"] for item in items] == ["legacy-press-02", "machine-01"]
    by_id = {item["machine_id"]: item for item in items}
    assert by_id["machine-01"]["sample_count"] == 3
    assert by_id["machine-01"]["last_seen"] == stamp(2000)
    assert by_id["machine-01"]["link_state"] == "unknown"  # no gateway status received yet
    assert by_id["machine-01"]["gateway_id"] == "gateway-01"


def test_without_a_database_the_lists_are_empty_not_an_error(make_client: ClientFactory) -> None:
    client = make_client()
    assert client.get("/api/machines").json()["items"] == []
    assert client.get("/api/telemetry/latest").json()["items"] == []
    _assert_error(client.get("/api/telemetry/latest?machine_id=machine-01"), 404, "unknown_machine")


def test_latest_returns_the_newest_sample_of_every_machine(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 4)
    _fill(gateway_db, 2, machine="legacy-press-02")
    body = make_client().get("/api/telemetry/latest").json()
    assert [(i["machine_id"], i["sequence"]) for i in body["items"]] == [
        ("legacy-press-02", 1),
        ("machine-01", 3),
    ]
    for item in body["items"]:
        assert schema_errors("telemetry", item) == []


def test_latest_for_one_machine_and_the_live_state_wins_when_newer(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 2)
    client = make_client()
    single = client.get("/api/telemetry/latest?machine_id=machine-01").json()["items"]
    assert [i["sequence"] for i in single] == [1]
    feed(client, "machinaedge/machine-01/telemetry", telemetry_doc(sequence=9, offset_ms=9000))
    assert (
        client.get("/api/telemetry/latest?machine_id=machine-01").json()["items"][0]["sequence"]
        == 9
    )
    _assert_error(client.get("/api/telemetry/latest?machine_id=Bad_Id"), 422, "invalid_request")


def test_a_restart_starts_from_what_the_database_already_holds(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 5)
    with make_client().websocket_connect("/ws/telemetry") as socket:
        first = socket.receive_json()
    assert first["type"] == "telemetry"
    assert first["data"]["sequence"] == 4  # the newest stored sample, before any MQTT message


# ------------------------------------------------------------------ history


def test_history_pages_cover_every_sample_once_in_order(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 25)
    client = make_client()
    seen: list[int] = []
    cursor: str | None = None
    pages = 0
    while True:
        params: dict[str, Any] = {"machine_id": "machine-01", "from": FROM, "to": TO, "limit": 10}
        if cursor:
            params["cursor"] = cursor
        response = client.get("/api/telemetry/history", params=params)
        assert response.status_code == 200, response.text
        body = response.json()
        assert schema_errors("telemetry-history", body) == []  # includes next_cursor: null
        assert body["count"] == len(body["items"])
        seen += [item["sequence"] for item in body["items"]]
        pages += 1
        cursor = body["next_cursor"]
        if cursor is None:
            break
    assert pages == 3
    assert seen == list(range(25))


def test_history_range_is_inclusive_and_filters_by_machine(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 10)
    _fill(gateway_db, 10, machine="legacy-press-02")
    client = make_client()
    body = client.get(
        "/api/telemetry/history",
        params={
            "machine_id": "machine-01",
            "from": "2026-12-04T10:00:03Z",
            "to": "2026-12-04T10:00:06.000Z",
        },
    ).json()
    assert [i["sequence"] for i in body["items"]] == [3, 4, 5, 6]
    assert {i["machine_id"] for i in body["items"]} == {"machine-01"}
    assert body["from"] == "2026-12-04T10:00:03.000Z"
    assert body["next_cursor"] is None


def test_history_of_an_empty_range_is_a_valid_empty_page(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 3)
    body = (
        make_client()
        .get(
            "/api/telemetry/history",
            params={
                "machine_id": "machine-01",
                "from": "2027-01-01T00:00:00Z",
                "to": "2027-01-02T00:00:00Z",
            },
        )
        .json()
    )
    assert body["items"] == []
    assert body["count"] == 0
    assert body["next_cursor"] is None
    assert schema_errors("telemetry-history", body) == []


def test_history_keeps_suspect_quality_and_optional_metrics_unchanged(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    document = telemetry_doc(with_extras=True)
    document["metrics"]["temperature"] = {"value": 400.0, "unit": "celsius", "quality": "suspect"}
    gateway_db.add_telemetry(document)
    body = (
        make_client()
        .get("/api/telemetry/history", params={"machine_id": "machine-01", "from": FROM, "to": TO})
        .json()
    )
    assert body["items"] == [document]  # byte for byte what the gateway stored


def test_a_stored_row_that_violates_the_contract_is_skipped_not_served(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    gateway_db.add_telemetry(telemetry_doc(sequence=0, offset_ms=0))
    gateway_db.add_raw_telemetry("machine-01", 1, stamp(1000), '{"not": "telemetry"}')
    gateway_db.add_telemetry(telemetry_doc(sequence=2, offset_ms=2000))
    body = (
        make_client()
        .get("/api/telemetry/history", params={"machine_id": "machine-01", "from": FROM, "to": TO})
        .json()
    )
    assert [i["sequence"] for i in body["items"]] == [0, 2]


@pytest.mark.parametrize(
    ("params", "status", "code"),
    [
        ({"machine_id": "machine-01", "to": TO}, 422, "invalid_request"),  # from missing
        ({"machine_id": "machine-01", "from": FROM}, 422, "invalid_request"),  # to missing
        ({"from": FROM, "to": TO}, 422, "invalid_request"),  # machine missing
        ({"machine_id": "Machine 01", "from": FROM, "to": TO}, 422, "invalid_request"),
        (
            {"machine_id": "machine-01", "from": "2026-12-04T10:00:00+05:30", "to": TO},
            422,
            "invalid_timestamp",
        ),
        (
            {"machine_id": "machine-01", "from": "2026-12-04 10:00:00", "to": TO},
            422,
            "invalid_timestamp",
        ),
        (
            {"machine_id": "machine-01", "from": "2026-02-30T10:00:00Z", "to": TO},
            422,
            "invalid_timestamp",
        ),
        ({"machine_id": "machine-01", "from": TO, "to": FROM}, 422, "invalid_time_range"),
        (
            {"machine_id": "machine-01", "from": FROM, "to": TO, "cursor": "%%%"},
            422,
            "invalid_cursor",
        ),
        (
            {"machine_id": "machine-01", "from": FROM, "to": TO, "cursor": "e30"},
            422,
            "invalid_cursor",
        ),
        ({"machine_id": "machine-01", "from": FROM, "to": TO, "limit": 0}, 422, "invalid_request"),
        (
            {"machine_id": "machine-01", "from": FROM, "to": TO, "limit": 1001},
            422,
            "invalid_request",
        ),
    ],
)
def test_bad_history_requests_get_an_error_response(
    make_client: ClientFactory, params: dict[str, Any], status: int, code: str
) -> None:
    _assert_error(make_client().get("/api/telemetry/history", params=params), status, code)


def test_history_with_a_missing_database_is_503_while_other_reads_still_work(
    make_client: ClientFactory,
) -> None:
    client = make_client()
    _assert_error(
        client.get(
            "/api/telemetry/history", params={"machine_id": "machine-01", "from": FROM, "to": TO}
        ),
        503,
        "database_unavailable",
    )
    _assert_error(client.get("/api/anomalies"), 503, "database_unavailable")
    assert client.get("/api/health").status_code == 200


def test_query_text_is_never_run_as_sql(gateway_db: GatewayDb, make_client: ClientFactory) -> None:
    _fill(gateway_db, 3)
    client = make_client()
    hostile = "machine-01' OR '1'='1"
    _assert_error(
        client.get(
            "/api/telemetry/history", params={"machine_id": hostile, "from": FROM, "to": TO}
        ),
        422,
        "invalid_request",
    )
    _assert_error(
        client.get("/api/anomalies", params={"severity": "x' OR 1=1 --"}), 422, "invalid_request"
    )
    assert gateway_db.path.exists()
    assert len(client.get("/api/machines").json()["items"]) == 1


def test_the_backend_opens_the_gateway_database_read_only(gateway_db: GatewayDb) -> None:
    _fill(gateway_db, 1)
    database = GatewayDatabase(gateway_db.path)
    with pytest.raises(DatabaseUnavailableError, match="readonly"), database._connect() as db:
        db.execute("DELETE FROM telemetry")
    with sqlite3.connect(gateway_db.path) as check:
        assert check.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0] == 1


# ------------------------------------------------------------------ anomalies


def _fill_anomalies(database: GatewayDb) -> None:
    database.add_anomaly(anomaly_doc(offset_ms=1000, severity="warning"))
    database.add_anomaly(anomaly_doc(offset_ms=2000, severity="critical", diagnosis=True))
    database.add_anomaly(anomaly_doc(machine_id="legacy-press-02", offset_ms=3000, severity="high"))


def test_anomalies_come_newest_first_and_validate_against_the_contract(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill_anomalies(gateway_db)
    body = make_client().get("/api/anomalies").json()
    assert body["count"] == 3
    assert [i["timestamp"] for i in body["items"]] == [stamp(3000), stamp(2000), stamp(1000)]
    for item in body["items"]:
        assert schema_errors("anomaly-event", item) == []
    assert body["items"][1]["diagnosis"]["rule_id"] == "overheating"


def test_anomaly_filters_order_and_limit(gateway_db: GatewayDb, make_client: ClientFactory) -> None:
    _fill_anomalies(gateway_db)
    client = make_client()
    ascending = client.get("/api/anomalies", params={"order": "asc"}).json()["items"]
    assert [i["timestamp"] for i in ascending] == [stamp(1000), stamp(2000), stamp(3000)]
    one_machine = client.get("/api/anomalies", params={"machine_id": "legacy-press-02"}).json()
    assert one_machine["count"] == 1
    critical = client.get("/api/anomalies", params={"severity": "critical"}).json()["items"]
    assert [i["severity"] for i in critical] == ["critical"]
    windowed = client.get(
        "/api/anomalies",
        params={"from": "2026-12-04T10:00:01.500Z", "to": "2026-12-04T10:00:02.500Z"},
    ).json()
    assert windowed["count"] == 1
    assert client.get("/api/anomalies", params={"limit": 2}).json()["count"] == 2
    _assert_error(client.get("/api/anomalies", params={"limit": 0}), 422, "invalid_request")
    _assert_error(
        client.get("/api/anomalies", params={"order": "sideways"}), 422, "invalid_request"
    )


# ------------------------------------------------------------------ status


def test_status_reports_database_broker_and_an_unknown_gateway(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 2)
    body = make_client().get("/api/status").json()
    assert body["backend"] == "ok"
    assert body["database"]["state"] == "ok"
    assert body["database"]["telemetry_rows"] == 2
    assert body["database"]["outbox_pending"] == 0
    assert body["mqtt"]["state"] == "disconnected"  # no MACHINAEDGE_MQTT_HOST in the tests
    assert body["gateway"] == {"state": "unknown"}


def test_a_fresh_gateway_status_makes_it_online_and_fills_machine_link_states(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 1)
    client = make_client()
    feed(client, "machinaedge/gateway-01/status", status_doc())
    body = client.get("/api/status").json()
    assert body["gateway"]["state"] == "online"
    assert body["gateway"]["status"]["mqtt"]["outbox_pending"] == 0
    assert schema_errors("connectivity-status", body["gateway"]["status"]) == []
    states = {m["machine_id"]: m["link_state"] for m in client.get("/api/machines").json()["items"]}
    assert states == {"legacy-press-02": "degraded", "machine-01": "connected"}


def test_a_gateway_that_stopped_reporting_is_offline_and_link_states_become_unknown(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 1)
    client = make_client()
    feed(
        client,
        "machinaedge/gateway-01/status",
        status_doc(),
        received_at=datetime.now(UTC) - timedelta(seconds=60),
    )
    gateway = client.get("/api/status").json()["gateway"]
    assert gateway["state"] == "offline"
    assert gateway["age_seconds"] >= 60
    assert client.get("/api/machines").json()["items"][0]["link_state"] == "unknown"


# ------------------------------------------------------------------ cross-cutting


def test_every_response_carries_a_request_id_and_errors_repeat_it(
    make_client: ClientFactory,
) -> None:
    client = make_client()
    generated = client.get("/api/health")
    assert len(generated.headers["X-Request-ID"]) >= 8
    echoed = client.get("/api/telemetry/history", headers={"X-Request-ID": "abc-123"})
    assert echoed.headers["X-Request-ID"] == "abc-123"
    assert echoed.json()["error"]["request_id"] == "abc-123"
    hostile = client.get("/api/health", headers={"X-Request-ID": "x" * 200})
    assert len(hostile.headers["X-Request-ID"]) <= 64


def test_unknown_paths_and_methods_use_the_error_contract(make_client: ClientFactory) -> None:
    client = make_client()
    _assert_error(client.get("/api/nothing"), 404, "not_found")
    _assert_error(client.post("/api/health"), 405, "method_not_allowed")


def test_the_openapi_document_lists_every_documented_endpoint(make_client: ClientFactory) -> None:
    document = make_client().get("/openapi.json").json()
    for path in (
        "/api/health",
        "/api/machines",
        "/api/telemetry/latest",
        "/api/telemetry/history",
        "/api/anomalies",
        "/api/status",
        "/api/simulator/fault",
        "/api/simulator/machines",
    ):
        assert path in document["paths"], path


def test_cors_allows_the_dashboard_origin_only(make_client: ClientFactory) -> None:
    client = make_client()
    allowed = client.options(
        "/api/simulator/fault",
        headers={"Origin": "http://localhost:3000", "Access-Control-Request-Method": "DELETE"},
    )
    assert allowed.headers["access-control-allow-origin"] == "http://localhost:3000"
    refused = client.options(
        "/api/simulator/fault",
        headers={"Origin": "http://evil.example", "Access-Control-Request-Method": "DELETE"},
    )
    assert "access-control-allow-origin" not in refused.headers


def test_a_corrupt_database_file_gives_503_not_a_crash(
    tmp_path: Path, make_client: ClientFactory
) -> None:
    (tmp_path / "gateway.db").write_bytes(b"this is not a sqlite database" * 100)
    client = make_client()
    _assert_error(
        client.get(
            "/api/telemetry/history", params={"machine_id": "machine-01", "from": FROM, "to": TO}
        ),
        503,
        "database_unavailable",
    )
    assert client.get("/api/status").json()["database"]["state"] == "unavailable"


def test_a_page_that_ends_exactly_at_the_limit_has_no_cursor_and_one_more_row_has(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    _fill(gateway_db, 5)
    client = make_client()
    params: dict[str, Any] = {"machine_id": "machine-01", "from": FROM, "to": TO}
    exact = client.get("/api/telemetry/history", params={**params, "limit": 5}).json()
    assert exact["count"] == 5
    assert exact["next_cursor"] is None  # no empty trailing page
    short = client.get("/api/telemetry/history", params={**params, "limit": 4}).json()
    assert short["next_cursor"] is not None
    rest = client.get(
        "/api/telemetry/history", params={**params, "limit": 4, "cursor": short["next_cursor"]}
    ).json()
    assert [i["sequence"] for i in rest["items"]] == [4]
    assert rest["next_cursor"] is None


def test_status_counts_records_stored_but_not_yet_acknowledged_by_the_broker(
    gateway_db: GatewayDb, make_client: ClientFactory
) -> None:
    """The gateway cannot report its backlog while the broker is down; the database still can."""
    _fill(gateway_db, 3)
    gateway_db.add_outbox("m-1", sent=True)
    gateway_db.add_outbox("m-2", sent=False)
    gateway_db.add_outbox("m-3", sent=False)
    database = make_client().get("/api/status").json()["database"]
    assert database["outbox_pending"] == 2
    assert database["last_telemetry_at"] == stamp(2000)
