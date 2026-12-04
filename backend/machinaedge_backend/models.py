"""Pydantic models for every payload the backend reads or writes.

The messages that come from the gateway (telemetry, anomaly event, connectivity status), the
history page and the error body mirror the JSON Schemas in ``contracts/schemas`` exactly: unknown
fields are rejected, types are strict, timestamps must end in ``Z``.
``backend/tests/test_contract_models.py`` runs every example under ``contracts/examples``
through these models to keep them from drifting.

The remaining models (machines, status, anomalies list, simulator control) belong to the backend
API only. Their contract is the OpenAPI document served at ``/openapi.json``.
"""

from datetime import datetime
from typing import Annotated, Any, ClassVar, Final, Literal, Self

from pydantic import (
    AfterValidator,
    BaseModel,
    ConfigDict,
    Field,
    StringConstraints,
    model_validator,
)

SCHEMA_VERSION: Final = "1.0"

IDENTIFIER_PATTERN = r"^[a-z0-9][a-z0-9-]{1,62}$"
UUID_PATTERN = r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"
TIMESTAMP_PATTERN = r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d{1,6})?Z$"
RULE_ID_PATTERN = r"^[a-z][a-z0-9_]{1,63}$"
ERROR_CODE_PATTERN = r"^[a-z][a-z0-9_]{1,63}$"

MAX_MESSAGE_LENGTH = 500
MAX_CAUSE_LENGTH = 200
MAX_INSPECTION_LENGTH = 300


def _real_timestamp(value: str) -> str:
    """The pattern allows 99 as a month; reject dates that do not exist."""
    datetime.fromisoformat(value)  # raises ValueError for impossible dates
    return value


Identifier = Annotated[str, StringConstraints(pattern=IDENTIFIER_PATTERN)]
Uuid = Annotated[str, StringConstraints(pattern=UUID_PATTERN)]
TimestampUtc = Annotated[
    str, StringConstraints(pattern=TIMESTAMP_PATTERN), AfterValidator(_real_timestamp)
]
Number = Annotated[float, Field(allow_inf_nan=False)]
NonNegativeInt = Annotated[int, Field(ge=0)]

MetricName = Literal["temperature", "vibration", "pressure", "motor_speed", "current", "voltage"]
Unit = Literal["celsius", "mm/s", "bar", "rpm", "ampere", "volt"]
Severity = Literal["warning", "high", "critical"]
Quality = Literal["good", "suspect"]
AnomalyKind = Literal[
    "threshold_high", "threshold_low", "statistical_outlier", "stale_data", "communication_loss"
]
LinkState = Literal["connected", "degraded", "disconnected"]
MqttState = Literal["connected", "reconnecting", "disconnected"]
StorageState = Literal["ok", "degraded", "failed"]


class Strict(BaseModel):
    """Base of the contract models: strict types, no unknown fields, immutable.

    An optional field must be absent, never ``null`` (the schemas give it a type, not ``null``).
    The few fields that are required and nullable are named in `nullable`.
    """

    model_config = ConfigDict(strict=True, extra="forbid", frozen=True)
    nullable: ClassVar[frozenset[str]] = frozenset()

    @model_validator(mode="before")
    @classmethod
    def _reject_explicit_null(cls, data: Any) -> Any:
        if isinstance(data, dict):
            for key, value in data.items():
                if value is None and key not in cls.nullable:
                    raise ValueError(f"'{key}' must be left out rather than set to null")
        return data


class ApiModel(BaseModel):
    """Base of the backend-only models, which code builds (so `None` is a normal value)."""

    model_config = ConfigDict(strict=True, extra="forbid", frozen=True)


def to_wire(model: BaseModel, keep_null: tuple[str, ...] = ()) -> dict[str, Any]:
    """The JSON the contracts describe: optional fields that are absent are left out, not null.

    A schema such as telemetry.v1 forbids ``"current": null``. Only fields that the schema
    declares nullable and required (``next_cursor``) are named in `keep_null` and written as null.
    """
    wire: dict[str, Any] = model.model_dump(mode="json", by_alias=True, exclude_none=True)
    for name in keep_null:
        wire.setdefault(name, None)
    return wire


# ------------------------------------------------------------------ telemetry.v1


class _Reading(Strict):
    value: Number
    quality: Quality


class CelsiusReading(_Reading):
    unit: Literal["celsius"]


class MmPerSecondReading(_Reading):
    unit: Literal["mm/s"]


class BarReading(_Reading):
    unit: Literal["bar"]


class RpmReading(_Reading):
    unit: Literal["rpm"]


class AmpereReading(_Reading):
    unit: Literal["ampere"]


class VoltReading(_Reading):
    unit: Literal["volt"]


class Metrics(Strict):
    temperature: CelsiusReading
    vibration: MmPerSecondReading
    pressure: BarReading
    motor_speed: RpmReading
    current: AmpereReading | None = None
    voltage: VoltReading | None = None


class TelemetryMessage(Strict):
    schema_version: Literal["1.0"]
    message_id: Uuid
    gateway_id: Identifier
    machine_id: Identifier
    sequence: NonNegativeInt
    timestamp: TimestampUtc
    metrics: Metrics


# ------------------------------------------------------------------ anomaly-event.v1


class Diagnosis(Strict):
    rule_id: Annotated[str, StringConstraints(pattern=RULE_ID_PATTERN)]
    likely_cause: Annotated[str, StringConstraints(min_length=1, max_length=MAX_CAUSE_LENGTH)]
    recommended_inspection: Annotated[
        str, StringConstraints(min_length=1, max_length=MAX_INSPECTION_LENGTH)
    ]
    evidence: Annotated[list[Annotated[str, StringConstraints(min_length=1)]], Field(min_length=1)]


