# MachinaEdge architecture

## Overview

```
 +------------------+   Modbus TCP :5020   +-----------------------------------+
 | Python simulator | <------------------- | C++20 edge gateway                |
 | (virtual machine)|                      |  modbus client -> processor       |
 +------------------+                      |  -> anomaly detector -> alerts    |
          ^ control :5021 (fault inject)   |  -> SQLite writer + outbox        |
          |                                |  -> MQTT publisher (reconnect)    |
          |                                +----------+------------------+-----+
          |                                           |                  |
          |                                  SQLite (WAL, 1 writer)   MQTT :1883
          |                                           |                  |
 +--------+---------+     read-only          +--------v------------------v-----+
 | FastAPI backend  | <--------------------- | Mosquitto broker                |
 | REST + WebSocket | -- subscribes -------> |                                 |
 | (AI: planned)    |                        +---------------------------------+
 +--------+---------+
          | HTTP :8000 / WS
 +--------v---------+
 | Next.js :3000    |  live view, alerts, connectivity, history replay
 +------------------+
```

## Components

| Component | Language | Responsibility | Must not |
|---|---|---|---|
| Simulator | Python | Real Modbus TCP server, realistic signals, fault injection via a small control interface | Be required in production |
| Gateway | C++20 | Poll, scale, validate, detect anomalies, store, publish, outbox, reconnect | Write machine registers, need internet |
| SQLite | - | Durable local telemetry, anomalies, outbox | Have more than one writer |
| Mosquitto | - | Message transport | Be exposed without auth beyond a demo |
| Backend | Python | REST history, WebSocket live feed, MQTT subscriber, optional AI endpoints | Talk Modbus or write the gateway DB |
| Dashboard | TypeScript | Presentation, replay slider | Hold business rules |

## Gateway internal modules (edge/)

| Module | Job |
|---|---|
| `machine_config`, `address` | Load and validate a machine file; convert `modicon_4xxxx` and `pdu` addresses |
| `register_codec` | Decode and encode registers (data type, byte order, word order, scale, offset) |
| `modbus_transport`, `libmodbus_transport` | The read-only transport interface (function codes 3 and 4) and its libmodbus implementation |
| `poller`, `backoff` | Plan reads (at most 125 registers per request), poll, track link state, retry with back-off |
| `anomaly_detector`, `rolling_stats`, `diagnosis_engine` | Limits, z-score outliers, stale data, and the rule-based diagnosis |
| `storage`, `storage_schema` | SQLite in WAL mode, one transaction per sample, outbox, sequence numbers, migrations |
| `machine_worker`, `latency_window` | One thread per machine: poll, detect, store; logs poll-to-commit latency |
| `outbox_dispatcher`, `mosquitto_sink`, `status_message` | Send outbox rows oldest first and mark them sent only after the broker acknowledges; retained status |
| `gateway`, `logger`, `main` | Wiring, threads, JSON-lines log, clean shutdown on SIGTERM |

Every module receives its dependencies through its constructor, so each can be unit-tested alone.

## Offline-first flow

1. Poll loop reads the machine, decodes, builds a telemetry message with a fresh `message_id`.
2. In one SQLite transaction: insert telemetry, insert anomalies, insert outbox rows.
3. The outbox dispatcher thread drains the outbox oldest first with QoS 1. A row is marked sent only after
   the broker acknowledges it.
4. If the broker is down, polling and storage continue. On reconnect the backlog drains.
5. Backend de-duplicates on `message_id`. Duplicates are harmless.

The gateway runs one worker thread per machine plus one dispatcher thread. The gateway status travels
over MQTT too, so it disappears with the broker; the backend therefore also reads `outbox_pending` and
`last_telemetry_at` straight from the database, and the dashboard uses them to say "the broker is out,
the gateway is fine" during an outage.

## Storage details (implemented in `edge/src/storage.cpp`)

- One SQLite file in WAL mode, `synchronous=FULL`, STRICT tables. The gateway is the only writer; every call is serialised
  by a mutex, so poller threads and the outbox dispatcher can share one connection.
- `commit(sample, anomalies)` writes the telemetry row, anomaly rows and one outbox row per message inside one
  `BEGIN IMMEDIATE` transaction. Any failure rolls everything back.
- `commit_events(events)` stores anomalies that belong to no sample (`stale_data`, `communication_loss`) with their outbox
  rows in one transaction; it does not count a dropped sample.
- Sequence numbers are per `(gateway_id, machine_id)`. A number is consumed even when the commit fails, so a lost sample
  leaves a visible gap. After a restart the counter resumes at `MAX(sequence) + 1`.
- Health: `ok`, `degraded` (database locked, transient) and `failed` (disk full, I/O error, corruption). A caller error
  such as an invalid message does not change health. Samples that could not be stored are counted as `dropped_samples`.
- `max_database_bytes` bounds the file size on small edge disks; writes beyond it fail with `full`.
- Schema changes are forward-only migrations recorded in `schema_migrations`. A database newer than the binary is refused.
- Readers (backend, SQLite MCP) open the file with `mode=ro`. Do not mount the volume read-only: a WAL reader needs to
  create the `-shm` file.

## Backend details (implemented in `backend/machinaedge_backend/`)

