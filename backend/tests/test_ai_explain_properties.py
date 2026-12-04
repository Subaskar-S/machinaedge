"""Property P11 and P12: the explanation is always labelled truthfully and never fails.

P11: for any anomaly and any text the language model returns (valid, malformed, hostile), the
     backend answers with an explanation that is either `ai` (only when the model's answer passed
     validation) or `rule_based` with a reason. It never raises, and its text is never empty.
P12: what the model is sent is exactly the evidence the user is shown, and never contains the key.
"""

import asyncio
import json
from typing import Any

import httpx
from backend_support import stamp
from hypothesis import HealthCheck, given, settings
from hypothesis import strategies as st

from machinaedge_backend.explain import (
    ADVISORY_NOTICE,
    MAX_CHECK_LENGTH,
    MAX_CHECKS,
    MAX_SUMMARY_LENGTH,
    Explainer,
    Explanation,
    GeminiClient,
    build_evidence,
)
from machinaedge_backend.models import AnomalyEvent

KEY = "k-secret-0123456789"
METRICS = {
    "temperature": "celsius",
    "vibration": "mm/s",
    "pressure": "bar",
    "motor_speed": "rpm",
    "current": "ampere",
    "voltage": "volt",
}
SEVERITIES = ["warning", "high", "critical"]
TEXT = st.text(alphabet=st.characters(blacklist_categories=("Cs", "Cc")), min_size=1, max_size=120)
NUMBER = st.floats(min_value=-1e6, max_value=1e6, allow_nan=False, allow_infinity=False)


@st.composite
def anomalies(draw: st.DrawFn, index: int = 0) -> AnomalyEvent:
    kind = draw(
        st.sampled_from(
            [
                "threshold_high",
                "threshold_low",
                "statistical_outlier",
                "stale_data",
                "communication_loss",
            ]
        )
    )
    document: dict[str, Any] = {
        "schema_version": "1.0",
        "event_id": f"{draw(st.integers(0, 2**32 - 1)):08x}-0000-4000-8000-{index:012x}",
        "gateway_id": "gateway-01",
        "machine_id": draw(st.sampled_from(["machine-01", "legacy-press-02"])),
        "timestamp": stamp(draw(st.integers(0, 3_600_000))),
        "kind": kind,
        "severity": draw(st.sampled_from(SEVERITIES)),
        "message": draw(TEXT),
    }
    if kind in ("threshold_high", "threshold_low", "statistical_outlier"):
        metric = draw(st.sampled_from(sorted(METRICS)))
        document.update(metric=metric, unit=METRICS[metric], value=draw(NUMBER))
        if kind != "statistical_outlier":
            document["threshold"] = draw(NUMBER)
        else:
            document.update(z_score=draw(NUMBER), baseline_mean=draw(NUMBER))
    if draw(st.booleans()):
        document["diagnosis"] = {
            "rule_id": "overheating",
            "likely_cause": draw(TEXT)[:200],
            "recommended_inspection": draw(TEXT)[:300],
            "evidence": draw(st.lists(TEXT, min_size=1, max_size=3)),
        }
    return AnomalyEvent.model_validate(document)


VALID_ANSWER = st.fixed_dictionaries({"summary": TEXT, "checks": st.lists(TEXT, max_size=4)}).map(
    json.dumps
)
MODEL_TEXT = st.one_of(
    VALID_ANSWER,
    st.text(max_size=200),  # anything at all
    st.just("{}"),
    st.just('{"summary": 5}'),
    st.just("[]"),
    st.just('{"summary": "' + "x" * 5000 + '"}'),  # longer than allowed
)
BODIES = st.one_of(
    MODEL_TEXT.map(
        lambda text: httpx.Response(
            200, json={"candidates": [{"content": {"parts": [{"text": text}]}}]}
        )
    ),
    st.sampled_from([400, 401, 403, 404, 429, 500, 503]).map(lambda code: httpx.Response(code)),
    st.just(httpx.Response(200, content=b"<html>not json</html>")),
    st.just(httpx.Response(200, json={"candidates": []})),
)


def _run(
    event: AnomalyEvent, earlier: list[AnomalyEvent], response: httpx.Response
) -> tuple[Explanation, list[httpx.Request]]:
    seen: list[httpx.Request] = []

    def handler(request: httpx.Request) -> httpx.Response:
        seen.append(request)
        return response

    async def go() -> Explanation:
        client = GeminiClient("m", KEY, 5, httpx.MockTransport(handler))
        explainer = Explainer(client, lambda: True)
        try:
            return await explainer.explain(event, earlier)
        finally:
            await explainer.close()

    return asyncio.run(go()), seen


@given(event=anomalies(), earlier=st.lists(anomalies(index=1), max_size=8), response=BODIES)
@settings(max_examples=150, deadline=None, suppress_health_check=[HealthCheck.too_slow])
def test_p11_the_label_is_truthful_and_the_answer_never_fails(
    event: AnomalyEvent, earlier: list[AnomalyEvent], response: httpx.Response
) -> None:
    result, _ = _run(event, earlier, response)
    assert result.event_id == event.event_id
    assert result.summary.strip()
    assert result.evidence
    assert result.advisory == ADVISORY_NOTICE
    if result.source == "ai":
        assert result.model == "m"
        assert result.fallback_reason is None
        assert len(result.summary) <= MAX_SUMMARY_LENGTH
        assert len(result.checks) <= MAX_CHECKS
        assert all(0 < len(check) <= MAX_CHECK_LENGTH for check in result.checks)
    else:
        assert result.model is None
        assert result.fallback_reason in {"unreachable", "bad_response", "rate_limited"}
        assert result.checks  # rule-based text always says what to look at


@given(event=anomalies(), earlier=st.lists(anomalies(index=1), max_size=8), text=VALID_ANSWER)
@settings(max_examples=100, deadline=None, suppress_health_check=[HealthCheck.too_slow])
def test_p12_the_user_sees_exactly_what_the_model_saw_and_never_the_key(
    event: AnomalyEvent, earlier: list[AnomalyEvent], text: str
) -> None:
    response = httpx.Response(200, json={"candidates": [{"content": {"parts": [{"text": text}]}}]})
    result, seen = _run(event, earlier, response)
    assert len(seen) == 1
    sent = seen[0]
    assert KEY not in str(sent.url)
    assert KEY not in sent.content.decode()
    prompt = json.loads(json.loads(sent.content)["contents"][0]["parts"][0]["text"])
    assert prompt["evidence"] == result.evidence == build_evidence(event, earlier)
