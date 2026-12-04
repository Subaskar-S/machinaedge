# Design: MachinaEdge platform

Reference documents: `docs/architecture.md`, `docs/modbus-conventions.md`, `docs/data-contracts.md`,
`docs/adr/0001-engineering-standards.md`.

## Overview

```
simulator --Modbus:5020--> gateway --> SQLite (WAL, gateway is sole writer)
                              |  \
                              |   +--> outbox --> MQTT:1883 --> backend --> WebSocket --> dashboard
                              |                                    |
                              +----------------------------------- +--> REST (read-only SQLite)
```

Build order follows risk: simulator, codec, polling, storage, anomaly detection, MQTT outbox, backend,
dashboard, replay, AI features, Compose integration.

## Gateway modules (edge/)

| Module | Responsibility | Depends on (injected) |
|---|---|---|
| `register_codec` | Pure functions: raw words to engineering value and back, address conversion | none |
| `config_loader` | Parse and validate machine config JSON, resolve address convention, enforce approval rule | filesystem |
| `modbus_client` | libmodbus wrapper behind `IModbusTransport` with timeouts | transport |
| `poller` | Per machine loop: read, decode, build sample, backoff on failure | `IModbusTransport`, clock |
| `anomaly_detector` | Threshold and rolling z-score (Welford over a window), excursion de-bouncing | clock |
| `storage` | SQLite schema, transactional write of sample, anomalies, outbox | sqlite3 |
| `mqtt_publisher` | libmosquitto client behind `IMessageSink`, built-in reconnect backoff | broker |
| `outbox_dispatcher` | Drain outbox oldest first, mark sent on ack | `IMessageSink`, storage |
| `status_reporter` | Build and publish connectivity status | all of the above |
| `gateway` | Wiring, threads, graceful shutdown | everything |

Interfaces (`IModbusTransport`, `IMessageSink`, `IClock`) exist only where a unit test needs a fake. No other abstraction layers.

Threads: one poller thread per machine, one dispatcher thread, one status thread. Storage serialises writes with a mutex. Shutdown by `std::stop_token`.

## Data model (SQLite, written only by the gateway)

```sql
CREATE TABLE telemetry (
  id INTEGER PRIMARY KEY,
  message_id TEXT NOT NULL UNIQUE,
  gateway_id TEXT NOT NULL,
  machine_id TEXT NOT NULL,
  sequence INTEGER NOT NULL,
  ts_utc TEXT NOT NULL,                 -- ISO 8601 UTC with Z
  payload_json TEXT NOT NULL,           -- telemetry.v1 document
  UNIQUE (gateway_id, machine_id, sequence)
);
CREATE INDEX idx_telemetry_machine_ts ON telemetry (machine_id, ts_utc);

CREATE TABLE anomalies (
  id INTEGER PRIMARY KEY,
  event_id TEXT NOT NULL UNIQUE,
  machine_id TEXT NOT NULL,
  ts_utc TEXT NOT NULL,
  severity TEXT NOT NULL,
  payload_json TEXT NOT NULL            -- anomaly-event.v1 document
);
CREATE INDEX idx_anomalies_machine_ts ON anomalies (machine_id, ts_utc);

CREATE TABLE outbox (
  id INTEGER PRIMARY KEY,               -- delivery order
  message_id TEXT NOT NULL UNIQUE,
  topic TEXT NOT NULL,
  payload_json TEXT NOT NULL,
  created_utc TEXT NOT NULL,
  sent_utc TEXT                         -- NULL until broker acknowledged
);
CREATE INDEX idx_outbox_pending ON outbox (id) WHERE sent_utc IS NULL;
```

Retention: sent outbox rows older than 24 hours are deleted. Telemetry is kept (demo scale).
Readers open the file with `mode=ro`. The named Docker volume avoids macOS bind-mount WAL problems.

## Offline-first algorithm

1. Poller produces a sample. Detector evaluates it and may produce anomalies.
2. `storage.commit(sample, anomalies)` writes telemetry, anomalies and one outbox row per message in one transaction.
3. Dispatcher loop: select oldest unsent row, publish QoS 1, wait for acknowledgement within a timeout, then set `sent_utc`. On failure back off 0.5 s doubling to 30 s.
4. A crash after publish and before the ack is recorded re-publishes the row. Consumers de-duplicate on `message_id`.

