# Implementation plan: MachinaEdge platform

Order is by risk and by demo value. Complete each task with its tests green before moving on.
Tasks marked with `*` are property-based or extra tests and may be skipped for a faster MVP.

- [x] 1. Engineering foundation
  - C++20 build with presets, sanitizers, clang-format and clang-tidy
  - Python 3.12, Ruff, mypy, pytest; TypeScript strict, ESLint, Prettier, Vitest
  - JSON Schema contracts, examples, Python and TypeScript contract tests
  - Steering, hooks, custom agents, MCP, CI workflow
  - _Requirements: 14.5_

- [ ] 2. Industrial machine simulator (Python)
  - [ ] 2.1 Signal model with normal noise and fault profiles (bearing damage, overheating, pressure loss)
    - Pure functions driven by an injected clock and seeded random source
    - _Requirements: 1.2, 1.3, 1.4_
  - [ ] 2.2 Modbus TCP server with register map from `docs/modbus-conventions.md`
    - pymodbus, configurable port, unit id
    - _Requirements: 1.1_
  - [ ] 2.3 Control interface for fault inject and clear on port 5021
    - Mode never exposed through Modbus registers
    - _Requirements: 1.3, 1.5_
  - [ ] 2.4 Unit tests with a pymodbus client against the running server
    - _Requirements: 1.1, 1.3_
  - [ ]* 2.5 Property test: for any seed and fault, signals stay inside physical bounds
    - _Requirements: 1.2_

- [ ] 3. Gateway codec and configuration (C++)
  - [ ] 3.1 `register_codec`: decode and encode for all data types, byte and word order, scale, offset
    - _Requirements: 2.2_
  - [ ]* 3.2 Property test P1 (decode/encode round trip)
    - _Requirements: 2.2_
  - [ ] 3.3 Address conversion for `pdu` and `modicon_4xxxx`
    - _Requirements: 3.3_
  - [ ]* 3.4 Property test P2 (address conversion)
    - _Requirements: 3.3_
  - [ ] 3.5 `config_loader` with schema-equivalent validation and approval rule
    - Load `config/machines/*.json`; env override of host
    - _Requirements: 3.1, 3.2, 3.4, 3.5_
  - [ ]* 3.6 Property test P9 (AI config needs approval)
    - _Requirements: 3.4, 11.3_
  - [ ] 3.7 Test that every `contracts/examples/valid/machine-config.*.json` loads and every invalid one is rejected
    - _Requirements: 3.1, 3.2_

- [ ] 4. Modbus polling (C++)
  - [ ] 4.1 `IModbusTransport` and libmodbus implementation with connect and response timeouts
    - Read-only: only function codes 3 and 4 exist in the interface
    - _Requirements: 2.1, 2.3, 2.6_
  - [ ] 4.2 `poller` producing samples with quality flags; failures produce no sample
    - _Requirements: 2.1, 2.4, 2.5_
  - [ ] 4.3 Exponential backoff capped at 30 s, tested with a fake clock and failing transport
    - _Requirements: 2.3_
  - [ ] 4.4 Integration test against the real simulator process
    - _Requirements: 2.1_

- [ ] 5. Local storage (C++)
  - [ ] 5.1 SQLite schema, WAL mode, migrations table
    - _Requirements: 4.2_
  - [ ] 5.2 Transactional `commit(sample, anomalies)` writing telemetry, anomalies and outbox rows
    - _Requirements: 4.1_
  - [ ] 5.3 Sequence recovery after restart
    - _Requirements: 4.4_
  - [ ]* 5.4 Property test P7 (sequence monotonic across restarts)
    - _Requirements: 4.4_
  - [ ] 5.5 Storage failure keeps polling alive and reports `failed`
    - _Requirements: 4.5_
  - [ ] 5.6 Telemetry serialisation test against `telemetry.v1` examples
    - Covers P10 for C++ output
    - _Requirements: 14.1_

- [ ] 6. Anomaly detection (C++)
  - [ ] 6.1 Threshold evaluation with severity levels and excursion de-bouncing
    - _Requirements: 5.1, 5.4_
  - [ ]* 6.2 Property tests P4 and P5
    - _Requirements: 5.1, 5.4_
  - [ ] 6.3 Rolling mean and variance with warm-up and z-score events
    - _Requirements: 5.2_
  - [ ]* 6.4 Property test P3 (suspect samples excluded)
    - _Requirements: 5.3_
  - [ ] 6.5 `stale_data` and `communication_loss` events
    - _Requirements: 5.5_
  - [ ] 6.6 Test that detection works with no network access at all
    - _Requirements: 5.6_

