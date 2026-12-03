"""MQTT subscriber with automatic reconnect. The live feed only: history comes from SQLite."""

import asyncio
import contextlib
import logging
from collections.abc import Awaitable, Callable
from datetime import UTC, datetime

import aiomqtt

from machinaedge_backend.config import Settings
from machinaedge_backend.ingest import SUBSCRIPTIONS, Ingestor
from machinaedge_backend.models import MqttState
from machinaedge_backend.timeutil import format_utc

LOGGER = logging.getLogger(__name__)

MIN_RECONNECT_SECONDS = 1.0
MAX_RECONNECT_SECONDS = 30.0
KEEPALIVE_SECONDS = 15
CONNECT_TIMEOUT_SECONDS = 5.0
QOS_AT_LEAST_ONCE = 1


class MqttSubscriber:
    def __init__(
        self,
        settings: Settings,
        ingestor: Ingestor,
        sleep: Callable[[float], Awaitable[None]] = asyncio.sleep,
    ) -> None:
        self._settings = settings
        self._ingestor = ingestor
        self._sleep = sleep  # injected so tests can see the reconnect schedule without waiting
        self._state: MqttState = "disconnected"
        self._last_message: datetime | None = None
        self._task: asyncio.Task[None] | None = None

    @property
    def state(self) -> MqttState:
        return self._state

    @property
    def last_message_at(self) -> str | None:
        return None if self._last_message is None else format_utc(self._last_message)

    def start(self) -> None:
        if self._settings.mqtt_host is None:
            LOGGER.warning("MACHINAEDGE_MQTT_HOST is not set: the live feed is disabled")
            return
        self._state = "reconnecting"
        self._task = asyncio.create_task(self._run(self._settings.mqtt_host), name="mqtt")

    async def stop(self) -> None:
        if self._task is not None:
            self._task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self._task
            self._task = None
        self._state = "disconnected"

    async def _run(self, host: str) -> None:
        delay = MIN_RECONNECT_SECONDS
        while True:
            try:
                async with aiomqtt.Client(
                    hostname=host,
                    port=self._settings.mqtt_port,
                    username=self._settings.mqtt_username,
                    password=self._settings.mqtt_password,
                    keepalive=KEEPALIVE_SECONDS,
                    timeout=CONNECT_TIMEOUT_SECONDS,
                ) as client:
                    await client.subscribe([(topic, QOS_AT_LEAST_ONCE) for topic in SUBSCRIPTIONS])
                    self._state = "connected"
                    delay = MIN_RECONNECT_SECONDS
                    LOGGER.info("subscribed to the gateway topics on %s", host)
                    async for message in client.messages:
                        self._last_message = datetime.now(UTC)
                        payload = message.payload
                        if isinstance(payload, bytes | bytearray):
                            self._ingestor.handle(str(message.topic), bytes(payload))
            except aiomqtt.MqttError as error:
                LOGGER.warning("MQTT connection lost (%s); retrying in %.0f s", error, delay)
            self._state = "reconnecting"
            await self._sleep(delay)
            delay = min(delay * 2, MAX_RECONNECT_SECONDS)
