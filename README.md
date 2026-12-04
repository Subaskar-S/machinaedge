# MachinaEdge

> Bring Legacy Machines Into the AI Era.

[![CI](https://github.com/Subaskar-S/machinaedge/actions/workflows/ci.yml/badge.svg)](https://github.com/Subaskar-S/machinaedge/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

MachinaEdge is an open-source, offline-first industrial edge platform. A C++20 gateway reads legacy
Modbus TCP machines without ever writing to them, detects and diagnoses faults locally, stores every
sample in SQLite and forwards it over MQTT whenever a connection exists. A dashboard shows the machines
live and replays what happened before a fault. Built with Kiro for Kiroween 2026, category
Resurrection.

**[Live demo](https://machinaedge.duckdns.org)** · **[Demo video (2:45)](https://www.youtube.com/watch?v=IJEtotPeD4k)** · **[Docs](docs/README.md)**

![Machine 01 overheating: incident banner, diagnosis and trend](docs/screenshots/incident.png)

## Contents

- [Why](#why)
- [What it does](#what-it-does)
- [Try it in a minute](#try-it-in-a-minute)
- [Run it yourself](#run-it-yourself)
- [How it fits together](#how-it-fits-together)
- [Configuration](#configuration)
- [API](#api)
- [Status: built and not built](#status-built-and-not-built)
- [Verified results](#verified-results)
- [Develop and test](#develop-and-test)
- [Security](#security)
- [Built with Kiro](#built-with-kiro)
- [Contributing and license](#contributing-and-license)

## Why

Many factories still run machines from the 1990s or earlier. They speak Modbus, a protocol from 1979,
have no cloud connection and cannot be replaced without stopping production. Their data sits in
registers, but nobody sees it until something breaks. MachinaEdge makes that data visible without
touching the machine and without needing the internet.

## What it does

- **Reads old machines without changing them.** Modbus TCP with read function codes 3 and 4 only. A
  test fails the build if the source contains a Modbus write call. Scaling, byte and word order
  (for example float32 CDAB) and Modicon (`40001`) or zero-based addresses are declared per machine.
- **Detects and diagnoses at the edge.** Limits and z-score outliers run on the gateway, and a rule
  engine combines symptoms into one advisory diagnosis ("Cooling failure or overload suspected, check
  airflow"). No internet and no cloud AI are needed.
- **Never loses data when the network does.** Each sample, its anomalies and an outbox row are written
  to SQLite in one transaction. If the broker is down, the gateway keeps storing. When it returns, the
  backlog drains oldest first, and a row counts as sent only after the broker acknowledges it.
- **Replays the past.** Scrub back through stored history to see every machine, the trend and the
  events before a fault.
- **Explains a fault in plain language (optional).** "Explain this event" asks Gemini. The answer is
  labelled AI-generated and shows the evidence it was given. Without a key, on a timeout or over quota,
  a labelled rule-based explanation appears and says why. Monitoring never depends on it.

![Replay with event flags and scrubber](docs/screenshots/replay.png)

## Try it in a minute

Open **https://machinaedge.duckdns.org**. Two simulated machines run there around the clock.

1. Press **Simulate fault**, choose Machine 01 and **Overheating**, then inject it.
2. Within seconds a red incident banner appears with the gateway's diagnosis. Press **Explain this
   event** for the optional AI explanation.
3. Open **Replay** and press **Next event** or **Play** to see every machine at any moment before the
   fault.

The fault buttons only change the simulated machines and are rate limited for all visitors together.

## Run it yourself

Needs Docker with Compose. From the repository root:

```bash
docker compose up --build        # the first build compiles the C++ gateway: a few minutes
```

Open <http://localhost:3000>. If port 3000 is taken:

```bash
MACHINAEDGE_DASHBOARD_PORT=3100 MACHINAEDGE_CORS_ORIGINS=http://localhost:3100 docker compose up --build
```

(Add the `NEXT_PUBLIC_*` values from `.env.example` if the API is not on `localhost:8000`.)

To see the offline-first behaviour, stop the broker with `docker compose stop mosquitto`. The gateway
keeps storing and the dashboard shows the queued records. `docker compose start mosquitto` delivers
them. To fill the replay with data, run `make demo`: it records a three-minute scenario with two faults
through the real simulator and gateway, and opens the replay page.

Only the dashboard (3000), API (8000) and broker (1883) are published, and only on `127.0.0.1`. The
Modbus port 5020 and the simulator control port 5021 stay on the Compose network. The demo broker
allows anonymous clients, so do not expose it. The public deployment is described in
[docs/deployment.md](docs/deployment.md).

## How it fits together

```
Python simulator --Modbus TCP--> C++20 gateway --> SQLite (single writer: the gateway)
                                       |                |
                                       +--> MQTT -------+--> FastAPI --> Next.js dashboard
```

| Part | Language | Job |
|---|---|---|
| `simulator/` | Python | Two virtual machines on one Modbus port, fault injection |
| `edge/` | C++20 | Poll, decode, detect, store, outbox, publish |
| `backend/` | Python (FastAPI) | REST history, WebSocket live feed, read-only SQLite, fault proxy, optional AI explanation |
| `dashboard/` | TypeScript (Next.js) | Live view, incidents, events, connectivity, replay |
| `contracts/` | JSON Schema, Zod | One source of truth for telemetry, anomaly and status messages |
| `config/machines/` | JSON | One file per machine: addresses, scaling, limits, diagnosis rules |
| `infrastructure/` | Mosquitto, Caddy | Broker settings and the HTTPS entry point of the public profile |
| `tools/`, `tests/` | Python | Smoke test, demo, benchmark, dev stack; cross-language and integration tests |
| `docs/`, `.kiro/` | Markdown | Documentation; Kiro specs, steering, hooks and agents |

Design rules: SQLite has exactly one writer (the gateway); every message carries a unique `message_id`
and consumers de-duplicate; the dashboard talks to the API only. Details are in
[docs/architecture.md](docs/architecture.md).

## Configuration

Everything comes from environment variables. Copy `.env.example` to `.env` to change them. Nothing in
the repository needs a secret.

| Variable | Default | Meaning |
|---|---|---|
| `MACHINAEDGE_DASHBOARD_PORT` | `3000` | Host port of the dashboard |
| `MACHINAEDGE_CORS_ORIGINS` | `http://localhost:3000` | Origins the API accepts |
| `NEXT_PUBLIC_API_BASE_URL`, `NEXT_PUBLIC_WS_URL` | `http://localhost:8000`, `ws://localhost:8000/ws/telemetry` | Compiled into the dashboard bundle: rebuild after changing |
| `MACHINAEDGE_FAULT_RATE_PER_MINUTE` | `30` | Shared limit for the demo fault endpoints, `0` turns them off |
| `MACHINAEDGE_LLM_PROVIDER`, `MACHINAEDGE_LLM_MODEL`, `MACHINAEDGE_LLM_API_KEY` | empty | Optional Gemini explanation. Without a key a rule-based text is used |
| `MACHINAEDGE_AI_RATE_PER_MINUTE` | `10` | Limit for explanation requests |
| `MACHINAEDGE_LOG_LEVEL` | `info` | Gateway log level (JSON lines) |
| `MACHINAEDGE_MQTT_HOST` | `mosquitto` | Broker host. Unset: the gateway runs without MQTT and the outbox grows |
| `MACHINAEDGE_DOMAIN` | `localhost` | Public name for the Caddy profile |

The full list is in [`.env.example`](.env.example).

## API

All responses are validated against the JSON Schema contracts. Errors use one body format with a
`request_id`.

| Endpoint | Purpose |
|---|---|
| `GET /api/health` | Liveness, independent of database and broker |
| `GET /api/status` | Database, broker and gateway state, including the outbox backlog |
| `GET /api/machines`, `/api/telemetry/latest` | Machines with link state, newest sample per machine |
| `GET /api/telemetry/history` | Paged history (`machine_id`, `from`, `to`, `limit`, `cursor`) |
| `GET /api/anomalies` | Events with severity, limits and diagnosis |
| `POST /api/ai/explain` | Plain-language explanation of one stored event (optional, rate limited) |
| `GET/POST/DELETE /api/simulator/...` | Demo fault controls (simulated machines only) |
| `WS /ws/telemetry` | Latest sample per machine, then live frames |

## Status: built and not built

Built, tested and shown in the demo:

- Modbus TCP polling (read only) of two simulated machines, one with float32 CDAB and Modicon addresses.
- Edge anomaly detection with rule-based diagnosis, no cloud.
- Optional "Explain this event" with Gemini or a labelled rule-based fallback. It was checked against
  the real Gemini API through the Compose stack and on the live demo (see
  [docs/kiro-usage.md](docs/kiro-usage.md)).
- Durable SQLite outbox and MQTT delivery that survive broker outages.
- REST and WebSocket API, live dashboard and replay of stored history.
- Docker Compose stack, smoke test, browser scenarios and a benchmark.
- A public demo on one free 1 GB VM with HTTPS.

Not built yet:

- AI register mapping from PDF manuals. It is designed, and every proposed mapping would need human
  approval before it could be used.
- Real hardware and Modbus RTU. Only the simulator was used.
- Authentication and TLS to the broker (see [SECURITY.md](SECURITY.md) and the
  [roadmap](docs/roadmap.md)).
- A production-grade host. The public demo is one free VM, and uptime over weeks is not verified.

AI output is advisory only. No LLM text is ever applied to a machine or required for monitoring.

## Verified results

| Check | Result | When |
|---|---|---|
| Python tests | 312 passed | 2026-12-05, run in this repository |
| Dashboard tests (Vitest) | 175 passed | 2026-12-05, run in this repository |
| C++ tests (also under AddressSanitizer), integration, contract tests | 249, 22 and 29 | last full `make check`, 2026-12-04 |
| Smoke test and four Playwright scenarios | passed against the Compose stack. The smoke test and the normal and fault scenarios also passed against the public URL; the broker outage was checked by hand there | 2026-12-04 |
| Gateway benchmark | 19.2 samples/s with two machines at 100 ms, p99 poll-to-commit 6.65 ms, 9.4 MiB memory | [docs/benchmarks.md](docs/benchmarks.md) |

Properties (decode and encode round trip, address conversion, no sample lost across broker outages,
paging) are tested with generated inputs.

## Develop and test

Requirements: CMake >= 3.25, Ninja, a C++20 compiler, [uv](https://docs.astral.sh/uv/), Node >= 22
with pnpm, libmodbus, libmosquitto, SQLite.

```bash
make bootstrap   # Python 3.12 venv, pnpm packages, git hooks
make check       # format, build, C++ tests, ASan, clang-tidy, ruff, mypy, pytest, vitest
make dev-stack   # whole stack without Docker (needs `make cpp-build` and Mosquitto)
make smoke       # inject a fault into a running stack and assert the anomaly reaches the API
make e2e         # browser scenarios (normal, fault, broker outage) against the running stack
make demo        # start the stack, record a three-minute scenario, open the replay
make bench       # measure the gateway: samples/s, p99 latency, memory
```

`make help` lists everything else.

## Security

- The gateway only reads from machines. A test checks the source for write function codes.
- SQLite has one writer, the gateway. The backend opens it with `mode=ro`.
- The Mosquitto config is a demo: anonymous access on a port published to localhost only. Use
  `allow_anonymous false` with a password file before any real deployment.
- Secrets belong in `.env`, which git ignores. Monitoring, storage and anomaly detection never call a
  cloud service or an LLM.
- The demo fault buttons only change the simulated machines and are rate limited.

The full model and its deliberate limits are in [SECURITY.md](SECURITY.md).

## Built with Kiro

Specs, steering, hooks, custom agents and MCP servers live in [`.kiro/`](.kiro/). What each one did,
and the bugs they found, is in [docs/kiro-usage.md](docs/kiro-usage.md).

## Contributing and license

[Contributing](CONTRIBUTING.md) · [Security policy](SECURITY.md) · [Code of conduct](CODE_OF_CONDUCT.md) ·
[Changelog](CHANGELOG.md) · MIT licence, see [LICENSE](LICENSE).
