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
 | AI mapping (opt.)|                        +---------------------------------+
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

`modbus_client`, `register_codec` (decode/scale), `config_loader`, `data_processor`,
`anomaly_detector`, `storage` (SQLite + outbox), `mqtt_publisher`, `gateway` (wiring, threads,
shutdown). Each is constructed with its dependencies injected so it can be unit-tested alone.

## Offline-first flow

1. Poll loop reads the machine, decodes, builds a telemetry message with a fresh `message_id`.
2. In one SQLite transaction: insert telemetry, insert anomalies, insert outbox rows.
3. Publisher thread drains the outbox oldest first with QoS 1. A row is marked sent only after
   the broker acknowledges it.
4. If the broker is down, polling and storage continue. On reconnect the backlog drains.
5. Backend de-duplicates on `message_id`. Duplicates are harmless.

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
| `WS /ws/telemetry` | Latest sample per machine and the gateway status first, then live frames |
| `GET /openapi.json` | The API description |

## Dashboard details (implemented in `dashboard/`)

- Next.js 16 App Router, Tailwind 4, shadcn/ui, Recharts. It talks to the FastAPI backend only (REST and `/ws/telemetry`).
- `lib/api.ts` parses every response with Zod; a payload that breaks the contract becomes a `ContractError` and is never
  rendered. `lib/live-feed.ts` folds WebSocket frames into state (de-duplicates, rolling window, reconnect with back-off).
- `lib/alerts.ts` and `lib/connectivity.ts` hold the wording and rules for abnormal values, the connectivity chain and the
  notices. The dashboard has no thresholds of its own: it only reads the limits that arrive inside anomaly events.
- `lib/replay.ts` is the pure logic of the replay view (which sample was current at a moment, playback, range presets).

## Ports

| Service | Port | Exposure |
|---|---|---|
| Modbus simulator | 5020 | Compose network only |
| Simulator control | 5021 | Compose network only |
| Mosquitto | 1883 | localhost for the demo |
| FastAPI | 8000 | localhost / demo URL |
| Next.js | 3000 | localhost / demo URL |

## Dependencies

| Area | Choice |
|---|---|
| Build | CMake >= 3.25, Ninja, Apple Clang / GCC / Clang with C++20 |
| Modbus | libmodbus |
| Storage | SQLite3 (WAL) |
| MQTT (C++) | libmosquitto (ADR 0002) |
| JSON (C++) | nlohmann/json |
| Tests | GoogleTest, pytest, Hypothesis, Vitest |
| Backend | FastAPI, Pydantic, paho-mqtt or aiomqtt |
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
