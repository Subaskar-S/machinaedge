"""Turn one raw MQTT message into live state and a WebSocket frame.

Kept free of any MQTT client so it can be tested with plain bytes. Invalid messages are logged and
dropped, never forwarded (design: "Invalid messages are logged and dropped").
"""

import logging
import re
from datetime import UTC, datetime
from enum import StrEnum

from pydantic import ValidationError

from machinaedge_backend.live import (
    Broadcaster,
    LiveState,
    anomaly_frame,
    status_frame,
    telemetry_frame,
)
from machinaedge_backend.models import AnomalyEvent, ConnectivityStatus, TelemetryMessage

LOGGER = logging.getLogger(__name__)

TOPIC_PATTERN = re.compile(r"^machinaedge/([a-z0-9][a-z0-9-]{1,62})/(telemetry|anomaly|status)$")
SUBSCRIPTIONS = ("machinaedge/+/telemetry", "machinaedge/+/anomaly", "machinaedge/+/status")
MAX_PAYLOAD_BYTES = 262_144


class Outcome(StrEnum):
    ACCEPTED = "accepted"
    DUPLICATE = "duplicate"
    INVALID = "invalid"


class Ingestor:
    def __init__(self, state: LiveState, broadcaster: Broadcaster) -> None:
        self._state = state
        self._broadcaster = broadcaster

    def handle(self, topic: str, payload: bytes, received_at: datetime | None = None) -> Outcome:
        received = received_at or datetime.now(UTC)
        matched = TOPIC_PATTERN.fullmatch(topic)
        if matched is None or len(payload) > MAX_PAYLOAD_BYTES:
            LOGGER.warning("dropping a message on unexpected topic %r or of odd size", topic[:80])
            return Outcome.INVALID
        subject, kind = matched.group(1), matched.group(2)
        try:
            if kind == "telemetry":
                return self._telemetry(subject, TelemetryMessage.model_validate_json(payload))
            if kind == "anomaly":
                return self._anomaly(subject, AnomalyEvent.model_validate_json(payload))
            return self._status(subject, ConnectivityStatus.model_validate_json(payload), received)
        except ValidationError as error:
            LOGGER.warning(
                "dropping an invalid %s message on %s: %d problem(s), first at %s",
                kind,
                topic,
                error.error_count(),
                ".".join(str(part) for part in error.errors()[0]["loc"]),
            )
            return Outcome.INVALID

    def _telemetry(self, topic_machine: str, sample: TelemetryMessage) -> Outcome:
        if sample.machine_id != topic_machine:
            LOGGER.warning("dropping telemetry whose machine_id differs from its topic")
            return Outcome.INVALID
        if not self._state.telemetry_ids.add_if_new(sample.message_id):
            return Outcome.DUPLICATE
        self._state.update_sample(sample)
        self._broadcaster.publish(telemetry_frame(sample))
        return Outcome.ACCEPTED

    def _anomaly(self, topic_machine: str, event: AnomalyEvent) -> Outcome:
        if event.machine_id != topic_machine:
            LOGGER.warning("dropping an anomaly whose machine_id differs from its topic")
            return Outcome.INVALID
        if not self._state.anomaly_ids.add_if_new(event.event_id):
            return Outcome.DUPLICATE
        self._broadcaster.publish(anomaly_frame(event))
        return Outcome.ACCEPTED

    def _status(
        self, topic_gateway: str, status: ConnectivityStatus, received: datetime
    ) -> Outcome:
        if status.gateway_id != topic_gateway:
            LOGGER.warning("dropping a status whose gateway_id differs from its topic")
            return Outcome.INVALID
        self._state.update_status(status, received)
        self._broadcaster.publish(status_frame(status))
        return Outcome.ACCEPTED
