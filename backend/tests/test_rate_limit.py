"""The demo fault endpoints are rate limited; the limit itself is a pure, clock-injected class."""

from pathlib import Path

import httpx
import pytest
from backend_support import schema_errors
from fastapi.testclient import TestClient

from machinaedge_backend.app import create_app
from machinaedge_backend.config import ConfigError, Settings
from machinaedge_backend.rate_limit import SlidingWindowLimit


class FakeClock:
    def __init__(self) -> None:
        self.now = 1000.0

    def __call__(self) -> float:
        return self.now


def test_allows_the_limit_then_refuses_until_the_window_has_passed() -> None:
    clock = FakeClock()
    limit = SlidingWindowLimit(2, window=60.0, clock=clock)
    assert limit.try_acquire()
    clock.now += 10
    assert limit.try_acquire()
    assert not limit.try_acquire()
    assert limit.retry_after() == 51  # the first event leaves the window after 50 more seconds
    clock.now += 50.5
    assert limit.try_acquire()  # the first one expired
    assert not limit.try_acquire()


def test_a_refused_attempt_does_not_extend_the_wait() -> None:
    clock = FakeClock()
    limit = SlidingWindowLimit(1, window=60.0, clock=clock)
    assert limit.try_acquire()
    for _ in range(5):
        clock.now += 1
        assert not limit.try_acquire()
    clock.now += 55
    assert limit.try_acquire()  # 60 s after the only recorded event


@pytest.mark.parametrize("limit", [0, -1])
def test_zero_or_less_means_unlimited(limit: int) -> None:
    unlimited = SlidingWindowLimit(limit, clock=FakeClock())
    assert all(unlimited.try_acquire() for _ in range(1000))
    assert unlimited.retry_after() == 0


def _settings(tmp_path: Path, rate: str) -> Settings:
    return Settings.from_env(
        {
            "MACHINAEDGE_DB_PATH": str(tmp_path / "gateway.db"),
            "MACHINAEDGE_FAULT_RATE_PER_MINUTE": rate,
        }
    )


def test_the_endpoints_answer_429_with_the_error_contract_when_the_limit_is_used_up(
    tmp_path: Path,
) -> None:
    def simulator(_request: httpx.Request) -> httpx.Response:
        return httpx.Response(
            200,
            json={
                "machine_id": "machine-01",
                "name": "x",
                "mode": "normal",
                "available_faults": [],
            },
        )

    app = create_app(_settings(tmp_path, "3"), httpx.MockTransport(simulator))
    with TestClient(app) as client:
        body = {"machine_id": "machine-01", "fault": "overheating"}
        assert client.post("/api/simulator/fault", json=body).status_code == 200
        assert (
            client.delete("/api/simulator/fault", params={"machine_id": "machine-01"}).status_code
            == 200
        )
        assert client.post("/api/simulator/fault", json=body).status_code == 200
        refused = client.post("/api/simulator/fault", json=body)
        assert refused.status_code == 429
        assert refused.json()["error"]["code"] == "rate_limited"
        assert schema_errors("error-response", refused.json()) == []
        # Reading is never limited.
        assert client.get("/api/health").status_code == 200


def test_the_setting_is_validated(tmp_path: Path) -> None:
    assert _settings(tmp_path, "").fault_rate_per_minute == 30
    assert _settings(tmp_path, "0").fault_rate_per_minute == 0
    for bad in ("-1", "many"):
        with pytest.raises(ConfigError):
            _settings(tmp_path, bad)
