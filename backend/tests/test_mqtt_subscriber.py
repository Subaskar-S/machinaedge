"""The MQTT subscriber with a scripted broker connection (no network, no real sleeping)."""

import asyncio
import json
from collections.abc import AsyncIterator
from types import TracebackType
from typing import Any, Self

import aiomqtt
import pytest
from backend_support import telemetry_doc

from machinaedge_backend.config import Settings
from machinaedge_backend.ingest import SUBSCRIPTIONS, Ingestor
from machinaedge_backend.live import Broadcaster, LiveState
from machinaedge_backend.mqtt_subscriber import (
    MAX_RECONNECT_SECONDS,
    MIN_RECONNECT_SECONDS,
    MqttSubscriber,
)


class _Message:
    def __init__(self, topic: str, payload: object) -> None:
        self.topic = topic
        self.payload = payload


class FakeBroker:
    """Each connection attempt takes the next script step: an error, or a list of messages."""

    def __init__(self, script: list[Exception | list[_Message]]) -> None:
        self.script = list(script)
        self.subscriptions: list[list[tuple[str, int]]] = []
        self.attempts = 0
        self.done = asyncio.Event()

    def client(self, **_kwargs: Any) -> "_FakeClient":
        return _FakeClient(self)


class _FakeClient:
    def __init__(self, broker: FakeBroker) -> None:
        self._broker = broker
        self._step: Exception | list[_Message] = []

    async def __aenter__(self) -> Self:
        self._broker.attempts += 1
        step = self._broker.script.pop(0) if self._broker.script else []
        if isinstance(step, Exception):
            raise step
        self._step = step
        return self

    async def __aexit__(
        self,
        _type: type[BaseException] | None,
        _value: BaseException | None,
        _traceback: TracebackType | None,
    ) -> None:
        return None

    async def subscribe(self, topics: list[tuple[str, int]]) -> None:
        self._broker.subscriptions.append(topics)

    @property
    def messages(self) -> AsyncIterator[_Message]:
        return self._iterate()

    async def _iterate(self) -> AsyncIterator[_Message]:
        for message in self._step:  # type: ignore[union-attr]
            yield message
        if not self._broker.script:
            self._broker.done.set()
            await asyncio.sleep(3600)  # stay connected until the test stops the subscriber
        else:
            raise aiomqtt.MqttError("connection lost")


def _settings(host: str | None = "broker.test") -> Settings:
    env = {"MACHINAEDGE_DB_PATH": "/nonexistent.db"}
    if host:
        env["MACHINAEDGE_MQTT_HOST"] = host
    return Settings.from_env(env)


async def _run(
    broker: FakeBroker, monkeypatch: pytest.MonkeyPatch
) -> tuple[MqttSubscriber, LiveState, list[float]]:
    monkeypatch.setattr("machinaedge_backend.mqtt_subscriber.aiomqtt.Client", broker.client)
    delays: list[float] = []

    async def no_wait(seconds: float) -> None:
        delays.append(seconds)
        await asyncio.sleep(0)

    state = LiveState()
    subscriber = MqttSubscriber(_settings(), Ingestor(state, Broadcaster()), no_wait)
    subscriber.start()
    await asyncio.wait_for(broker.done.wait(), 5)
    return subscriber, state, delays


def _message(sequence: int) -> _Message:
    document = telemetry_doc(sequence=sequence, offset_ms=sequence * 1000)
    return _Message("machinaedge/machine-01/telemetry", json.dumps(document).encode())


def test_it_subscribes_to_the_three_gateway_topics_with_qos_1_and_ingests_messages(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    async def scenario() -> None:
        broker = FakeBroker([[_message(1), _message(2)]])
        subscriber, state, _ = await _run(broker, monkeypatch)
        assert broker.subscriptions == [[(topic, 1) for topic in SUBSCRIPTIONS]]
        assert subscriber.state == "connected"
        assert subscriber.last_message_at is not None
        latest = state.latest("machine-01")
        assert latest is not None
        assert latest.sequence == 2
        await subscriber.stop()
        assert str(subscriber.state) == "disconnected"  # str(): mypy narrowed it above

    asyncio.run(scenario())


def test_the_reconnect_delay_doubles_to_a_cap_and_resets_after_a_good_connection(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    async def scenario() -> None:
        failures: list[Exception | list[_Message]] = [aiomqtt.MqttError("down")] * 8
        broker = FakeBroker([*failures, [_message(1)], aiomqtt.MqttError("down again"), []])
        subscriber, _, delays = await _run(broker, monkeypatch)
        assert delays[:8] == [1.0, 2.0, 4.0, 8.0, 16.0, 30.0, 30.0, 30.0]
        assert delays[8] == MIN_RECONNECT_SECONDS  # the lost connection after a success
        assert max(delays) == MAX_RECONNECT_SECONDS
        await subscriber.stop()

    asyncio.run(scenario())


def test_it_reports_reconnecting_while_the_broker_is_unreachable(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    async def scenario() -> None:
        broker = FakeBroker([aiomqtt.MqttError("down"), aiomqtt.MqttError("down")])
        monkeypatch.setattr("machinaedge_backend.mqtt_subscriber.aiomqtt.Client", broker.client)
        states: list[str] = []
        holder: list[MqttSubscriber] = []

        async def observe(_seconds: float) -> None:
            states.append(holder[0].state)
            await asyncio.sleep(0)

        subscriber = MqttSubscriber(_settings(), Ingestor(LiveState(), Broadcaster()), observe)
        holder.append(subscriber)
        subscriber.start()
        await asyncio.wait_for(broker.done.wait(), 5)
        assert states[:2] == ["reconnecting", "reconnecting"]
        await subscriber.stop()

    asyncio.run(scenario())


def test_messages_that_are_not_bytes_are_ignored(monkeypatch: pytest.MonkeyPatch) -> None:
    async def scenario() -> None:
        odd = [_Message("machinaedge/machine-01/telemetry", payload) for payload in (None, "x", 5)]
        broker = FakeBroker([[*odd, _message(3)]])
        subscriber, state, _ = await _run(broker, monkeypatch)
        latest = state.latest("machine-01")
        assert latest is not None
        assert latest.sequence == 3
        await subscriber.stop()

    asyncio.run(scenario())


def test_without_a_broker_host_the_subscriber_stays_off() -> None:
    async def scenario() -> None:
        subscriber = MqttSubscriber(_settings(host=None), Ingestor(LiveState(), Broadcaster()))
        subscriber.start()
        assert subscriber.state == "disconnected"
        await subscriber.stop()

    asyncio.run(scenario())
