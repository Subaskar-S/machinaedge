# MachinaEdge

> Bring Legacy Machines Into the AI Era.

[![CI](https://github.com/Subaskar-S/machinaedge/actions/workflows/ci.yml/badge.svg)](https://github.com/Subaskar-S/machinaedge/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

MachinaEdge is an open-source, offline-first industrial edge platform. A C++20 gateway reads legacy
Modbus TCP machines, detects anomalies locally, stores everything in SQLite and forwards it over MQTT
whenever a connection exists. A dashboard shows the machines live and lets you replay what happened
before a fault. Kiroween 2026, category: Resurrection.

**Live demo: https://machinaedge.duckdns.org**. Two simulated machines run there around the clock. Press
**Simulate fault**, watch the gateway detect and diagnose it, then open **Replay** to see what led to it.

![Live overview with an active incident](docs/screenshots/overview.png)

## What it does

- **Reads old machines without changing them.** Modbus TCP, read-only, with scaling, byte and word
  order, and Modicon (`40001`) or zero-based addresses declared per machine.
- **Detects problems at the edge.** Limits and statistical outliers run on the gateway, with rule-based
  diagnosis ("cooling failure or overload suspected"). No internet, no cloud AI.
- **Never loses data when the network does.** Every sample and anomaly is written to SQLite in one
  transaction together with an outbox row. The broker may be down for hours; the backlog drains
  afterwards, oldest first, and a row counts as sent only after the broker acknowledges it.
- **Replays the past.** Scrub back to see each machine and the trend before a fault.

![Replay with event flags and scrubber](docs/screenshots/replay.png)

## Status: what is built and what is not

| Built, tested and shown in the demo | Not built yet |
|---|---|
| Modbus TCP polling (read only) of two simulated machines, one with float32 CDAB and Modicon addresses | AI register mapping from PDF manuals (planned, would always need human approval) |
| Edge anomaly detection with rule-based diagnosis, no cloud. Optional "Explain this event" (Gemini when a key is set, otherwise a labelled rule-based text; checked against the real Gemini API through the Compose stack and on the live demo, see [Kiro usage](docs/kiro-usage.md)) | AI is advisory only: no LLM-written action or register map is ever applied without human approval |
| Durable SQLite outbox, MQTT delivery, survives broker outages | Real hardware and Modbus RTU: only the simulator was used |
| REST and WebSocket API, live dashboard, replay of stored history | A production-grade host: the public demo is one free 1 GB VM (see [deployment](docs/deployment.md)) |
| Docker Compose stack, smoke test, browser scenarios, benchmark | Authentication, TLS to the broker (see [security](SECURITY.md) and the [roadmap](docs/roadmap.md)) |

## Run it

Needs Docker with Compose. From the repository root:

```bash
docker compose up --build        # first build compiles the C++ gateway: a few minutes
```

Open <http://localhost:3000>. If port 3000 is taken, run
`MACHINAEDGE_DASHBOARD_PORT=3100 MACHINAEDGE_CORS_ORIGINS=http://localhost:3100 docker compose up --build`
(and add `NEXT_PUBLIC_*` build values from `.env.example` if the API is not on `localhost:8000`).

Click **Simulate fault**, pick a machine and a fault. The gateway raises an incident, attaches a
diagnosis, and **Replay what led to it** opens the stored history. Stop the broker with
`docker compose stop mosquitto`: the gateway keeps storing, the connectivity chain shows the backlog,
and `docker compose start mosquitto` delivers it.

Only the dashboard (3000), API (8000) and broker (1883) are published, and only on `127.0.0.1`. The
Modbus port 5020 and the simulator control port 5021 stay on the Compose network. The demo broker
allows anonymous clients: do not expose it. See [security notes](#security).

To see the replay with data, run `make demo`: it starts the stack, records a three-minute scenario
with two faults through the real simulator and gateway, and opens the replay page.

## How it fits together

```
Python simulator --Modbus TCP--> C++ gateway --> SQLite (single writer: the gateway)
                                     |                |
                                     +--> MQTT -------+--> FastAPI --> Next.js dashboard
```

| Part | Language | Job |
|---|---|---|
| `simulator/` | Python | Two virtual machines on one Modbus port, fault injection |
| `edge/` | C++20 | Poll, decode, detect, store, outbox, publish |
| `backend/` | Python (FastAPI) | REST history, WebSocket live feed, read-only SQLite, fault proxy |
| `dashboard/` | TypeScript (Next.js) | Live view, incidents, events, connectivity, replay |
| `contracts/` | JSON Schema, Zod | One source of truth for telemetry, anomaly and status messages |
| `config/machines/` | JSON | One file per machine: addresses, scaling, limits, diagnosis rules |
| `infrastructure/` | Mosquitto, Caddy config | Broker settings and the HTTPS entry point of the public profile |
| `tools/`, `tests/` | Python | Smoke test, demo, benchmark, dev stack; cross-language and integration tests |
| `docs/`, `.kiro/` | Markdown | Documentation; Kiro specs, steering, hooks and agents |

More: [public deployment](docs/deployment.md), [benchmarks](docs/benchmarks.md), [architecture](docs/architecture.md), [data contracts](docs/data-contracts.md),
[Modbus conventions](docs/modbus-conventions.md), [roadmap](docs/roadmap.md).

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
make bench       # measure the gateway: samples/s, p99 latency, memory (see docs/benchmarks.md)
```

Last full `make check` on the author's Mac: 249 C++ tests (also under AddressSanitizer), 295 Python
unit tests, 22 integration tests against the real simulator and gateway, 29 contract tests, 163
dashboard tests. `tools/smoke_test.py` and the four browser scenarios (`make e2e`) passed against the Docker Compose stack. Properties
(decode/encode round trip, address conversion, no sample lost across broker outages, paging) are
tested with generated inputs.

## Security

- The gateway only reads from machines. A test checks the source for write function codes.
- SQLite has one writer, the gateway. The backend opens it with `mode=ro`.
- The Mosquitto config is a demo: anonymous access on a port published to localhost only. Use
  `allow_anonymous false` with a password file before any real deployment.
- Secrets belong in `.env` (ignored by git). Nothing in this repository needs one: monitoring,
  storage and anomaly detection never call a cloud service or an LLM.
- The demo fault buttons only change the simulated machines and are rate limited.

## Built with Kiro

Specs, steering, hooks, custom agents and MCP servers live in [`.kiro/`](.kiro/). See
[how Kiro was used](docs/kiro-usage.md).

## Contributing and security

[Contributing](CONTRIBUTING.md), [security policy](SECURITY.md), [code of conduct](CODE_OF_CONDUCT.md), [changelog](CHANGELOG.md).

## License

MIT. See [LICENSE](LICENSE).
