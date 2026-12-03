# Requirements: MachinaEdge platform

## Introduction

MachinaEdge connects legacy Modbus TCP machines to modern monitoring and AI diagnostics. A C++20 edge
gateway polls machines, detects anomalies locally, stores everything in SQLite and forwards data over
MQTT with a durable outbox. A FastAPI backend and a Next.js dashboard present live and historical
data. AI features (register mapping, fault explanation) are optional and never required for monitoring.

Glossary: **gateway** = the C++ process. **machine** = a Modbus TCP server (real or simulated).
**sample** = one set of readings from one machine. **outbox** = SQLite table of messages awaiting broker acknowledgement.
**PDU address** = zero-based address sent on the wire.

Contracts: all payloads follow `contracts/schemas/` (see `docs/data-contracts.md`).
Modbus rules: `docs/modbus-conventions.md`.

## Requirements

### Requirement 1: Industrial machine simulator

**User Story:** As a developer without hardware, I want a virtual machine that speaks Modbus TCP, so that I can build and demo the full pipeline.

#### Acceptance Criteria

1. THE simulator SHALL serve Modbus TCP on a configurable port (default 5020) exposing temperature, vibration, pressure, motor speed, current and voltage as holding registers per `docs/modbus-conventions.md`.
2. WHILE the simulator is in normal mode, THE simulator SHALL keep every signal within its normal range with bounded random noise.
3. WHEN a fault is injected through the control interface, THE simulator SHALL move the affected signals toward the fault profile over a configurable ramp time.
4. WHEN the fault is cleared, THE simulator SHALL return the signals to the normal range.
5. THE simulator SHALL expose its current mode (normal or fault name) through the control interface only, never through Modbus registers.
6. THE simulator SHALL simulate two machines with different register layouts: machine 1 with scaled `uint16` holding registers at PDU addresses, and machine 2 (a "legacy" device) with `float32` values, little word order and manual-style Modicon `4xxxx` references.

### Requirement 2: Modbus polling and decoding

**User Story:** As an operator, I want the gateway to read machine registers reliably, so that readings are accurate engineering values.

#### Acceptance Criteria

1. WHEN a poll interval elapses, THE gateway SHALL read all configured registers of each machine using function code 3 or 4 and produce one sample.
2. THE gateway SHALL decode `uint16`, `int16`, `uint32`, `int32` and `float32` honouring `byte_order`, `word_order`, `scale` and `offset`.
3. IF a connection attempt or read exceeds `timeout_ms`, THEN THE gateway SHALL abort the operation, record a failure and retry with exponential backoff capped at 30 seconds.
4. IF a Modbus exception response or truncated frame is received, THEN THE gateway SHALL treat the read as failed and SHALL NOT produce a sample.
5. IF a decoded value lies outside `valid_min`/`valid_max`, THEN THE gateway SHALL store the sample with quality `suspect` and SHALL NOT clamp the value.
6. THE gateway SHALL NOT issue any Modbus write request.

### Requirement 3: Machine configuration

**User Story:** As an engineer, I want machines described in validated config files, so that wrong addresses are caught before polling starts.

#### Acceptance Criteria

1. WHEN the gateway starts, THE gateway SHALL load every file in the machine config directory and validate it against `machine-config.v1`.
2. IF a config is invalid, THEN THE gateway SHALL refuse to poll that machine and SHALL log the exact validation error.
3. WHERE `address_convention` is `modicon_4xxxx`, THE gateway SHALL convert each address to a PDU address (40001 maps to 0) and SHALL reject addresses outside the convention's range.
4. IF a config has `provenance.origin` of `ai_mapping` without `approved_by` and `approved_at`, THEN THE gateway SHALL refuse to activate it.
5. WHERE an environment variable overrides a connection host, THE gateway SHALL use the override.

### Requirement 4: Offline-first local storage

**User Story:** As an operator, I want every reading stored locally, so that nothing is lost when the network is down.

#### Acceptance Criteria

1. WHEN a sample is produced, THE gateway SHALL write the telemetry row, any anomaly rows and the outbox rows in a single SQLite transaction.
2. THE gateway SHALL run SQLite in WAL mode and SHALL be the only writer of the database.
3. WHILE the broker or internet is unavailable, THE gateway SHALL continue polling, detecting anomalies and storing data.
4. WHEN the gateway restarts, THE gateway SHALL resume sequence numbers after the highest stored sequence for each machine.
5. IF the database cannot be written, THEN THE gateway SHALL report storage state `failed` in the connectivity status and SHALL keep polling.

