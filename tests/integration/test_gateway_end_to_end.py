"""The real C++ gateway, end to end, with nothing mocked.

A Python simulator serves Modbus TCP, the gateway binary polls it, stores everything in SQLite and
delivers it to a real Mosquitto broker. The database is read through a separate read-only
connection and every message is validated against the JSON Schema contracts.
"""

import json
from pathlib import Path

import pytest
from gateway_support import (
    Broker,
    Subscriber,
    schema_errors,
    start_gateway,
    wait_until,
)
from support import SimulatorProcess

pytestmark = pytest.mark.integration

FAULT_WAIT_SECONDS = 60
OUTAGE_SECONDS = 5
DELIVERY_WAIT_SECONDS = 90


def test_without_a_broker_samples_and_anomalies_are_stored_and_wait_in_the_outbox(
    simulator: SimulatorProcess, config_dir: Path, tmp_path: Path
) -> None:
    gateway = start_gateway(config_dir, tmp_path, "gateway-it")
    try:
        wait_until(lambda: gateway.scalar("SELECT COUNT(*) FROM telemetry") >= 6, 20, "six samples")
        simulator.control(
            "POST", "/machines/machine-01/fault", {"fault": "bearing_wear", "ramp_seconds": 3}
        )
        wait_until(
            lambda: any(
                '"bearing_wear"' in row[0]
                for row in gateway.query("SELECT payload_json FROM anomalies")
            ),
            FAULT_WAIT_SECONDS,
            "a bearing_wear diagnosis on an anomaly",
        )
    finally:
        exit_code = gateway.stop()
    assert exit_code == 0, gateway.log_file.read_text()

    events = {event["event"] for event in gateway.log_events()}
    assert "mqtt_disabled" in events
    assert "gateway_started" in events
    assert "gateway_stopped" in events

    for (payload,) in gateway.query("SELECT payload_json FROM telemetry"):
        assert schema_errors("telemetry", json.loads(payload)) == []
    anomalies = [json.loads(row[0]) for row in gateway.query("SELECT payload_json FROM anomalies")]
    assert anomalies
    for anomaly in anomalies:
        assert schema_errors("anomaly-event", anomaly) == []
    diagnosed = [a for a in anomalies if "diagnosis" in a]
    assert any(a["diagnosis"]["rule_id"] == "bearing_wear" for a in diagnosed)
    # Without a broker nothing is acknowledged, so every message is still waiting.
    total = gateway.scalar("SELECT COUNT(*) FROM telemetry") + len(anomalies)
    assert gateway.scalar("SELECT COUNT(*) FROM outbox WHERE sent_utc IS NULL") == total
    # Sequence numbers are per machine and have no gaps while storage is healthy.
    for machine, count, low, high in gateway.query(
        "SELECT machine_id, COUNT(*), MIN(sequence), MAX(sequence) FROM telemetry GROUP BY 1"
    ):
        assert low == 0, machine
        assert high - low + 1 == count, machine


def test_a_broker_outage_loses_nothing_and_the_backlog_drains_after_reconnect(
    simulator: SimulatorProcess, config_dir: Path, tmp_path: Path
) -> None:
    broker_dir = tmp_path / "broker"
    broker_dir.mkdir()
    broker = Broker(broker_dir)
    subscriber = Subscriber(broker.port, "it-subscriber", tmp_path / "received.log")
    broker.start()
    subscriber.start()
    gateway = start_gateway(config_dir, tmp_path, "gateway-it", mqtt_port=broker.port)
    try:
        wait_until(
            lambda: sum(1 for t, _ in subscriber.messages() if t.endswith("/telemetry")) >= 4,
            30,
            "telemetry to arrive at the subscriber",
        )

        # --- broker goes away; the gateway must keep polling and storing
        broker.stop()
        subscriber.stop()
        rows_at_outage = gateway.scalar("SELECT COUNT(*) FROM telemetry")
        wait_until(
            lambda: (
                gateway.scalar("SELECT COUNT(*) FROM telemetry")
                >= rows_at_outage + 2 * OUTAGE_SECONDS - 2
            ),
            OUTAGE_SECONDS + 15,
            "samples to keep being stored while the broker is down",
        )
        backlog = gateway.scalar("SELECT COUNT(*) FROM outbox WHERE sent_utc IS NULL")
        assert backlog >= 2 * OUTAGE_SECONDS - 2

        # --- broker returns; everything stored so far must be delivered
        broker.start()
        subscriber.start()
        boundary = gateway.scalar("SELECT COALESCE(MAX(id), 0) FROM outbox")
        wait_until(
            lambda: (
                gateway.scalar(
                    "SELECT COUNT(*) FROM outbox WHERE sent_utc IS NULL AND id <= ?", (boundary,)
                )
                == 0
            ),
            DELIVERY_WAIT_SECONDS,
            "the outbox backlog to be acknowledged by the broker",
        )

        expected = {
            row[0]
            for row in gateway.query("SELECT message_id FROM outbox WHERE id <= ?", (boundary,))
        }

        def missing() -> set[str]:
            got = {p.get("message_id", p.get("event_id")) for _, p in subscriber.messages()}
            return expected - got

        wait_until(lambda: not missing(), 30, "the subscriber to receive every stored message")
    finally:
        exit_code = gateway.stop()
        subscriber.stop()
        broker.stop()
    assert exit_code == 0, gateway.log_file.read_text()

    events = [event["event"] for event in gateway.log_events()]
    assert "outbox_delivery_failed" in events
    assert "outbox_delivery_restored" in events

    received = subscriber.messages()
    for topic, payload in received:
        schema = (
            "telemetry"
            if topic.endswith("/telemetry")
            else "anomaly-event"
            if topic.endswith("/anomaly")
            else "connectivity-status"
        )
        assert schema_errors(schema, payload) == [], (topic, payload)
    statuses = [payload for topic, payload in received if topic.endswith("/status")]
    assert statuses, "the retained connectivity status was never published"
    summary = [(s["timestamp"], s["mqtt"]["state"], s["mqtt"]["outbox_pending"]) for s in statuses]
    assert statuses[-1]["mqtt"]["state"] == "connected", summary
    assert statuses[-1]["gateway_id"] == "gateway-it"
