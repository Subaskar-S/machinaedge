"""One MQTT message in, live state and WebSocket frame out (requirements 7.4 and 8)."""

import asyncio
import json
from datetime import UTC, datetime
from typing import Any

from backend_support import anomaly_doc, status_doc, telemetry_doc

from machinaedge_backend.ingest import MAX_PAYLOAD_BYTES, Ingestor, Outcome
from machinaedge_backend.live import (
    SUBSCRIBER_QUEUE_SIZE,
    Broadcaster,
    LiveState,
    SeenIds,
    snapshot_frames,
)


def _setup() -> tuple[Ingestor, LiveState, Broadcaster]:
    state, broadcaster = LiveState(), Broadcaster()
    return Ingestor(state, broadcaster), state, broadcaster


def _bytes(document: dict[str, Any]) -> bytes:
    return json.dumps(document).encode()


def test_a_telemetry_message_updates_the_latest_sample_and_is_broadcast() -> None:
    async def scenario() -> None:
        ingestor, state, broadcaster = _setup()
        subscription = broadcaster.subscribe()
        document = telemetry_doc(sequence=3)
        outcome = ingestor.handle("machinaedge/machine-01/telemetry", _bytes(document))
        assert outcome is Outcome.ACCEPTED
        latest = state.latest("machine-01")
        assert latest is not None
        assert latest.sequence == 3
        frame = subscription.queue.get_nowait()
        assert frame["type"] == "telemetry"
        assert frame["data"]["message_id"] == document["message_id"]
        assert "current" not in frame["data"]["metrics"]  # absent, not null

    asyncio.run(scenario())


def test_a_redelivered_message_is_ignored_and_not_broadcast_twice() -> None:
    async def scenario() -> None:
        ingestor, _, broadcaster = _setup()
        subscription = broadcaster.subscribe()
        payload = _bytes(telemetry_doc())
        assert ingestor.handle("machinaedge/machine-01/telemetry", payload) is Outcome.ACCEPTED
        assert ingestor.handle("machinaedge/machine-01/telemetry", payload) is Outcome.DUPLICATE
        anomaly = _bytes(anomaly_doc())
        assert ingestor.handle("machinaedge/machine-01/anomaly", anomaly) is Outcome.ACCEPTED
        assert ingestor.handle("machinaedge/machine-01/anomaly", anomaly) is Outcome.DUPLICATE
        assert subscription.queue.qsize() == 2

    asyncio.run(scenario())


def test_an_older_sample_never_replaces_a_newer_latest() -> None:
    async def scenario() -> None:
        ingestor, state, _ = _setup()
        newer = telemetry_doc(sequence=9, offset_ms=9000)
        older = telemetry_doc(sequence=2, offset_ms=2000)
        ingestor.handle("machinaedge/machine-01/telemetry", _bytes(newer))
        ingestor.handle("machinaedge/machine-01/telemetry", _bytes(older))
        latest = state.latest("machine-01")
        assert latest is not None
        assert latest.sequence == 9

    asyncio.run(scenario())


def test_invalid_messages_are_dropped_and_change_nothing() -> None:
    async def scenario() -> None:
        ingestor, state, broadcaster = _setup()
        subscription = broadcaster.subscribe()
        topic = "machinaedge/machine-01/telemetry"
        wrong_unit = telemetry_doc()
        wrong_unit["metrics"]["temperature"]["unit"] = "fahrenheit"
        cases: list[tuple[str, bytes]] = [
            (topic, b"not json"),
            (topic, b"{}"),
            (topic, _bytes(wrong_unit)),
            (topic, _bytes({**telemetry_doc(), "extra": 1})),
            ("machinaedge/machine-01/telemetry/extra", _bytes(telemetry_doc())),
            ("other/machine-01/telemetry", _bytes(telemetry_doc())),
            (topic, b"x" * (MAX_PAYLOAD_BYTES + 1)),
            ("machinaedge/machine-01/anomaly", _bytes(telemetry_doc())),
        ]
        for case_topic, payload in cases:
            assert ingestor.handle(case_topic, payload) is Outcome.INVALID, case_topic
        assert state.latest_all() == []
        assert subscription.queue.empty()

    asyncio.run(scenario())


def test_a_message_whose_machine_differs_from_its_topic_is_dropped() -> None:
    async def scenario() -> None:
        ingestor, state, _ = _setup()
        outcome = ingestor.handle(
            "machinaedge/machine-02/telemetry", _bytes(telemetry_doc(machine_id="machine-01"))
        )
        assert outcome is Outcome.INVALID
        assert state.latest_all() == []
        other = ingestor.handle("machinaedge/machine-02/anomaly", _bytes(anomaly_doc()))
        assert other is Outcome.INVALID
        status = ingestor.handle("machinaedge/gateway-99/status", _bytes(status_doc()))
        assert status is Outcome.INVALID
        assert state.gateway is None

    asyncio.run(scenario())


def test_the_gateway_status_is_kept_and_a_stale_one_does_not_replace_a_newer_one() -> None:
    async def scenario() -> None:
        ingestor, state, _ = _setup()
        received = datetime.now(UTC)
        newer = status_doc(offset_ms=5000)
        older = status_doc(state="disconnected", offset_ms=1000)
        topic = "machinaedge/gateway-01/status"
        ingestor.handle(topic, _bytes(newer), received)
        ingestor.handle(topic, _bytes(older), received)  # e.g. a retained message replayed late
        assert state.gateway is not None
        assert state.gateway.status.timestamp == newer["timestamp"]

    asyncio.run(scenario())


def test_a_new_client_receives_the_latest_sample_of_every_machine_first() -> None:
    async def scenario() -> None:
        ingestor, state, _ = _setup()
        ingestor.handle("machinaedge/machine-01/telemetry", _bytes(telemetry_doc(sequence=1)))
        ingestor.handle("machinaedge/machine-01/telemetry", _bytes(telemetry_doc(sequence=2)))
        ingestor.handle(
            "machinaedge/legacy-press-02/telemetry",
            _bytes(telemetry_doc(machine_id="legacy-press-02", sequence=7)),
        )
        ingestor.handle("machinaedge/gateway-01/status", _bytes(status_doc()))
        frames = list(snapshot_frames(state))
        assert [f["type"] for f in frames] == ["telemetry", "telemetry", "status"]
        assert [f["data"]["machine_id"] for f in frames[:2]] == ["legacy-press-02", "machine-01"]
        assert frames[1]["data"]["sequence"] == 2

    asyncio.run(scenario())


def test_seen_ids_forget_the_oldest_first_and_stay_bounded() -> None:
    seen = SeenIds(capacity=3)
    assert all(seen.add_if_new(i) for i in ("a", "b", "c"))
    assert not seen.add_if_new("c")
    assert seen.add_if_new("d")  # evicts "a"
    assert len(seen) == 3
    assert seen.add_if_new("a")  # forgotten, so new again
    assert not seen.add_if_new("d")


def test_a_client_that_cannot_keep_up_is_dropped_without_affecting_others() -> None:
    async def scenario() -> None:
        ingestor, _, broadcaster = _setup()
        slow, fast = broadcaster.subscribe(), broadcaster.subscribe()
        for sequence in range(SUBSCRIBER_QUEUE_SIZE + 5):
            ingestor.handle(
                "machinaedge/machine-01/telemetry", _bytes(telemetry_doc(sequence=sequence))
            )
            while not fast.queue.empty():  # the fast client keeps draining
                fast.queue.get_nowait()
        assert slow.overflowed
        assert not fast.overflowed
        assert broadcaster.client_count == 1

    asyncio.run(scenario())