class AnomalyEvent(Strict):
    schema_version: Literal["1.0"]
    event_id: Uuid
    gateway_id: Identifier
    machine_id: Identifier
    timestamp: TimestampUtc
    kind: AnomalyKind
    severity: Severity
    metric: MetricName | None = None
    value: Number | None = None
    unit: Unit | None = None
    threshold: Number | None = None
    baseline_mean: Number | None = None
    baseline_stddev: Annotated[float, Field(ge=0, allow_inf_nan=False)] | None = None
    z_score: Number | None = None
    message: Annotated[str, StringConstraints(min_length=1, max_length=MAX_MESSAGE_LENGTH)]
    resolved_at: TimestampUtc | None = None
    diagnosis: Diagnosis | None = None

    @model_validator(mode="after")
    def _fields_required_by_kind(self) -> Self:
        if self.kind in ("threshold_high", "threshold_low", "statistical_outlier") and (
            self.metric is None or self.value is None or self.unit is None
        ):
            raise ValueError(f"{self.kind} events need metric, value and unit")
        if self.kind in ("threshold_high", "threshold_low") and self.threshold is None:
            raise ValueError(f"{self.kind} events need the threshold that was crossed")
        return self


# ------------------------------------------------------------------ connectivity-status.v1


class MachineLink(Strict):
    machine_id: Identifier
    state: LinkState
    last_success_at: TimestampUtc | None = None
    consecutive_failures: NonNegativeInt


class MqttStatus(Strict):
    state: MqttState
    outbox_pending: NonNegativeInt
    last_connected_at: TimestampUtc | None = None


class StorageStatus(Strict):
    state: StorageState
    telemetry_rows: NonNegativeInt | None = None


class ConnectivityStatus(Strict):
    schema_version: Literal["1.0"]
    gateway_id: Identifier
    timestamp: TimestampUtc
    machine_links: list[MachineLink]
    mqtt: MqttStatus
    storage: StorageStatus


# ------------------------------------------------------------------ telemetry-history.v1


class TelemetryHistory(Strict):
    model_config = ConfigDict(
        strict=True, extra="forbid", frozen=True, populate_by_name=True, serialize_by_alias=True
    )

    schema_version: Literal["1.0"]
    machine_id: Identifier
    from_: Annotated[TimestampUtc, Field(alias="from")]
    to: TimestampUtc
    count: NonNegativeInt
    items: list[TelemetryMessage]
    next_cursor: str | None
    nullable: ClassVar[frozenset[str]] = frozenset({"next_cursor"})


# ------------------------------------------------------------------ error-response.v1


class ErrorDetail(Strict):
    field: str
    issue: str


class ErrorBody(Strict):
    code: Annotated[str, StringConstraints(pattern=ERROR_CODE_PATTERN)]
    message: Annotated[str, StringConstraints(min_length=1)]
    request_id: str | None = None
    details: list[ErrorDetail] | None = None


class ErrorResponse(Strict):
    schema_version: Literal["1.0"]
    error: ErrorBody


# ------------------------------------------------------------------ backend API only

GatewayPresence = Literal["online", "offline", "unknown"]
KnownLinkState = Literal["connected", "degraded", "disconnected", "unknown"]
ServiceState = Literal["ok", "unavailable"]


class HealthResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    status: Literal["ok"] = "ok"
    time: TimestampUtc


class MachineSummary(ApiModel):
    machine_id: Identifier
    gateway_id: Identifier | None = None
    last_seen: TimestampUtc | None = None
    sample_count: NonNegativeInt
    link_state: KnownLinkState


class MachinesResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    items: list[MachineSummary]


class LatestResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    items: list[TelemetryMessage]


class AnomaliesResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    count: NonNegativeInt
    items: list[AnomalyEvent]


class DatabaseStatus(ApiModel):
    state: ServiceState
    telemetry_rows: NonNegativeInt | None = None
    #: Stored on the gateway and not yet acknowledged by the broker. Read from the database, so it
    #: is still true while the broker is down and the gateway cannot report it.
    outbox_pending: NonNegativeInt | None = None
    last_telemetry_at: TimestampUtc | None = None


class BackendMqttStatus(ApiModel):
    state: MqttState
    last_message_at: TimestampUtc | None = None


class GatewayPresenceStatus(ApiModel):
    """What the backend knows about the gateway from its retained status message."""

    state: GatewayPresence
    age_seconds: float | None = None
    status: ConnectivityStatus | None = None


class StatusResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    timestamp: TimestampUtc
    backend: Literal["ok"] = "ok"
    database: DatabaseStatus
    mqtt: BackendMqttStatus
    gateway: GatewayPresenceStatus


FAULT_NAME_PATTERN = r"^[a-z][a-z0-9_]{1,63}$"
MAX_RAMP_SECONDS = 300.0


class FaultRequest(ApiModel):
    machine_id: Identifier
    fault: Annotated[str, StringConstraints(pattern=FAULT_NAME_PATTERN)]
    ramp_seconds: Annotated[float, Field(ge=0, le=MAX_RAMP_SECONDS, allow_inf_nan=False)] | None = (
        None
    )


class ExplainRequest(ApiModel):
    event_id: Uuid


class SimulatorMachine(ApiModel):
    machine_id: Identifier
    name: str
    mode: str
    available_faults: list[str]


class SimulatorMachinesResponse(ApiModel):
    schema_version: Literal["1.0"] = SCHEMA_VERSION
    items: list[SimulatorMachine]