### Requirement 5: Edge anomaly detection

**User Story:** As an operator, I want faults detected on the edge device, so that I am alerted even without internet.

#### Acceptance Criteria

1. WHEN a value crosses a configured threshold, THE gateway SHALL emit an anomaly event of kind `threshold_high` or `threshold_low` with severity `warning` for warning limits and `critical` for critical limits.
2. WHEN a value deviates from the rolling baseline by more than `z_score_threshold` standard deviations after the warm-up window is full, THE gateway SHALL emit a `statistical_outlier` event.
3. THE gateway SHALL exclude `suspect` samples from baseline statistics.
4. WHILE a metric remains beyond the same limit, THE gateway SHALL emit one event for the excursion, not one per sample.
5. WHEN no sample is read successfully for 3 poll intervals, THE gateway SHALL emit a `stale_data` event, and after the configured failure limit a `communication_loss` event.
6. THE gateway SHALL perform detection without any network or cloud AI call.

### Requirement 5A: Edge rule-based diagnosis

**User Story:** As an operator, I want a likely cause shown with every alert, so that I know what to inspect even when offline.

#### Acceptance Criteria

1. WHEN anomalies on several metrics of one machine occur within a configurable correlation window, THE gateway SHALL evaluate the diagnosis rules from configuration and attach the matching `diagnosis` (rule id, likely cause, recommended inspection, supporting evidence) to the anomaly event.
2. THE diagnosis rules SHALL be data in the machine config, for example vibration high AND temperature high AND motor speed low maps to "bearing wear suspected".
3. IF no rule matches, THEN THE gateway SHALL emit the anomaly without a diagnosis and SHALL NOT invent one.
4. THE diagnosis SHALL be advisory text only and SHALL NOT trigger any action.
5. THE gateway SHALL evaluate diagnosis rules without any network or cloud AI call.

### Requirement 6: Reliable MQTT delivery

**User Story:** As a platform owner, I want data forwarded reliably, so that the backend eventually receives every sample.

#### Acceptance Criteria

1. WHEN outbox rows exist and the broker is connected, THE gateway SHALL publish them oldest first with QoS 1 and SHALL mark a row sent only after broker acknowledgement.
2. IF the broker connection is lost, THEN THE gateway SHALL reconnect with exponential backoff and SHALL continue storing samples.
3. WHEN the connection is restored, THE gateway SHALL publish all pending rows.
4. THE gateway SHALL give every message a unique `message_id` so that duplicate deliveries are harmless.
5. THE gateway SHALL publish a retained connectivity status on its status topic, including the outbox backlog size.

### Requirement 7: Backend API

**User Story:** As a dashboard developer, I want a typed REST API, so that I can show current and historical data.

#### Acceptance Criteria

1. THE backend SHALL provide `GET /api/health`, `/api/machines`, `/api/telemetry/latest`, `/api/telemetry/history`, `/api/anomalies` and `/api/status`.
2. WHEN `/api/telemetry/history` is called with a time range, THE backend SHALL return samples in ascending timestamp order, paged by cursor, conforming to `telemetry-history.v1`.
3. IF a request is invalid, THEN THE backend SHALL respond with an `error-response.v1` body and an appropriate 4xx status.
4. THE backend SHALL open the gateway database read-only and SHALL de-duplicate MQTT messages by `message_id`.
5. THE backend SHALL publish its OpenAPI document at `/openapi.json`.

### Requirement 8: Live telemetry stream

**User Story:** As an operator, I want values to update live, so that I see faults as they develop.

#### Acceptance Criteria

1. WHEN a telemetry or anomaly message arrives from MQTT, THE backend SHALL push it to all connected WebSocket clients on `/ws/telemetry`.
2. IF a WebSocket client disconnects, THEN THE backend SHALL release its resources without affecting other clients.
3. WHEN a client connects, THE backend SHALL send the latest sample of each machine first.

### Requirement 9: Monitoring dashboard

**User Story:** As a judge or operator, I want a clear dashboard, so that I understand machine health at a glance.

