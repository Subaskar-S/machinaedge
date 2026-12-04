# Data contracts

JSON Schema (draft 2020-12) in `contracts/schemas/` is the single source of truth. Valid and
invalid examples live in `contracts/examples/`. Every language checks the same examples.

| Contract | File | Used by |
|---|---|---|
| Shared definitions | `common.v1.schema.json` | all |
| Telemetry message | `telemetry.v1.schema.json` | MQTT, history API, WebSocket |
| Anomaly event | `anomaly-event.v1.schema.json` | MQTT, anomalies API |
| Connectivity status | `connectivity-status.v1.schema.json` | MQTT (retained), status API |
| Telemetry history response | `telemetry-history.v1.schema.json` | `GET /api/telemetry/history` |
| Machine config | `machine-config.v1.schema.json` | gateway config files, register-mapping approval |
| Error response | `error-response.v1.schema.json` | every non-2xx API response |

## Conventions

- `schema_version` is `"major.minor"`. Add optional fields in a minor bump. Anything else is a new
  major with a new schema file. Consumers reject unknown major versions.
- Timestamps: UTC ISO 8601 with `Z` (`2026-12-04T10:30:00.250Z`), up to microsecond precision.
- Units on the wire: celsius, mm/s, bar, rpm, ampere, volt.
- Severity: `warning` < `high` < `critical`.
- Unknown fields are rejected (`additionalProperties: false`).

## MQTT topics

| Topic | Payload | QoS | Retained |
|---|---|---|---|
| `machinaedge/{machine_id}/telemetry` | telemetry | 1 | no |
| `machinaedge/{machine_id}/anomaly` | anomaly-event | 1 | no |
| `machinaedge/{gateway_id}/status` | connectivity-status | 1 | yes |

QoS 1 is at-least-once, so subscribers must de-duplicate on `message_id` / `event_id`.

## Validation across languages

| Language | Mechanism |
|---|---|
| Python | `jsonschema` in contract tests. Pydantic models in the backend must accept every valid example and reject every invalid one. |
| TypeScript | Zod schemas in `contracts/ts`. Tests assert Zod and Ajv agree on every example. |
| C++ | Gateway serializes with nlohmann/json. A unit test parses `contracts/examples/valid/*.json` and checks required fields (added with the gateway). |

## Deliberate decisions

- `metrics` is an object keyed by metric name, not an array, so consumers cannot receive duplicates.
- Failed reads produce no sample. Out-of-range values get `quality: "suspect"`.
- `message_id` and `sequence` exist for de-duplication and gap detection in the outbox flow.
- `provenance` on machine configs makes AI-proposed mappings unusable until `approved_by` and
  `approved_at` are present.

## Backend API (OpenAPI is the contract for these)

The history page and the error body have JSON Schemas above. The other responses (machines, latest,
anomalies, status, simulator control) are described by the OpenAPI document at `/openapi.json`.

- Optional fields are left out, never `null`. The one exception is `next_cursor`, which is required
  and `null` on the last page.
- Query timestamps must be UTC and end in `Z`. Offsets and local times are rejected (422
  `invalid_timestamp`), because stored timestamps are compared as text.
- Error codes are stable: `invalid_request`, `invalid_timestamp`, `invalid_time_range`,
  `invalid_cursor`, `unknown_machine`, `database_unavailable` (503), `simulator_unavailable` (502), `rate_limited` (429, the demo fault endpoints only),
  `simulator_error` (502), `unknown_event` (404, `POST /api/ai/explain`), `not_found`, `method_not_allowed`, `internal_error`. Every error carries a
  `request_id`, also sent as the `X-Request-ID` header.

### WebSocket frames (`/ws/telemetry`)

Every frame is `{"schema_version": "1.0", "type": "telemetry" | "anomaly" | "status", "data": ...}`
where `data` is a `telemetry.v1`, `anomaly-event.v1` or `connectivity-status.v1` document. A new
client receives the latest sample of each machine, then the gateway status, then live frames. A frame
can arrive twice (QoS 1 redelivery or snapshot overlap): de-duplicate on `message_id` / `event_id`.
A client that cannot keep up is closed with code 1013.
