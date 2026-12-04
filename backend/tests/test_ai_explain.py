"""AI fault explanation (task 14.5, requirement 12) with a fake language model transport."""

import json
from collections.abc import Callable, Iterator
from contextlib import ExitStack
from pathlib import Path
from typing import Any

import httpx
import pytest
from backend_support import GatewayDb, anomaly_doc
from fastapi.testclient import TestClient

from machinaedge_backend.app import create_app
from machinaedge_backend.config import Settings

EVENT_ID = "11111111-1111-4111-8111-111111111111"
MODEL_TEXT = {"summary": "The bearing is likely wearing.", "checks": ["Inspect the bearing."]}


def _gemini_reply(text: str) -> httpx.Response:
    return httpx.Response(200, json={"candidates": [{"content": {"parts": [{"text": text}]}}]})


class FakeModel:
    def __init__(self, handler: Callable[[httpx.Request], httpx.Response] | None = None) -> None:
        self.requests: list[httpx.Request] = []
        self._handler = handler or (lambda _r: _gemini_reply(json.dumps(MODEL_TEXT)))

    def __call__(self, request: httpx.Request) -> httpx.Response:
        self.requests.append(request)
        return self._handler(request)


@pytest.fixture
def database(tmp_path: Path) -> Iterator[GatewayDb]:
    db = GatewayDb(tmp_path / "gateway.db")
    db.add_anomaly(anomaly_doc(offset_ms=0, event_id=EVENT_ID, diagnosis=True))
    yield db
    db.close()


@pytest.fixture
def open_client(database: GatewayDb) -> Iterator[Callable[..., TestClient]]:
    """Builds clients on the shared database and closes them after the test."""
    stack = ExitStack()

    def build(
        model: FakeModel | None, key: str | None = "secret-key", rate: str = "10"
    ) -> TestClient:
        env = {
            "MACHINAEDGE_DB_PATH": str(database.path),
            "MACHINAEDGE_LLM_MODEL": "test-model" if key else "",
            "MACHINAEDGE_LLM_API_KEY": key or "",
            "MACHINAEDGE_AI_RATE_PER_MINUTE": rate,
        }
        transport = None if model is None else httpx.MockTransport(model)
        app = create_app(Settings.from_env(env), llm_transport=transport)
        return stack.enter_context(TestClient(app))

    yield build
    stack.close()


def _explain(client: TestClient, event_id: str = EVENT_ID) -> Any:
    return client.post("/api/ai/explain", json={"event_id": event_id})


def test_ai_answer_is_labelled_and_lists_the_evidence(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    model = FakeModel()
    client = open_client(model)
    body = _explain(client).json()
    assert body["source"] == "ai"
    assert body["model"] == "test-model"
    assert body["summary"] == MODEL_TEXT["summary"]
    assert any("temperature" in line for line in body["evidence"])
    assert "fallback_reason" not in body
    request = model.requests[0]
    assert request.headers["x-goog-api-key"] == "secret-key"
    assert "secret-key" not in str(request.url)
    sent = json.loads(request.content)["contents"][0]["parts"][0]["text"]
    assert json.loads(sent)["evidence"] == body["evidence"]  # the user sees what the model saw


def test_without_a_key_the_answer_is_rule_based(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    client = open_client(None, key=None)
    body = _explain(client).json()
    assert body["source"] == "rule_based"
    assert body["fallback_reason"] == "not_configured"
    assert body["summary"]
    assert body["checks"]


@pytest.mark.parametrize(
    ("handler", "reason"),
    [
        (lambda _r: httpx.Response(503), "unreachable"),
        (lambda _r: httpx.Response(429), "rate_limited"),
        (lambda _r: _gemini_reply("not json"), "bad_response"),
        (lambda _r: _gemini_reply(json.dumps({"summary": ""})), "bad_response"),
        (lambda _r: httpx.Response(200, json={"candidates": []}), "bad_response"),
    ],
)
def test_model_failure_falls_back_with_the_reason(
    database: GatewayDb,
    open_client: Callable[..., TestClient],
    handler: Callable[[httpx.Request], httpx.Response],
    reason: str,
) -> None:
    body = _explain(open_client(FakeModel(handler))).json()
    assert body["source"] == "rule_based"
    assert body["fallback_reason"] == reason


def test_network_error_and_timeout_fall_back(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    def refuse(_r: httpx.Request) -> httpx.Response:
        raise httpx.ConnectError("down")

    def slow(_r: httpx.Request) -> httpx.Response:
        raise httpx.ReadTimeout("slow")

    assert _explain(open_client(FakeModel(refuse))).json()["fallback_reason"] == ("unreachable")
    assert _explain(open_client(FakeModel(slow))).json()["fallback_reason"] == "timeout"


def test_rule_based_text_uses_the_gateway_diagnosis(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    body = _explain(open_client(None, key=None)).json()
    assert body["summary"].startswith("Likely cause: ")
    assert "Advisory" in body["advisory"]


def test_repeat_is_answered_from_the_cache(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    model = FakeModel()
    client = open_client(model)
    assert _explain(client).json() == _explain(client).json()
    assert len(model.requests) == 1


def test_rate_limit_gives_a_rule_based_answer(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    database.add_anomaly(anomaly_doc(offset_ms=1000))
    model = FakeModel()
    client = open_client(model, rate="1")
    other = client.get("/api/anomalies").json()["items"][0]["event_id"]
    assert _explain(client).json()["source"] == "ai"
    limited = _explain(client, other).json()
    assert limited["source"] == "rule_based"
    assert limited["fallback_reason"] == "rate_limited"
    assert len(model.requests) == 1


def test_unknown_event_and_bad_id(
    database: GatewayDb, open_client: Callable[..., TestClient]
) -> None:
    client = open_client(None, key=None)
    missing = _explain(client, "22222222-2222-4222-8222-222222222222")
    assert missing.status_code == 404
    assert missing.json()["error"]["code"] == "unknown_event"
    assert _explain(client, "nope").status_code == 422


def test_missing_database_is_503(tmp_path: Path) -> None:
    env = {"MACHINAEDGE_DB_PATH": str(tmp_path / "none.db")}
    with TestClient(create_app(Settings.from_env(env))) as client:
        assert _explain(client).status_code == 503


def test_one_busy_answer_is_retried_once(
    database: GatewayDb, open_client: Callable[..., TestClient], monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr("machinaedge_backend.explain.RETRY_DELAY_SECONDS", 0)
    answers = iter([httpx.Response(503), _gemini_reply(json.dumps(MODEL_TEXT))])
    model = FakeModel(lambda _r: next(answers))
    body = _explain(open_client(model)).json()
    assert body["source"] == "ai"
    assert len(model.requests) == 2


def test_a_second_busy_answer_gives_up(
    database: GatewayDb, open_client: Callable[..., TestClient], monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr("machinaedge_backend.explain.RETRY_DELAY_SECONDS", 0)
    model = FakeModel(lambda _r: httpx.Response(503))
    body = _explain(open_client(model)).json()
    assert body["fallback_reason"] == "unreachable"
    assert len(model.requests) == 2
