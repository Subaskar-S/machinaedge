"""Helpers shared by the backend tests: a gateway-shaped database, message builders, schemas."""

import json
import sqlite3
import uuid
from pathlib import Path
from typing import Any

from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_DIR = ROOT / "contracts" / "schemas"
EXAMPLES = ROOT / "contracts" / "examples"
BASE_SECONDS = 1796378400  # 2026-12-04T10:00:00Z

# The gateway creates this schema (edge/src/storage_schema.cpp). The end-to-end test in
# tests/integration runs the real gateway, so a drift between this copy and the C++ code is caught.
GATEWAY_SCHEMA = """
CREATE TABLE telemetry (
    id INTEGER PRIMARY KEY, message_id TEXT NOT NULL UNIQUE, gateway_id TEXT NOT NULL,
    machine_id TEXT NOT NULL, sequence INTEGER NOT NULL CHECK (sequence >= 0),
    ts_utc TEXT NOT NULL, payload_json TEXT NOT NULL, UNIQUE (gateway_id, machine_id, sequence)
) STRICT;
CREATE INDEX idx_telemetry_machine_ts ON telemetry (machine_id, ts_utc);
CREATE TABLE anomalies (
    id INTEGER PRIMARY KEY, event_id TEXT NOT NULL UNIQUE, machine_id TEXT NOT NULL,
    ts_utc TEXT NOT NULL, severity TEXT NOT NULL
        CHECK (severity IN ('warning', 'high', 'critical')),
    payload_json TEXT NOT NULL
) STRICT;
CREATE INDEX idx_anomalies_machine_ts ON anomalies (machine_id, ts_utc);
CREATE TABLE outbox (
    id INTEGER PRIMARY KEY, message_id TEXT NOT NULL UNIQUE, topic TEXT NOT NULL,
    payload_json TEXT NOT NULL, created_utc TEXT NOT NULL, sent_utc TEXT
) STRICT;
"""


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


def stamp(offset_ms: int) -> str:
    """Timestamp `offset_ms` after 10:00:00Z, in the gateway's format (millisecond precision)."""
    seconds, millis = divmod(offset_ms, 1000)
    base = 1796378400 + seconds
    from datetime import UTC, datetime

    moment = datetime.fromtimestamp(base, UTC)
    return moment.strftime("%Y-%m-%dT%H:%M:%S") + f".{millis:03d}Z"


def telemetry_doc(
    machine_id: str = "machine-01",
    sequence: int = 0,
    offset_ms: int = 0,
    temperature: float = 65.2,
    message_id: str | None = None,
    with_extras: bool = False,
) -> dict[str, Any]:
    metrics: dict[str, Any] = {
        "temperature": {"value": temperature, "unit": "celsius", "quality": "good"},
        "vibration": {"value": 2.1, "unit": "mm/s", "quality": "good"},
        "pressure": {"value": 4.5, "unit": "bar", "quality": "good"},
        "motor_speed": {"value": 1450, "unit": "rpm", "quality": "good"},
    }
    if with_extras:
        metrics["current"] = {"value": 8.4, "unit": "ampere", "quality": "good"}
        metrics["voltage"] = {"value": 230.0, "unit": "volt", "quality": "good"}
    return {
        "schema_version": "1.0",
        "message_id": message_id or str(uuid.uuid4()),
        "gateway_id": "gateway-01",
        "machine_id": machine_id,
        "sequence": sequence,
        "timestamp": stamp(offset_ms),
        "metrics": metrics,
    }


def anomaly_doc(
    machine_id: str = "machine-01",
    offset_ms: int = 0,
    severity: str = "critical",
    event_id: str | None = None,
    diagnosis: bool = False,
) -> dict[str, Any]:
    document: dict[str, Any] = {
        "schema_version": "1.0",
        "event_id": event_id or str(uuid.uuid4()),
        "gateway_id": "gateway-01",
        "machine_id": machine_id,
        "timestamp": stamp(offset_ms),
        "kind": "threshold_high",
        "severity": severity,
        "metric": "temperature",
        "value": 90.0,
        "unit": "celsius",
        "threshold": 85.0,
        "message": "temperature 90.00 celsius is above the critical limit 85.00",
    }
    if diagnosis:
        document["diagnosis"] = {
            "rule_id": "overheating",
            "likely_cause": "Cooling failure or overload suspected",
            "recommended_inspection": "Check cooling airflow",
            "evidence": ["temperature high: 90.00 celsius"],
        }
    return document


def status_doc(state: str = "connected", offset_ms: int = 0) -> dict[str, Any]:
    return {
        "schema_version": "1.0",
        "gateway_id": "gateway-01",
        "timestamp": stamp(offset_ms),
        "machine_links": [
            {"machine_id": "machine-01", "state": state, "consecutive_failures": 0},
            {"machine_id": "legacy-press-02", "state": "degraded", "consecutive_failures": 1},
        ],
        "mqtt": {"state": "connected", "outbox_pending": 0},
        "storage": {"state": "ok", "telemetry_rows": 10},
    }


class GatewayDb:
    """A SQLite file shaped like the gateway's, written by the test (the backend only reads it)."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self._connection = sqlite3.connect(path)
        self._connection.execute("PRAGMA journal_mode = WAL")
        self._connection.executescript(GATEWAY_SCHEMA)

    def add_telemetry(self, document: dict[str, Any]) -> None:
        self._connection.execute(
            "INSERT INTO telemetry (message_id, gateway_id, machine_id, sequence, ts_utc,"
            " payload_json) VALUES (?, ?, ?, ?, ?, ?)",
            (
                document["message_id"],
                document["gateway_id"],
                document["machine_id"],
                document["sequence"],
                document["timestamp"],
                json.dumps(document),
            ),
        )
        self._connection.commit()

    def add_outbox(self, message_id: str, sent: bool) -> None:
        """One outbox row; `sent` rows were acknowledged by the broker."""
        self._connection.execute(
            "INSERT INTO outbox (message_id, topic, payload_json, created_utc, sent_utc)"
            " VALUES (?, 'machinaedge/machine-01/telemetry', '{}', ?, ?)",
            (message_id, stamp(0), stamp(1) if sent else None),
        )
        self._connection.commit()

    def add_raw_telemetry(self, machine_id: str, sequence: int, ts: str, payload: str) -> None:
        self._connection.execute(
            "INSERT INTO telemetry (message_id, gateway_id, machine_id, sequence, ts_utc,"
            " payload_json) VALUES (?, 'gateway-01', ?, ?, ?, ?)",
            (str(uuid.uuid4()), machine_id, sequence, ts, payload),
        )
        self._connection.commit()

    def add_anomaly(self, document: dict[str, Any]) -> None:
        self._connection.execute(
            "INSERT INTO anomalies (event_id, machine_id, ts_utc, severity, payload_json)"
            " VALUES (?, ?, ?, ?, ?)",
            (
                document["event_id"],
                document["machine_id"],
                document["timestamp"],
                document["severity"],
                json.dumps(document),
            ),
        )
        self._connection.commit()

    def close(self) -> None:
        self._connection.close()
