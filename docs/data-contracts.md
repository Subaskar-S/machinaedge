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