- [ ] 7. Gateway runtime
  - [ ] 7.1 `gateway` wiring, threads per machine, graceful shutdown, structured logs
    - _Requirements: 2.1, 4.3_
  - [ ] 7.2 End-to-end run: simulator to gateway to SQLite, verified with the read-only SQLite MCP
    - _Requirements: 2.1, 4.1_
  - [ ] 7.3 Dockerfile (multi-stage, ARM64 and x86_64)
    - _Requirements: 13.1_

- [ ] 8. Checkpoint: pipeline works without MQTT
  - Run `make check` and the end-to-end run; fix anything red before continuing

- [ ] 9. MQTT and durable outbox (C++)
  - [ ] 9.1 Mosquitto configuration for the demo and Compose service
    - _Requirements: 13.1_
  - [ ] 9.2 `IMessageSink` and Paho implementation with reconnect backoff
    - _Requirements: 6.2_
  - [ ] 9.3 `outbox_dispatcher`: oldest first, QoS 1, mark sent only after ack
    - _Requirements: 6.1, 6.4_
  - [ ]* 9.4 Property test P6 (no sample lost across broker outages)
    - _Requirements: 6.1, 6.3_
  - [ ] 9.5 Retained connectivity status with outbox backlog
    - _Requirements: 6.5_
  - [ ] 9.6 Integration test: stop broker, produce samples, restart, assert all delivered
    - _Requirements: 14.4_

- [ ] 10. Backend (FastAPI)
  - [ ] 10.1 Pydantic models checked against contract examples
    - _Requirements: 7.3_
  - [ ] 10.2 MQTT subscriber with de-duplication on `message_id`
    - _Requirements: 7.4_
  - [ ] 10.3 REST endpoints with read-only SQLite and cursor pagination
    - _Requirements: 7.1, 7.2, 7.5_
  - [ ]* 10.4 Property test P8 (paging returns every sample exactly once, ordered)
    - _Requirements: 7.2, 10.1_
  - [ ] 10.5 WebSocket broadcaster with latest-on-connect
    - _Requirements: 8.1, 8.2, 8.3_
  - [ ] 10.6 Simulator fault proxy endpoints
    - _Requirements: 9.6_
  - [ ] 10.7 API tests with pytest and httpx

- [ ] 11. Dashboard (Next.js)
  - [ ] 11.1 Scaffold Next.js, Tailwind, shadcn/ui, add to pnpm workspace
    - _Requirements: 9.1_
  - [ ] 11.2 Overview: machine cards, live chart, connectivity panel
    - _Requirements: 9.1, 9.2, 9.4_
  - [ ] 11.3 Alerts with severity and fault inject controls
    - _Requirements: 9.3, 9.6_
  - [ ] 11.4 Zod-validated data layer with error states
    - _Requirements: 9.5_
  - [ ] 11.5 Component and data-layer tests with Vitest
    - _Requirements: 14.1_

- [ ] 12. Digital twin replay
  - [ ] 12.1 Range picker, slider, play and speed controls
    - _Requirements: 10.1, 10.2, 10.3_
  - [ ] 12.2 Anomaly markers on the timeline
    - _Requirements: 10.4_
  - [ ] 12.3 Playwright test of the replay scenario with the `dashboard-e2e` agent
    - _Requirements: 10.2_

- [ ] 13. Docker Compose and integration tests
  - [ ] 13.1 `docker-compose.yml` with named volume, internal network, service-name addressing
    - _Requirements: 13.1, 13.3, 13.4_
  - [ ] 13.2 `.env.example` wiring and README run instructions
    - _Requirements: 13.2, 13.5_
  - [ ] 13.3 Integration test: inject fault, assert anomaly reaches the API
    - _Requirements: 14.3_
  - [ ] 13.4 Playwright demo scenarios: normal, fault, broker outage, replay
    - _Requirements: 9.3, 14.3, 14.4_

- [ ] 14. AI features (optional, after the core works)
  - [ ] 14.1 PDF text extraction and register proposal prompt with strict JSON output
    - _Requirements: 11.1_
  - [ ] 14.2 Proposal validation against `machine-config.v1` with per-register confidence and page
    - _Requirements: 11.2_
  - [ ] 14.3 Human review UI and approval endpoint that records reviewer and time
    - _Requirements: 11.3_
  - [ ] 14.4 Graceful degradation when the LLM is unavailable
    - _Requirements: 11.4_
  - [ ] 14.5 Fault explanation with AI-generated and rule-based labelled fallback
    - _Requirements: 12.1, 12.2, 12.3_

- [ ] 15. Submission
  - [ ] 15.1 README, architecture diagram, demo script
    - _Requirements: 13.5_
  - [ ] 15.2 `docs/kiro-usage.md` completed with real evidence
  - [ ] 15.3 Demo video under 3 minutes, public YouTube link
  - [ ] 15.4 Final `make check` and `docker compose up --build` from a clean clone
    - _Requirements: 13.1, 14.5_
