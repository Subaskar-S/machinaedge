"""The Pydantic models must agree with the JSON Schemas (task 10.1).

Every shared example is run through the models, and then mutated documents are checked against both
the JSON Schema and the model: where one accepts, the other must accept too.
"""

import copy
import json
from collections.abc import Iterator
from pathlib import Path
from typing import Any

import pytest
from backend_support import EXAMPLES, schema_errors
from pydantic import ValidationError

from machinaedge_backend.models import (
    AnomalyEvent,
    ConnectivityStatus,
    ErrorResponse,
    Strict,
    TelemetryHistory,
    TelemetryMessage,
    to_wire,
)

MODELS: dict[str, type[Strict]] = {
    "telemetry": TelemetryMessage,
    "anomaly-event": AnomalyEvent,
    "connectivity-status": ConnectivityStatus,
    "telemetry-history": TelemetryHistory,
    "error-response": ErrorResponse,
}
KEEP_NULL = {"telemetry-history": ("next_cursor",)}


def _examples(kind: str) -> list[Path]:
    return [
        path
        for path in sorted((EXAMPLES / kind).glob("*.json"))
        if path.name.split(".")[0] in MODELS
    ]


def _schema_of(path: Path) -> str:
    return path.name.split(".")[0]


def _load(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8"))


def _accepts(schema: str, document: Any) -> bool:
    try:
        MODELS[schema].model_validate_json(json.dumps(document))
    except ValidationError:
        return False
    return True


@pytest.mark.parametrize("example", _examples("valid"), ids=lambda p: p.name)
def test_every_valid_example_is_accepted_and_round_trips_exactly(example: Path) -> None:
    schema = _schema_of(example)
    document = _load(example)
    model = MODELS[schema].model_validate_json(example.read_text(encoding="utf-8"))
    assert to_wire(model, KEEP_NULL.get(schema, ())) == document


@pytest.mark.parametrize("example", _examples("invalid"), ids=lambda p: p.name)
def test_every_invalid_example_is_rejected(example: Path) -> None:
    with pytest.raises(ValidationError):
        MODELS[_schema_of(example)].model_validate_json(example.read_text(encoding="utf-8"))


def _paths(node: Any, prefix: tuple[str | int, ...] = ()) -> Iterator[tuple[str | int, ...]]:
    """Every object key and array index in a document, to mutate one at a time."""
    if isinstance(node, dict):
        for key, value in node.items():
            yield (*prefix, key)
            yield from _paths(value, (*prefix, key))
    elif isinstance(node, list):
        for index, value in enumerate(node):
            yield (*prefix, index)
            yield from _paths(value, (*prefix, index))


def _get(document: Any, path: tuple[str | int, ...]) -> Any:
    for part in path:
        document = document[part]
    return document


def _mutations(document: dict[str, Any]) -> Iterator[tuple[str, dict[str, Any]]]:
    for path in _paths(document):
        parent_path, last = path[:-1], path[-1]
        value = _get(document, path)
        # remove the key (or array item)
        removed = copy.deepcopy(document)
        parent = _get(removed, parent_path)
        if isinstance(parent, dict):
            del parent[last]
            yield f"remove {path}", removed
        # replace the value by something of the wrong type
        for label, wrong in (("string", "x"), ("number", 7), ("null", None), ("list", [])):
            if type(value).__name__ == type(wrong).__name__:
                continue
            replaced = copy.deepcopy(document)
            _set(replaced, path, wrong)
            yield f"{label} at {path}", replaced
        if isinstance(value, dict):  # an unknown field in every object
            extended = copy.deepcopy(document)
            _get(extended, path)["unexpected"] = 1
            yield f"unknown field in {path}", extended
    extended_root = copy.deepcopy(document)
    extended_root["unexpected"] = 1
    yield "unknown top-level field", extended_root


def _set(document: Any, path: tuple[str | int, ...], value: Any) -> None:
    _get(document, path[:-1])[path[-1]] = value


@pytest.mark.parametrize("example", _examples("valid"), ids=lambda p: p.name)
def test_the_models_and_the_json_schemas_agree_on_every_mutation(example: Path) -> None:
    schema = _schema_of(example)
    disagreements: list[str] = []
    checked = 0
    for label, mutated in _mutations(_load(example)):
        checked += 1
        schema_ok = schema_errors(schema, mutated) == []
        model_ok = _accepts(schema, mutated)
        if schema_ok != model_ok:
            disagreements.append(f"{label}: schema accepts={schema_ok} model accepts={model_ok}")
    assert checked > 10
    assert disagreements == []


@pytest.mark.parametrize(
    "timestamp",
    [
        "2026-12-04T10:30:00+00:00",  # offsets are rejected
        "2026-12-04T10:30:00",  # no Z
        "2026-13-04T10:30:00Z",  # no such month
        "2026-02-30T10:30:00Z",  # no such day
        "2026-12-04T10:30:00.1234567Z",  # more than microseconds
    ],
)
def test_timestamps_must_be_real_utc_times_ending_in_z(timestamp: str) -> None:
    document = _load(EXAMPLES / "valid" / "telemetry.normal.json")
    document["timestamp"] = timestamp
    assert not _accepts("telemetry", document)
    assert (
        schema_errors("telemetry", document) != [] or "-13-" in timestamp or "-02-30" in timestamp
    )


def test_a_non_finite_reading_is_rejected() -> None:
    text = (EXAMPLES / "valid" / "telemetry.normal.json").read_text(encoding="utf-8")
    broken = text.replace('"value": 65.2', '"value": NaN', 1)
    assert broken != text
    with pytest.raises(ValidationError):
        TelemetryMessage.model_validate_json(broken)


def test_a_boolean_is_not_a_number() -> None:
    document = _load(EXAMPLES / "valid" / "telemetry.normal.json")
    document["metrics"]["temperature"]["value"] = True
    assert not _accepts("telemetry", document)