## Anomaly detection

- Thresholds from config: crossing `critical_*` gives severity `critical`, `warning_*` gives `warning`. A statistical outlier is `high`.
- Rolling window of `window_size` good samples per metric, mean and variance maintained incrementally. Warm-up: no z-score events until the window is full.
- Excursion de-bouncing: one event when a metric enters a severity level, a new event only on escalation or after returning to normal.
- Detection is a pure function of (config, previous state, sample, time).

## Backend (FastAPI)

- Subscribes to `machinaedge/+/telemetry`, `machinaedge/+/anomaly`, `machinaedge/+/status`. Validates with Pydantic models generated or hand-checked against the JSON Schemas. Invalid messages are logged and dropped.
- Reads history from SQLite read-only. Live fan-out through an in-process broadcaster to WebSocket clients.
- Cursor pagination: opaque base64 of `(ts_utc, id)`; strictly ascending.
- Simulator fault control is proxied through `POST /api/simulator/fault` and `DELETE /api/simulator/fault` to the simulator control port.
- AI endpoints live in `ai/` and are optional: `POST /api/ai/register-proposals`, `POST /api/ai/register-proposals/{id}/approve`, `POST /api/ai/explain`.

## Dashboard (Next.js, TypeScript, Tailwind, shadcn/ui, Recharts)

Pages: Overview (cards, live chart, alerts, connectivity), Replay (range picker, slider, play), Mapping review (AI proposal, validation issues, approve). All network payloads are parsed with the Zod schemas from `contracts/ts`.

## Error handling

| Failure | Behaviour |
|---|---|
| Machine unreachable | Backoff, `degraded` then `disconnected`, `communication_loss` event, other machines unaffected |
| Broker down | Samples keep flowing into SQLite and outbox, status shows `reconnecting` and backlog |
| SQLite write fails | Storage `failed` in status, polling continues, error logged, retried next cycle |
| Invalid config | That machine is not polled, error logged with schema path |
| LLM unavailable | AI endpoints return `503 ai_unavailable`, monitoring unaffected |

## Correctness properties (candidates for property-based tests)

| ID | Property | Validates |
|---|---|---|
| P1 | For any valid raw words, data type, byte order, word order, scale and offset, `encode(decode(raw)) == raw` (integer types exactly, float32 bit-exact) | R2.2 |
| P2 | For any 5 or 6 digit Modicon reference in range, `to_pdu(ref) + base == ref`, and out-of-range references are rejected | R3.3 |
| P3 | For any sample sequence, a sample with quality `suspect` never changes baseline mean or variance | R5.3 |
| P4 | For any sequence of values, severity never decreases when a value moves further beyond a limit in the same direction | R5.1 |
| P5 | For any constant-excursion sequence of length n, the number of emitted events is at most 1 | R5.4 |
| P6 | For any interleaving of broker up/down intervals and any stored samples, the set of `message_id`s delivered after the broker recovers equals the set stored, and every id is delivered at least once | R4.3, R6.1, R6.3 |
| P7 | For any restart point, the next sequence number is strictly greater than every stored sequence for that machine | R4.4 |
| P8 | For any history range and page size, concatenating all pages yields each stored sample in range exactly once, in ascending timestamp order | R7.2, R10.1 |
| P9 | For any machine config with `origin: ai_mapping`, activation succeeds only if `approved_by` and `approved_at` are present | R3.4, R11.3 |
| P10 | For any telemetry sample the gateway serialises, the JSON validates against `telemetry.v1` | R14, contracts |
| P11 | For any anomaly and any language-model reply, the explanation is `ai` only when the reply passed validation, otherwise `rule_based` with a reason; it never fails | R12 |
| P12 | The evidence sent to the model equals the evidence shown to the user, and the API key is never in the request URL or body | R12, security |

## Testing strategy

- C++: GoogleTest with a small deterministic generator for property tests (fixed seeds, many iterations). Fakes for transport, sink and clock.
- Python: pytest, Hypothesis for P3 to P10 on the backend side, `pymodbus` client for simulator tests.
- TypeScript: Vitest for components and contract agreement, Playwright for the demo scenarios.
- Integration (`tests/integration`): Docker Compose stack; fault injection and broker outage scenarios.
- Every property test names its property ID in the test name.
