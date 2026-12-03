"""In-memory view of what the gateway published, plus the fan-out to WebSocket clients.

MQTT is the live path and SQLite is the source of truth for history. This module only keeps the
latest sample per machine, the last gateway status, and the ids already seen (QoS 1 may deliver a
message twice; requirement 7.4).
"""

import asyncio
import logging
from collections import OrderedDict
from collections.abc import Iterable
from dataclasses import dataclass, field
from datetime import datetime
from typing import Any

from machinaedge_backend.models import (
    AnomalyEvent,
    ConnectivityStatus,
    TelemetryMessage,
)
from machinaedge_backend.timeutil import parse

LOGGER = logging.getLogger(__name__)

MAX_REMEMBERED_IDS = 20_000
SUBSCRIBER_QUEUE_SIZE = 512
GATEWAY_OFFLINE_AFTER_SECONDS = 15.0  # three status intervals of five seconds


class SeenIds:
    """A bounded set that forgets the oldest ids first."""

    def __init__(self, capacity: int = MAX_REMEMBERED_IDS) -> None:
        self._capacity = capacity
        self._ids: OrderedDict[str, None] = OrderedDict()

    def add_if_new(self, identifier: str) -> bool:
        """Remember `identifier`. Returns False when it was seen before."""
        if identifier in self._ids:
            return False
        self._ids[identifier] = None
        if len(self._ids) > self._capacity:
            self._ids.popitem(last=False)
        return True

    def __len__(self) -> int:
        return len(self._ids)


def _sample_order(sample: TelemetryMessage) -> tuple[datetime, int]:
    return parse(sample.timestamp), sample.sequence


@dataclass
class GatewayStatusRecord:
    status: ConnectivityStatus
    received_at: datetime


class LiveState:
    """Latest sample per machine and the last gateway status. Used from the event loop only."""

    def __init__(self) -> None:
        self._latest: dict[str, TelemetryMessage] = {}
        self._gateway: GatewayStatusRecord | None = None
        self.telemetry_ids = SeenIds()
        self.anomaly_ids = SeenIds()

    def update_sample(self, sample: TelemetryMessage) -> None:
        """Keep the newest sample; a late redelivery of an older one must not replace it."""
        current = self._latest.get(sample.machine_id)
        if current is None or _sample_order(sample) >= _sample_order(current):
            self._latest[sample.machine_id] = sample

    def update_status(self, status: ConnectivityStatus, received_at: datetime) -> None:
        current = self._gateway
        if current is None or parse(status.timestamp) >= parse(current.status.timestamp):
            self._gateway = GatewayStatusRecord(status, received_at)

    def latest(self, machine_id: str) -> TelemetryMessage | None:
        return self._latest.get(machine_id)

    def latest_all(self) -> list[TelemetryMessage]:
        return [self._latest[key] for key in sorted(self._latest)]

    @property
    def gateway(self) -> GatewayStatusRecord | None:
        return self._gateway


@dataclass(eq=False)  # identity semantics: subscriptions live in a set
class Subscription:
    """One WebSocket client's queue of frames."""

    queue: asyncio.Queue[dict[str, Any]] = field(
        default_factory=lambda: asyncio.Queue(maxsize=SUBSCRIBER_QUEUE_SIZE)
    )
    overflowed: bool = False


class Broadcaster:
    """Delivers each frame to every connected client without ever blocking the MQTT reader.

    A client that cannot keep up is dropped (its queue is full) instead of slowing the others.
    """

    def __init__(self) -> None:
        self._subscriptions: set[Subscription] = set()

    def subscribe(self) -> Subscription:
        subscription = Subscription()
        self._subscriptions.add(subscription)
        return subscription

    def unsubscribe(self, subscription: Subscription) -> None:
        self._subscriptions.discard(subscription)

    def publish(self, frame: dict[str, Any]) -> None:
        for subscription in tuple(self._subscriptions):
            try:
                subscription.queue.put_nowait(frame)
            except asyncio.QueueFull:
                subscription.overflowed = True
                self._subscriptions.discard(subscription)
                LOGGER.warning("dropping a slow WebSocket client")

    @property
    def client_count(self) -> int:
        return len(self._subscriptions)


def telemetry_frame(sample: TelemetryMessage) -> dict[str, Any]:
    return _frame("telemetry", sample.model_dump(mode="json", exclude_none=True))


def anomaly_frame(event: AnomalyEvent) -> dict[str, Any]:
    return _frame("anomaly", event.model_dump(mode="json", exclude_none=True))


def status_frame(status: ConnectivityStatus) -> dict[str, Any]:
    return _frame("status", status.model_dump(mode="json", exclude_none=True))


def _frame(kind: str, data: dict[str, Any]) -> dict[str, Any]:
    return {"schema_version": "1.0", "type": kind, "data": data}


def snapshot_frames(state: LiveState) -> Iterable[dict[str, Any]]:
    """What a client receives first: the latest sample of each machine, then the gateway status."""
    yield from (telemetry_frame(sample) for sample in state.latest_all())
    if state.gateway is not None:
        yield status_frame(state.gateway.status)