| Module | Responsibility |
|---|---|
| `models` | Pydantic models. The contract models (telemetry, anomaly, status, history, error) are strict, reject unknown fields and explicit `null`, and are checked against every example and 723 mutated documents in `backend/tests/test_contract_models.py` |
| `database` | Read-only SQLite (`mode=ro`, `query_only`), bound parameters only, rows that violate the contract are skipped and logged |
| `cursor`, `timeutil` | Opaque `(ts_utc, id)` cursors; client timestamps must be UTC ending in `Z`, normalised to the stored millisecond format |
| `ingest`, `live` | One MQTT message in: validate, drop invalid, de-duplicate on `message_id` / `event_id`, keep the latest sample per machine, broadcast. A slow WebSocket client is dropped instead of slowing the others |
| `mqtt_subscriber` | aiomqtt with reconnect (1 s doubling to 30 s). Live path only; history always comes from SQLite |
| `simulator_client` | The only write path: fault inject and clear, forwarded to the simulator control port |
| `app`, `errors` | Routes, request ids, CORS, `error-response.v1` for every non-2xx |

| Endpoint | Purpose |
|---|---|
| `GET /api/health` | Liveness, independent of database and broker |
| `GET /api/status` | Database (rows, `outbox_pending`, `last_telemetry_at`, read directly so they stay true while the broker is down), broker and the gateway's own report (`online` while its status is fresher than 15 s) |
| `GET /api/machines`, `/api/telemetry/latest` | Machines with link state; newest sample per machine |
| `GET /api/telemetry/history` | `machine_id`, `from`, `to`, `limit` (1-1000), `cursor`; ascending, inclusive range |
| `GET /api/anomalies` | Filters `machine_id`, `severity`, `from`, `to`, `limit`, `order` |
| `GET/POST/DELETE /api/simulator/...` | Demo fault controls |
| `POST /api/ai/explain` | Plain-language explanation of one stored anomaly. Labelled `ai` (Gemini, with the exact evidence sent) or `rule_based` with the reason the model was not used (no key, unreachable, timeout, bad answer, rate limit). Advisory text only, cached per event, rate limited (`MACHINAEDGE_AI_RATE_PER_MINUTE`). Monitoring never needs it. |
| `WS /ws/telemetry` | Latest sample per machine and the gateway status first, then live frames |
| `GET /openapi.json` | The API description |

## Dashboard details (implemented in `dashboard/`)

- Next.js 16 App Router, Tailwind 4, shadcn/ui, Recharts. It talks to the FastAPI backend only (REST and `/ws/telemetry`).
- `lib/api.ts` parses every response with Zod; a payload that breaks the contract becomes a `ContractError` and is never
  rendered. `lib/live-feed.ts` folds WebSocket frames into state (de-duplicates, rolling window, reconnect with back-off).
- `lib/alerts.ts` and `lib/connectivity.ts` hold the wording and rules for abnormal values, the connectivity chain and the
  notices. The dashboard has no thresholds of its own: it only reads the limits that arrive inside anomaly events.
- `components/incident-banner.tsx` lists machines that are abnormal now, with the gateway's own diagnosis text.
- `lib/replay.ts` is the pure logic of the replay view (which sample was current at a moment, playback, range presets).

## Ports

| Service | Port | Exposure |
|---|---|---|
| Modbus simulator | 5020 | Compose network only |
| Simulator control | 5021 | Compose network only |
| Mosquitto | 1883 | `127.0.0.1` of the host |
| FastAPI | 8000 | `127.0.0.1` of the host |
| Next.js | 3000 (`MACHINAEDGE_DASHBOARD_PORT`) | `127.0.0.1` of the host |
| Caddy (profile `public`) | 80, 443 | The only service meant for the internet; proxies `/api/*` and `/ws/*` to FastAPI, the rest to Next.js |

## Deployment

`compose.yaml` runs five services (simulator, gateway, backend, dashboard, Mosquitto). The SQLite file
lives on the named volume `gateway-data`, mounted into the gateway (writer) and the backend (read-only
connection, but a writable mount because a WAL reader creates the `-shm` file). `docker compose --profile
public up -d` adds Caddy for HTTPS on one origin. Steps and what was verified: [deployment.md](deployment.md).
Measured gateway figures: [benchmarks.md](benchmarks.md).

## Dependencies

| Area | Choice |
|---|---|
| Build | CMake >= 3.25, Ninja, Apple Clang / GCC / Clang with C++20 |
| Modbus | libmodbus |
| Storage | SQLite3 (WAL) |
| MQTT (C++) | libmosquitto (ADR 0002) |
| JSON (C++) | nlohmann/json |
| Tests | GoogleTest, pytest, Hypothesis, Vitest, Playwright |
| Backend | FastAPI, Pydantic, aiomqtt, uvicorn |
| Frontend | Next.js, TypeScript, Tailwind, Recharts, Zod |

## Integration risks

| Risk | Mitigation |
|---|---|
| SQLite WAL shared between containers breaks on macOS bind mounts | Named Docker volume, single writer, read-only readers |
| libmodbus or libmosquitto missing or slow to build in Docker on ARM64 | Multi-stage Dockerfile, build early in Phase 2 |
| Mosquitto 2.x rejects anonymous clients by default | Explicit `mosquitto.conf` for the demo, documented |
| Register address off-by-one (40001 vs 0) | Mandatory `address_convention`, conversion unit tests |
| Duplicate or reordered MQTT deliveries | `message_id` de-duplication, `sequence` |
| LLM or network unavailable during demo | AI features optional, cached sample output flagged as such |
| Schema drift between C++, Python, TypeScript | One JSON Schema source, shared example tests |