#### Acceptance Criteria

1. THE dashboard SHALL show, per machine, online or offline state and current temperature, vibration, pressure and motor speed with units.
2. THE dashboard SHALL plot live values over a rolling window.
3. WHEN an anomaly arrives, THE dashboard SHALL show an alert with machine, metric, value, threshold and severity within 2 seconds.
4. THE dashboard SHALL show connectivity of simulator link, gateway, MQTT and backend, including the outbox backlog.
5. THE dashboard SHALL validate every payload with Zod and SHALL show an error state instead of rendering invalid data.
6. THE dashboard SHALL provide controls to inject and clear a simulator fault for demonstration.

### Requirement 10: Digital twin replay

**User Story:** As an engineer, I want to scrub back through time, so that I can see what happened before a fault.

#### Acceptance Criteria

1. WHEN the user selects a time range, THE dashboard SHALL load the samples and anomalies for that range from the history API.
2. WHEN the user moves the timeline slider, THE dashboard SHALL show the machine state at the selected instant.
3. WHEN the user presses play, THE dashboard SHALL advance the timeline at a selectable speed.
4. THE dashboard SHALL mark anomalies on the timeline.

### Requirement 11: AI-assisted register mapping with human approval

**User Story:** As an engineer with an old PDF manual, I want a proposed register map, so that I can onboard a machine quickly but safely.

#### Acceptance Criteria

1. WHEN a PDF manual is uploaded, THE backend SHALL extract its text and request a register mapping proposal from the configured LLM.
2. THE backend SHALL validate the proposal against `machine-config.v1` and report each problem, with a confidence value and source page per register.
3. THE system SHALL NOT activate a proposal until a named reviewer approves it, and approval SHALL record `approved_by` and `approved_at`.
4. IF the LLM is unavailable, THEN THE backend SHALL report that mapping is unavailable and all monitoring SHALL continue unaffected.
5. THE system SHALL NOT execute any command produced by an LLM.

### Requirement 12: AI fault explanation

**User Story:** As an operator, I want a plain-language explanation of a fault, so that I know what to check.

#### Acceptance Criteria

1. WHEN the user requests an explanation of an anomaly and the LLM is reachable, THE backend SHALL return an explanation labelled as AI-generated with the evidence used.
2. IF the LLM is unreachable, THEN THE backend SHALL return a rule-based explanation from the anomaly data and SHALL label it as such.
3. THE explanation SHALL be advisory text only and SHALL NOT trigger any action.

### Requirement 13: Deployment and operability

**User Story:** As a user, I want one command to run everything, so that I can reproduce the demo.

#### Acceptance Criteria

1. WHEN `docker compose up --build` is run on Apple Silicon or Linux, THE system SHALL start simulator, gateway, broker, backend and dashboard.
2. THE system SHALL read all configuration from environment variables and config files and SHALL NOT contain credentials in source.
3. THE system SHALL address containers by Compose service name and SHALL NOT publish the Modbus port beyond localhost.
4. THE system SHALL persist the SQLite database on a named volume.
5. THE repository SHALL contain a README with exact setup and demo steps.
6. WHEN `make demo` is run, THE system SHALL start the stack and, before the dashboard is shown, seed at least 10 minutes of realistic history that contains one fault, so that replay works immediately.
7. THE seeded history SHALL be generated by the same simulator and gateway code path, not written directly into the database.

### Requirement 14: Quality and verifiability

**User Story:** As a maintainer, I want automated proof that features work, so that claims are trustworthy.

#### Acceptance Criteria

1. THE repository SHALL provide unit tests for every gateway module, backend endpoint and critical dashboard component.
2. THE repository SHALL provide property-based tests for the correctness properties listed in `design.md`.
3. THE repository SHALL provide an integration test that runs simulator, gateway, broker and backend, injects a fault and asserts the anomaly reaches the API.
4. THE repository SHALL provide an integration test that stops the broker, produces samples, restarts it and asserts no sample is lost.
5. WHEN `make check` runs, THE repository SHALL execute formatting, static analysis, type checks, sanitizers and all unit tests.
6. THE repository SHALL provide a reproducible benchmark (`make bench`) that reports sustained samples per second, p99 poll-to-commit latency, gateway resident memory and binary size, and the README SHALL publish the measured numbers with the machine they were measured on.
