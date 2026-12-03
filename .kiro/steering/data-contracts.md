---
inclusion: fileMatch
fileMatchPattern: "{contracts/**,edge/**,backend/**,dashboard/**,simulator/**}"
---

# Data contracts and Modbus conventions

Source of truth: JSON Schema files in `contracts/schemas/` (draft 2020-12, `schema_version` "1.0").
Examples in `contracts/examples/`. Details: #[[file:docs/modbus-conventions.md]] and
#[[file:docs/data-contracts.md]].

## Rules

- Change a contract by editing the schema and its examples first, then the code. Breaking change
  means a new `v2` schema file and a new major `schema_version`.
- Timestamps: UTC ISO 8601 with `Z` suffix (`2026-12-04T10:30:00.250Z`). No local time, no offsets.
- Units on the wire: celsius, mm/s, bar, rpm, ampere, volt. Convert at the gateway, never later.
- Identifiers (`machine_id`, `gateway_id`): `^[a-z0-9][a-z0-9-]{1,62}$`.
- MQTT topics: `machinaedge/{machine_id}/telemetry`, `machinaedge/{machine_id}/anomaly`,
  `machinaedge/{gateway_id}/status`. Telemetry and anomalies use QoS 1.
- Errors from the API use `error-response.v1`.

## Modbus

- Config addresses declare their convention (`pdu` or `modicon_4xxxx`). Never assume a manual's
  `40001` equals PDU address 40001. `modicon_4xxxx` 40001 is PDU 0.
- The gateway reads function codes 3 and 4 only and never writes.
- Scaling: `engineering = raw * scale + offset`. 32-bit types honour `word_order`.
- A failed read produces no telemetry sample. Out-of-range values are stored with quality
  `suspect` and excluded from anomaly baselines.
