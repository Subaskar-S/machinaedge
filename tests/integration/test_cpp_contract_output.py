"""What the C++ gateway really writes must satisfy the JSON Schema contracts.

The C++ unit tests (``make cpp-test``) write serialised messages and a populated gateway database
into ``build/<preset>/contract-output``. This test validates them with the real schemas, and reads
the database the way the backend will: a separate read-only connection, no gateway code involved.
"""

import json
import os
import sqlite3
from pathlib import Path
from typing import Any

import pytest
from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012

pytestmark = pytest.mark.integration

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_DIR = ROOT / "contracts" / "schemas"
OUTPUT_DIR = Path(
    os.environ.get(
        "MACHINAEDGE_CONTRACT_OUTPUT_DIR", str(ROOT / "build" / "dev" / "contract-output")
    )
)


def _registry() -> Registry:
    registry: Registry = Registry()
    for path in sorted(SCHEMA_DIR.glob("*.schema.json")):
        contents = json.loads(path.read_text(encoding="utf-8"))
        registry = registry.with_resource(
            contents["$id"], Resource.from_contents(contents, default_specification=DRAFT202012)
        )
    return registry


def _validator(schema_name: str) -> Draft202012Validator:
    schema = json.loads((SCHEMA_DIR / f"{schema_name}.v1.schema.json").read_text(encoding="utf-8"))
    return Draft202012Validator(schema, registry=_registry(), format_checker=FormatChecker())


def _errors(schema_name: str, document: Any) -> list[str]:
    return [e.message for e in _validator(schema_name).iter_errors(document)]


def _require(path: Path) -> Path:
    if not path.exists():
        pytest.fail(
            f"{path} is missing: run 'make cpp-test' first, it writes the files this test checks",
            pytrace=False,
        )
    return path


def _readonly_connection() -> sqlite3.Connection:
    database = _require(OUTPUT_DIR / "gateway.db")
    return sqlite3.connect(f"{database.resolve().as_uri()}?mode=ro", uri=True)


@pytest.mark.parametrize(
    ("file_name", "schema"),
    [
        ("telemetry.normal.json", "telemetry"),
        ("telemetry.full.json", "telemetry"),
        ("anomaly-event.threshold.json", "anomaly-event"),
        ("anomaly-event.diagnosis.json", "anomaly-event"),
        ("anomaly-event.loss.json", "anomaly-event"),
    ],
)
def test_serialised_messages_satisfy_their_schema(file_name: str, schema: str) -> None:
    document = json.loads(_require(OUTPUT_DIR / file_name).read_text(encoding="utf-8"))
    assert _errors(schema, document) == []


def test_every_telemetry_row_satisfies_the_schema_and_matches_its_columns() -> None:
    with _readonly_connection() as connection:
        rows = connection.execute(
            "SELECT message_id, gateway_id, machine_id, sequence, ts_utc, payload_json "
            "FROM telemetry"
        ).fetchall()
    assert len(rows) == 21
    for message_id, gateway_id, machine_id, sequence, ts_utc, payload in rows:
        document = json.loads(payload)
        assert _errors("telemetry", document) == []
        # The indexed columns the backend filters on must agree with the document it returns.
        assert document["message_id"] == message_id
        assert document["gateway_id"] == gateway_id
        assert document["machine_id"] == machine_id
        assert document["sequence"] == sequence
        assert document["timestamp"] == ts_utc


def test_stored_values_keep_their_quality_flag_and_are_never_clamped() -> None:
    with _readonly_connection() as connection:
        payload = connection.execute(
            "SELECT payload_json FROM telemetry WHERE machine_id = 'machine-01' AND sequence = 7"
        ).fetchone()[0]
    temperature = json.loads(payload)["metrics"]["temperature"]
    assert temperature == {"value": 131.7, "unit": "celsius", "quality": "suspect"}


def test_every_anomaly_row_satisfies_the_schema() -> None:
    with _readonly_connection() as connection:
        rows = connection.execute(
            "SELECT event_id, machine_id, ts_utc, severity, payload_json FROM anomalies"
        ).fetchall()
    assert len(rows) == 1
    event_id, machine_id, ts_utc, severity, payload = rows[0]
    document = json.loads(payload)
    assert _errors("anomaly-event", document) == []
    assert (
        document["event_id"],
        document["machine_id"],
        document["timestamp"],
        document["severity"],
    ) == (
        event_id,
        machine_id,
        ts_utc,
        severity,
    )
    assert document["diagnosis"]["rule_id"] == "bearing_wear"


def test_outbox_payloads_are_identical_to_the_stored_documents_and_use_the_topic_convention() -> (
    None
):
    with _readonly_connection() as connection:
        outbox = connection.execute(
            "SELECT message_id, topic, payload_json, sent_utc FROM outbox ORDER BY id"
        ).fetchall()
        stored = {
            row[0]: row[1]
            for row in connection.execute(
                "SELECT message_id, payload_json FROM telemetry "
                "UNION ALL SELECT event_id, payload_json FROM anomalies"
            )
        }
    assert len(outbox) == 22  # 21 telemetry + 1 anomaly
    for message_id, topic, payload, _ in outbox:
        assert (
            payload == stored[message_id]
        )  # what is published is byte-identical to what is stored
        document = json.loads(payload)
        kind = "telemetry" if "metrics" in document else "anomaly"
        assert topic == f"machinaedge/{document['machine_id']}/{kind}"
    sent = [row for row in outbox if row[3] is not None]
    unsent = [row for row in outbox if row[3] is None]
    assert len(sent) == 5
    assert len(unsent) == 17


def test_message_ids_are_unique_across_telemetry_and_anomalies() -> None:
    with _readonly_connection() as connection:
        ids = [row[0] for row in connection.execute("SELECT message_id FROM outbox")]
    assert len(ids) == len(set(ids))


def test_a_reader_can_open_the_wal_database_read_only_and_cannot_write() -> None:
    with _readonly_connection() as connection:
        assert connection.execute("PRAGMA journal_mode").fetchone()[0] == "wal"
        with pytest.raises(sqlite3.OperationalError, match="readonly"):
            connection.execute("DELETE FROM telemetry")
        assert connection.execute("PRAGMA integrity_check").fetchone()[0] == "ok"


def test_history_query_the_backend_will_run_returns_ordered_rows() -> None:
    """The documented history access pattern: one machine, a time range, ascending by timestamp."""
    with _readonly_connection() as connection:
        rows = connection.execute(
            "SELECT ts_utc, sequence FROM telemetry "
            "WHERE machine_id = ? AND ts_utc >= ? AND ts_utc < ? ORDER BY ts_utc, id",
            ("machine-01", "2026-12-04T10:00:05.000Z", "2026-12-04T10:00:10.000Z"),
        ).fetchall()
        plan = connection.execute(
            "EXPLAIN QUERY PLAN SELECT ts_utc FROM telemetry "
            "WHERE machine_id = 'machine-01' AND ts_utc >= 'a' ORDER BY ts_utc"
        ).fetchall()
    assert [sequence for _, sequence in rows] == [5, 6, 7, 8, 9]
    assert [ts for ts, _ in rows] == sorted(ts for ts, _ in rows)
    assert any(
        "idx_telemetry_machine_ts" in str(step) for step in plan
    )  # the index is actually used
