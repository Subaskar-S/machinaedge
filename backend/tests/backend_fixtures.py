"""Fixtures: a gateway-shaped database and the backend application on top of it."""

import json
from collections.abc import Callable, Iterator
from datetime import datetime
from pathlib import Path
from typing import Any

import httpx
import pytest
from backend_support import GatewayDb
from fastapi.testclient import TestClient

from machinaedge_backend.app import Runtime, create_app
from machinaedge_backend.config import Settings
from machinaedge_backend.ingest import Outcome


def make_settings(database: Path) -> Settings:
    return Settings.from_env(
        {
            "MACHINAEDGE_DB_PATH": str(database),
            "MACHINAEDGE_SIMULATOR_CONTROL_URL": "http://simulator.test:5021",
            "MACHINAEDGE_CORS_ORIGINS": "http://localhost:3000",
        }
    )


@pytest.fixture
def gateway_db(tmp_path: Path) -> Iterator[GatewayDb]:
    database = GatewayDb(tmp_path / "gateway.db")
    yield database
    database.close()


@pytest.fixture
def make_client(tmp_path: Path) -> Iterator[Callable[..., TestClient]]:
    """Build clients lazily so a test can fill the database first. All are closed afterwards."""
    clients: list[TestClient] = []

    def build(
        database: Path | None = None, simulator: httpx.AsyncBaseTransport | None = None
    ) -> TestClient:
        app = create_app(make_settings(database or tmp_path / "gateway.db"), simulator)
        client = TestClient(app)
        client.__enter__()
        clients.append(client)
        return client

    yield build
    for client in clients:
        client.__exit__(None, None, None)


def runtime_of(client: TestClient) -> Runtime:
    runtime: Runtime = client.app.state.runtime  # type: ignore[attr-defined]
    return runtime


def feed(
    client: TestClient, topic: str, document: dict[str, Any], received_at: datetime | None = None
) -> Outcome:
    """Deliver a message to the backend as if it had arrived from the broker, on its event loop."""
    runtime = runtime_of(client)
    payload = json.dumps(document).encode()

    async def deliver() -> Outcome:
        return runtime.ingestor.handle(topic, payload, received_at)

    assert client.portal is not None
    return client.portal.call(deliver)
