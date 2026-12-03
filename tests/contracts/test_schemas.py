"""Contract tests: every example must behave as its directory says, against the JSON Schemas."""

import json
from pathlib import Path
from typing import Any

import pytest
from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_DIR = ROOT / "contracts" / "schemas"
VALID_DIR = ROOT / "contracts" / "examples" / "valid"
INVALID_DIR = ROOT / "contracts" / "examples" / "invalid"


def _load(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8"))


def _registry() -> Registry:
    registry: Registry = Registry()
    for path in sorted(SCHEMA_DIR.glob("*.schema.json")):
        contents = _load(path)
        registry = registry.with_resource(
            contents["$id"], Resource.from_contents(contents, default_specification=DRAFT202012)
        )
    return registry


def _validator_for(example: Path) -> Draft202012Validator:
    name = example.name.split(".")[0]
    schema = _load(SCHEMA_DIR / f"{name}.v1.schema.json")
    return Draft202012Validator(schema, registry=_registry(), format_checker=FormatChecker())


SCHEMAS = sorted(SCHEMA_DIR.glob("*.schema.json"))
VALID = sorted(VALID_DIR.glob("*.json"))
INVALID = sorted(INVALID_DIR.glob("*.json"))


@pytest.mark.parametrize("schema_path", SCHEMAS, ids=lambda p: p.name)
def test_schema_is_valid_draft_2020_12(schema_path: Path) -> None:
    Draft202012Validator.check_schema(_load(schema_path))


@pytest.mark.parametrize("schema_path", SCHEMAS, ids=lambda p: p.name)
def test_schema_id_matches_file_name(schema_path: Path) -> None:
    assert _load(schema_path)["$id"].rsplit("/", 1)[-1] == schema_path.name


@pytest.mark.parametrize("example", VALID, ids=lambda p: p.name)
def test_valid_example_is_accepted(example: Path) -> None:
    errors = [e.message for e in _validator_for(example).iter_errors(_load(example))]
    assert errors == []


@pytest.mark.parametrize("example", INVALID, ids=lambda p: p.name)
def test_invalid_example_is_rejected(example: Path) -> None:
    assert not _validator_for(example).is_valid(_load(example))


EXPECTED_REASON = {
    "anomaly-event.diagnosis-without-evidence.json": "should be non-empty",
    "anomaly-event.threshold-without-limit.json": "'threshold' is a required property",
    "connectivity-status.bad-state.json": "'online' is not one of",
    "error-response.missing-code.json": "'code' is a required property",
    "machine-config.ai-unapproved.json": "'approved_by' is a required property",
    "machine-config.missing-core-metric.json": "does not contain items matching",
    "machine-config.modicon-address-out-of-range.json": "is not valid under any of",
    "machine-config.modicon-input-registers.json": "3 was expected",
    "machine-config.pdu-address-too-large.json": "is greater than the maximum of 65535",
    "machine-config.single-condition-rule.json": "is too short",
    "machine-config.unit-mismatch.json": "'celsius' was expected",
    "machine-config.write-function-code.json": "6 is not one of [3, 4]",
    "machine-config.zero-scale.json": "should not be valid under",
    "telemetry.missing-metric.json": "'motor_speed' is a required property",
    "telemetry.offset-timestamp.json": "does not match",
    "telemetry.unknown-field.json": "Additional properties are not allowed",
    "telemetry.wrong-unit.json": "'celsius' was expected",
}


def test_every_invalid_example_declares_its_expected_reason() -> None:
    assert {p.name for p in INVALID} == set(EXPECTED_REASON)


@pytest.mark.parametrize("example", INVALID, ids=lambda p: p.name)
def test_invalid_example_fails_for_the_intended_reason(example: Path) -> None:
    messages = [e.message for e in _validator_for(example).iter_errors(_load(example))]
    assert any(EXPECTED_REASON[example.name] in m for m in messages), messages


CONFIG_DIR = ROOT / "config" / "machines"
SHIPPED_CONFIGS = sorted(CONFIG_DIR.glob("*.json"))


def test_shipped_machine_configs_exist() -> None:
    assert len(SHIPPED_CONFIGS) >= 2


@pytest.mark.parametrize("config", SHIPPED_CONFIGS, ids=lambda p: p.name)
def test_shipped_machine_config_matches_schema(config: Path) -> None:
    schema = _load(SCHEMA_DIR / "machine-config.v1.schema.json")
    validator = Draft202012Validator(schema, registry=_registry(), format_checker=FormatChecker())
    assert [e.message for e in validator.iter_errors(_load(config))] == []


def test_every_schema_has_a_valid_example() -> None:
    covered = {p.name.split(".")[0] for p in VALID}
    wanted = {p.name.split(".")[0] for p in SCHEMAS if not p.name.startswith("common.")}
    assert wanted <= covered
